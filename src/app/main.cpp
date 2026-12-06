// Tiling Seam Inspector - a JAB GameDev Tool.
//
// Right-click an image > JAB GameDev Tools > Tiling Seam Inspector to see it tiled 3 x 3, flat or on a
// 3-D primitive, check its seams, fix them with one click and save over the original.
//
// Command line:
//   TilingSeamInspector.exe [--view flat|cube|sphere|cylinder|torus|plane] [--new-window] [files...]
//   TilingSeamInspector.exe --fix offset|histogram|cellbomb|last (--copy | --overwrite | --out <file>)
//                           [--set key=value]... [--quiet] <files...>
//   TilingSeamInspector.exe --register [--quiet]      add to the JAB GameDev Tools right-click menu
//   TilingSeamInspector.exe --unregister [--quiet]    remove from it
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "gl.h"
#include "platform.h"
#include "viewport.h"
#include "../core/image_io.h"
#include "../core/seamfix.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_opengl3.h"
#include "backends/imgui_impl_win32.h"
#include "font_roboto.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

using namespace tsi;

// ====================================================================== state

struct Doc {
    std::string path, format;
    FixEngine engine;               // owns the original pixels
    Image result, noise;
    bool has_result = false, unsaved = false, has_noise = false;
    SeamStats so{}, sr{};
    std::string applied;            // human-readable description of the applied fix
    const Image &original() const { return engine.source(); }
};

struct Job {
    std::thread th;
    Doc *doc = nullptr;
    FixParams p;
    Progress prog;
    Image out, noise;
    std::atomic<bool> done{false};
    bool ok = false;
    double started = 0;
};

struct App {
    HWND hwnd = nullptr;
    HDC hdc = nullptr;
    HGLRC glrc = nullptr;
    Viewport vp;
    ViewState view;
    std::vector<std::unique_ptr<Doc>> docs;
    int active = -1;
    int uploaded_for = -2;          // which doc the textures belong to
    bool textures_dirty = true;

    FixParams params;
    bool live = true, backup = true, confirm_overwrite = true;
    std::unique_ptr<Job> job;
    bool rerun_pending = false;
    FixParams rerun_params;
    Doc *rerun_doc = nullptr;
    double changed_at = -1;         // time of the last option change (debounced live update)

    bool menu_on = false;
    bool open_first_run = false, open_overwrite = false, open_about = false, open_controls = false;
    std::string status;
    bool status_error = false;
    double status_time = 0;

    float dpi = 1.0f;
    bool rebuild_fonts = false;
    ImFont *font_big = nullptr;
    int fb_w = 0, fb_h = 0;
    bool running = true;

    // developer/test hooks
    std::string capture_path;
    int capture_frame = -1, frame = 0;
    double capture_delay = 0;
    bool capture_exit = false;
    std::string apply_on_start;

    std::vector<std::string> pending_files;   // received from Explorer / other instances
    int pending_view = -1;
} g;

static double now_s()
{
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return duration<double>(steady_clock::now() - t0).count();
}

static void set_status(const std::string &s, bool error = false)
{
    g.status = s;
    g.status_error = error;
    g.status_time = now_s();
}

static Doc *active_doc() { return g.active >= 0 && g.active < (int)g.docs.size() ? g.docs[g.active].get() : nullptr; }

static int parse_shape(const std::string &s)
{
    std::string v = s;
    for (auto &c : v) c = (char)tolower((unsigned char)c);
    static const char *const n[] = {"flat", "cube", "sphere", "cylinder", "torus", "plane"};
    for (int i = 0; i < 6; i++) if (v == n[i]) return i;
    if (v == "2d") return 0;
    return -1;
}

// Default 3-D camera for a shape (the plane is seen from higher up).
static void reset_camera()
{
    ViewState def;
    g.view.zoom = 0;
    g.view.yaw = def.yaw;
    g.view.pitch = g.view.shape == Shape::Plane ? 0.85f : def.pitch;
    g.view.dist = g.view.shape == Shape::Plane ? 4.1f : def.dist;
    g.view.tx = g.view.ty = g.view.tz = 0;
}

static void set_shape(Shape s)
{
    if (g.view.shape == s) return;
    bool plane_change = (s == Shape::Plane) != (g.view.shape == Shape::Plane);
    g.view.shape = s;
    if (plane_change) reset_camera();
}

// ====================================================================== jobs

static void finish_job(bool wait);

static void start_job(Doc *doc, const FixParams &p)
{
    if (!doc) return;
    if (g.job) {   // cancel the running job and run this one when it stops
        g.job->prog.cancel = true;
        g.rerun_pending = true;
        g.rerun_params = p;
        g.rerun_doc = doc;
        return;
    }
    g.job.reset(new Job);
    Job *j = g.job.get();
    j->doc = doc;
    j->p = p;
    j->started = now_s();
    j->th = std::thread([j]() {
        j->ok = j->doc->engine.run(j->p, j->out, &j->noise, &j->prog);
        j->done = true;
        PostMessageW(g.hwnd, WM_NULL, 0, 0);   // wake the UI
    });
}

// Collects a finished job (or, with wait, cancels and waits for the running one).
static void finish_job(bool wait)
{
    if (!g.job) return;
    if (wait) g.job->prog.cancel = true;
    if (!wait && !g.job->done) return;
    g.job->th.join();
    std::unique_ptr<Job> j = std::move(g.job);
    if (j->ok && !j->prog.cancel) {
        Doc *d = j->doc;
        d->result = std::move(j->out);
        d->has_noise = !j->noise.empty();
        d->noise = std::move(j->noise);
        d->has_result = true;
        d->unsaved = true;
        d->sr = analyze(d->result);
        d->applied = method_name(j->p.method);
        if (j->p.flatten > 0) d->applied += " + flatten";
        if (d == active_doc()) g.textures_dirty = true;
        char buf[160];
        snprintf(buf, sizeof buf, "%s applied in %.2f s", method_name(j->p.method), now_s() - j->started);
        set_status(buf);
    }
    if (g.rerun_pending && !wait) {
        g.rerun_pending = false;
        Doc *d = g.rerun_doc;
        g.rerun_doc = nullptr;
        for (auto &doc : g.docs) if (doc.get() == d) { start_job(d, g.rerun_params); break; }
    }
}

static void apply_fix(FixMethod m)
{
    Doc *d = active_doc();
    if (!d) return;
    g.params.method = m;
    setting_set_str(L"LastParams", params_to_string(g.params));
    start_job(d, g.params);
}

// ====================================================================== documents

static bool open_doc(const std::string &path)
{
    for (size_t i = 0; i < g.docs.size(); i++)
        if (_wcsicmp(widen(g.docs[i]->path).c_str(), widen(path).c_str()) == 0) {
            g.active = (int)i;
            g.textures_dirty = true;
            return true;
        }
    Image img;
    LoadInfo li;
    if (!load_image(path, img, li)) {
        set_status("Could not open " + file_name_of(path) + ": " + li.error, true);
        return false;
    }
    std::unique_ptr<Doc> d(new Doc);
    d->path = path;
    d->format = li.format;
    d->so = analyze(img);
    d->engine.set_source(std::move(img));
    g.docs.push_back(std::move(d));
    g.active = (int)g.docs.size() - 1;
    g.textures_dirty = true;
    g.view.zoom = 0;   // fit
    char buf[256];
    const Image &o = g.docs.back()->original();
    snprintf(buf, sizeof buf, "Opened %s (%d x %d)", file_name_of(path).c_str(), o.w, o.h);
    set_status(buf);
    return true;
}

static void close_doc(int i)
{
    if (i < 0 || i >= (int)g.docs.size()) return;
    Doc *d = g.docs[i].get();
    if (d->unsaved) {
        std::string q = file_name_of(d->path) + " has a fixed result that was not saved.\n\nClose it anyway?";
        if (message_box(g.hwnd, q, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    }
    if (g.job && g.job->doc == d) finish_job(true);
    if (g.rerun_doc == d) { g.rerun_pending = false; g.rerun_doc = nullptr; }
    g.docs.erase(g.docs.begin() + i);
    if (g.active >= (int)g.docs.size()) g.active = (int)g.docs.size() - 1;
    g.textures_dirty = true;
}

static void upload_textures()
{
    Doc *d = active_doc();
    if (!d) {
        g.vp.upload(0, Image());
        g.vp.upload(1, Image());
        g.vp.upload(2, Image());
    } else {
        if (g.uploaded_for != g.active || g.textures_dirty) g.vp.upload(0, d->original());
        g.vp.upload(1, d->has_result ? d->result : Image());
        g.vp.upload(2, d->has_noise ? d->noise : Image());
    }
    g.uploaded_for = g.active;
    g.textures_dirty = false;
}

static std::string suggested_name(const Doc *d, const char *suffix)
{
    std::string p = d->path;
    size_t dot = p.find_last_of('.');
    std::string stem = dot == std::string::npos ? p : p.substr(0, dot);
    std::string ext = can_write(d->format) ? d->format : "png";
    return stem + suffix + "." + ext;
}

static void do_overwrite()
{
    Doc *d = active_doc();
    if (!d || !d->has_result) return;
    std::string err, bak;
    if (overwrite_file(d->path, d->result, g.backup, err, &bak)) {
        d->unsaved = false;
        set_status("Saved over " + file_name_of(d->path) + (bak.empty() ? "" : "  (backup: " + file_name_of(bak) + ")"));
    } else {
        set_status("Could not save " + file_name_of(d->path) + ": " + err, true);
    }
}

static void do_save_as()
{
    Doc *d = active_doc();
    if (!d) return;
    std::string path;
    if (!save_file_dialog(g.hwnd, suggested_name(d, "_seamless"), path)) return;
    std::string err;
    if (save_image(path, d->has_result ? d->result : d->original(), err)) {
        if (_wcsicmp(widen(path).c_str(), widen(d->path).c_str()) == 0) d->unsaved = false;
        set_status("Saved " + file_name_of(path));
    } else {
        set_status("Could not save " + file_name_of(path) + ": " + err, true);
    }
}

static void do_export_noise()
{
    Doc *d = active_doc();
    if (!d || !d->has_noise) return;
    std::string path;
    std::string sug = suggested_name(d, "_noise");
    sug = sug.substr(0, sug.find_last_of('.')) + ".png";
    if (!save_file_dialog(g.hwnd, sug, path)) return;
    std::string err;
    if (save_image(path, d->noise, err)) set_status("Saved noise map " + file_name_of(path));
    else set_status("Could not save " + file_name_of(path) + ": " + err, true);
}

static void do_open()
{
    std::string path;
    if (open_file_dialog(g.hwnd, path)) open_doc(path);
}

static void revert()
{
    Doc *d = active_doc();
    if (!d) return;
    if (g.job && g.job->doc == d) finish_job(true);
    d->result = Image();
    d->noise = Image();
    d->has_result = d->has_noise = d->unsaved = false;
    g.view.show_noise = false;
    g.textures_dirty = true;
    set_status("Reverted to the original");
}

static void toggle_menu(bool on)
{
    bool ok = on ? menu_register() : menu_unregister();
    g.menu_on = menu_is_registered();
    setting_set_dword(L"InContextMenu", g.menu_on ? 1 : 0);
    setting_set_dword(L"MenuPrompted", 1);
    if (!ok) set_status(on ? "Could not add the right-click menu entry" : "Could not remove the right-click menu entry", true);
    else set_status(on ? "Added to Explorer: right-click an image > JAB GameDev Tools > Tiling Seam Inspector"
                       : "Removed from the Explorer right-click menu");
}

static void save_settings()
{
    setting_set_str(L"LastParams", params_to_string(g.params));
    setting_set_dword(L"Shape", (DWORD)g.view.shape);
    setting_set_dword(L"Tiling", (DWORD)g.view.tiling);
    setting_set_dword(L"Grid", g.view.grid ? 1 : 0);
    setting_set_dword(L"Backup", g.backup ? 1 : 0);
    setting_set_dword(L"ConfirmOverwrite", g.confirm_overwrite ? 1 : 0);
    setting_set_dword(L"Live", g.live ? 1 : 0);
    WINDOWPLACEMENT wp = {sizeof wp};
    if (GetWindowPlacement(g.hwnd, &wp)) {
        char buf[96];
        snprintf(buf, sizeof buf, "%ld,%ld,%ld,%ld,%u", wp.rcNormalPosition.left, wp.rcNormalPosition.top,
                 wp.rcNormalPosition.right, wp.rcNormalPosition.bottom, wp.showCmd == SW_SHOWMAXIMIZED ? 1u : 0u);
        setting_set_str(L"Window", buf);
    }
}

static void load_settings()
{
    params_from_string(g.params, setting_get_str(L"LastParams", ""));
    DWORD v;
    if (setting_get_dword(L"Shape", v) && v < (DWORD)Shape::Count) g.view.shape = (Shape)v;
    if (setting_get_dword(L"Tiling", v) && v >= 1 && v <= 8) g.view.tiling = (int)v;
    if (setting_get_dword(L"Grid", v)) g.view.grid = v != 0;
    if (setting_get_dword(L"Backup", v)) g.backup = v != 0;
    if (setting_get_dword(L"ConfirmOverwrite", v)) g.confirm_overwrite = v != 0;
    if (setting_get_dword(L"Live", v)) g.live = v != 0;
}

// ====================================================================== UI helpers

static const ImVec4 kAccent(0.43f, 0.75f, 0.27f, 1.0f);      // JAB green
static const ImVec4 kGood(0.45f, 0.80f, 0.35f, 1.0f), kWarn(0.95f, 0.75f, 0.25f, 1.0f), kBad(0.95f, 0.38f, 0.32f, 1.0f);

static void tooltip(const char *text)
{
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

static void seam_badge(float v)
{
    ImVec4 c = v < 1.35f ? kGood : (v < 2.2f ? kWarn : kBad);
    const char *word = v < 1.35f ? "seamless" : (v < 2.2f ? "faint" : "seam");
    ImGui::TextColored(c, "%.1fx %s", v, word);
}

static void scale_badge(float v)
{
    ImVec4 c = v < 0.3f ? kGood : (v < 0.5f ? kWarn : kBad);
    const char *word = v < 0.3f ? "low" : (v < 0.5f ? "medium" : "high");
    ImGui::TextColored(c, "%.0f%% %s", v * 100.0f, word);
}

static bool section(const char *label)
{
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
    bool open = ImGui::CollapsingHeader(label, ImGuiTreeNodeFlags_DefaultOpen);
    ImGui::PopStyleColor();
    return open;
}

static bool slider(const char *label, float *v, float lo, float hi, const char *fmt, const char *tip)
{
    bool c = ImGui::SliderFloat(label, v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
    if (tip) tooltip(tip);
    if (c) g.changed_at = now_s();
    return c;
}

// ====================================================================== panels

static void draw_menu_bar()
{
    if (!ImGui::BeginMainMenuBar()) return;
    Doc *d = active_doc();
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open...", "Ctrl+O")) do_open();
        if (ImGui::MenuItem("Save over original", "Ctrl+S", false, d && d->has_result && can_write(d->path)))
            g.confirm_overwrite ? (void)(g.open_overwrite = true) : do_overwrite();
        if (ImGui::MenuItem("Save as...", "Ctrl+Shift+S", false, d != nullptr)) do_save_as();
        if (ImGui::MenuItem("Export noise map...", nullptr, false, d && d->has_noise)) do_export_noise();
        ImGui::Separator();
        if (ImGui::MenuItem("Revert to original", nullptr, false, d && d->has_result)) revert();
        if (ImGui::MenuItem("Close image", "Ctrl+W", false, d != nullptr)) close_doc(g.active);
        ImGui::Separator();
        if (ImGui::MenuItem("Exit", "Alt+F4")) PostMessageW(g.hwnd, WM_CLOSE, 0, 0);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        for (int i = 0; i < (int)Shape::Count; i++) {
            char key[4];
            snprintf(key, sizeof key, "%d", i + 1);
            if (ImGui::MenuItem(shape_name((Shape)i), key, g.view.shape == (Shape)i)) set_shape((Shape)i);
        }
        ImGui::Separator();
        ImGui::MenuItem("Tile borders", "G", &g.view.grid);
        ImGui::MenuItem("Crisp pixels when zoomed (2D)", nullptr, &g.view.pixelated);
        ImGui::MenuItem("Auto-rotate (3D)", "R", &g.view.auto_rotate);
        if (ImGui::MenuItem("Reset camera", "F")) reset_camera();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Settings")) {
        bool on = g.menu_on;
        if (ImGui::MenuItem("Show in Explorer right-click menu", nullptr, &on)) toggle_menu(on);
        tooltip("Right-click an image > JAB GameDev Tools > Tiling Seam Inspector. Per user, no admin rights needed.");
        ImGui::Separator();
        ImGui::MenuItem("Keep a .bak backup when saving over", nullptr, &g.backup);
        ImGui::MenuItem("Ask before saving over the original", nullptr, &g.confirm_overwrite);
        ImGui::MenuItem("Update the result while adjusting options", nullptr, &g.live);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("Controls")) g.open_controls = true;
        if (ImGui::MenuItem("About")) g.open_about = true;
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

static void draw_fix_options(FixMethod m)
{
    FixParams &p = g.params;
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.5f);
    if (m == FixMethod::OffsetBlend) {
        if (ImGui::Checkbox("Cut along the best-matching seam", &p.best_cut)) g.changed_at = now_s();
        tooltip("On: the old edges are replaced along the path where the image and its offset copy match best, "
                "with a short feather. Keeps bricks, tiles and other structured textures crisp.\n"
                "Off: a plain gradient blend across a band.");
        slider(p.best_cut ? "Search band" : "Blend width", &p.blend_width, 0.05f, 1.0f, "%.2f",
               "How far into the image the blend (or the seam search) reaches, as a share of half the image.");
        if (p.best_cut) slider("Feather", &p.feather, 0.0f, 0.08f, "%.3f", "Softness across the seam, as a share of the image size.");
        else slider("Irregularity", &p.irregularity, 0.0f, 1.0f, "%.2f", "Wobbles the blend boundary with the noise map so it doesn't read as a straight cross.");
    } else if (m == FixMethod::HistogramBlend) {
        slider("Blend width", &p.blend_width, 0.05f, 1.0f, "%.2f", "How far into the image the blend reaches, as a share of half the image.");
        slider("Irregularity", &p.irregularity, 0.0f, 1.0f, "%.2f", "Wobbles the blend boundary with the noise map.");
    } else {
        if (ImGui::SliderInt("Cells across", &p.cells, 2, 16, "%d", ImGuiSliderFlags_AlwaysClamp)) g.changed_at = now_s();
        tooltip("How many patches across the tile. More cells = smaller patches.");
        slider("Randomize", &p.randomize, 0.0f, 1.0f, "%.2f", "0 keeps every patch where it was (a pure seam fix); 1 places them anywhere (breaks up repetition).");
        slider("Jitter", &p.jitter, 0.0f, 1.0f, "%.2f", "Random offset of the cell centres. 0 = a regular grid.");
        slider("Border softness", &p.softness, 0.02f, 0.3f, "%.2f", "Width of the transition between patches.");
        slider("Border noise", &p.noise_amount, 0.0f, 1.0f, "%.2f", "How much the noise map distorts the patch borders.");
        slider("Noise scale", &p.noise_scale, 1.0f, 24.0f, "%.1f", "Base frequency of the noise map (periods across the tile).");
        slider("Noise from image", &p.structure, 0.0f, 1.0f, "%.2f", "0 = pure fractal noise, 1 = follows the input's own light/dark structure, so borders run along cracks and gaps.");
        slider("Height blend", &p.height_blend, 0.0f, 1.0f, "%.2f", "At patch borders, favour the brighter (higher) sample, like height-based material blending.");
        if (ImGui::Checkbox("Histogram-preserving", &p.hp_cells)) g.changed_at = now_s();
        tooltip("Blend patches with the contrast-preserving operator instead of a plain average.");
        ImGui::SameLine();
        if (ImGui::Checkbox("Rotate", &p.rotate)) g.changed_at = now_s();
        tooltip("Random rotation per patch. Avoid for directional textures (bricks, planks, lit-from-one-side photos).");
        ImGui::SameLine();
        if (ImGui::Checkbox("Flip", &p.flip)) g.changed_at = now_s();
        int seed = (int)p.seed;
        if (ImGui::InputInt("Seed", &seed)) { p.seed = (uint32_t)std::max(0, seed); g.changed_at = now_s(); }
        ImGui::SameLine();
        if (ImGui::Button("New")) { p.seed = (uint32_t)(GetTickCount() * 2654435761u) % 100000u; g.changed_at = now_s(); }
        tooltip("Try another random layout.");
    }
    ImGui::PopItemWidth();
}

static void draw_panel(float x, float y, float w, float h)
{
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::Begin("##panel", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus);
    Doc *d = active_doc();
    const float fs = ImGui::GetFontSize();

    // ---------------------------------------------------------------- image
    if (g.docs.size() > 1) {
        ImGui::SetNextItemWidth(-fs * 2.2f);
        if (ImGui::BeginCombo("##docs", d ? file_name_of(d->path).c_str() : "")) {
            for (int i = 0; i < (int)g.docs.size(); i++) {
                std::string n = file_name_of(g.docs[i]->path) + (g.docs[i]->unsaved ? " *" : "") + "##" + std::to_string(i);
                if (ImGui::Selectable(n.c_str(), i == g.active)) { g.active = i; g.textures_dirty = true; g.view.zoom = 0; }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("x")) close_doc(g.active);
        tooltip("Close this image");
        d = active_doc();
    } else if (d) {
        ImGui::PushFont(g.font_big);
        ImGui::TextUnformatted(file_name_of(d->path).c_str());
        ImGui::PopFont();
    }
    if (!d) {
        ImGui::PushFont(g.font_big);
        ImGui::TextUnformatted("No image open");
        ImGui::PopFont();
        ImGui::TextWrapped("Drop an image here, use File > Open, or right-click an image in Explorer > JAB GameDev Tools.");
        if (ImGui::Button("Open image...", ImVec2(-1, 0))) do_open();
        ImGui::End();
        return;
    }
    const Image &o = d->original();
    static const char *const kinds[] = {"8-bit", "16-bit", "32-bit float"};
    static const char *const chans[] = {"", "gray", "gray + alpha", "RGB", "RGBA"};
    ImGui::TextDisabled("%d x %d  .%s  %s %s", o.w, o.h, d->format.c_str(), kinds[(int)o.kind], chans[std::min(4, std::max(1, o.channels))]);
    if ((o.w & (o.w - 1)) || (o.h & (o.h - 1))) {
        ImGui::SameLine();
        ImGui::TextColored(kWarn, "NPOT");
        tooltip("Not a power-of-two size. Fine for most engines, but some platforms or mip chains prefer 256/512/1024/2048...");
    }

    // ---------------------------------------------------------------- seam check
    if (section("Seam check")) {
        if (ImGui::BeginTable("##seams", d->has_result ? 3 : 2, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, fs * 5.6f);
            ImGui::TableSetupColumn("Original");
            if (d->has_result) ImGui::TableSetupColumn("Result");
            ImGui::TableHeadersRow();
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted("Left | right");
            tooltip("Step across the left/right seam compared with an ordinary step between neighbouring pixels. About 1x means the seam is invisible.");
            ImGui::TableNextColumn(); seam_badge(d->so.seam_x);
            if (d->has_result) { ImGui::TableNextColumn(); seam_badge(d->sr.seam_x); }
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted("Top | bottom");
            tooltip("Same for the top/bottom seam.");
            ImGui::TableNextColumn(); seam_badge(d->so.seam_y);
            if (d->has_result) { ImGui::TableNextColumn(); seam_badge(d->sr.seam_y); }
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted("Repetition");
            tooltip("Share of the brightness variation that is large-scale (lighting gradients, big blotches). High values make the repeat obvious even without seams; use 'Flatten large-scale shading'.");
            ImGui::TableNextColumn(); scale_badge(d->so.large_scale);
            if (d->has_result) { ImGui::TableNextColumn(); scale_badge(d->sr.large_scale); }
            ImGui::EndTable();
        }
    }

    // ---------------------------------------------------------------- preview
    if (section("Preview")) {
        const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2) / 3.0f;
        for (int i = 0; i < (int)Shape::Count; i++) {
            bool sel = g.view.shape == (Shape)i;
            if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(shape_name((Shape)i), ImVec2(bw, 0))) set_shape((Shape)i);
            if (sel) ImGui::PopStyleColor();
            if (i % 3 != 2) ImGui::SameLine();
        }
        ImGui::PushItemWidth(-fs * 5.5f);
        char tfmt[32];
        snprintf(tfmt, sizeof tfmt, "%%d x %d", g.view.tiling);
        ImGui::SliderInt("Tiling", &g.view.tiling, 1, 8, tfmt, ImGuiSliderFlags_AlwaysClamp);
        tooltip("How many times the texture repeats across the preview (3 x 3 is the classic seam check).");
        int show = (int)g.view.show;
        ImGui::TextUnformatted("Show");
        ImGui::SameLine(); ImGui::RadioButton("Result", &show, 0);
        ImGui::SameLine(); ImGui::RadioButton("Original", &show, 1);
        ImGui::SameLine(); ImGui::RadioButton("Split", &show, 2);
        tooltip("Split: original on the left, result on the right. Drag the line in the view. Hold Space to see the original.");
        g.view.show = (Show)show;
        ImGui::Checkbox("Tile borders", &g.view.grid);
        if (d->has_noise) {
            ImGui::SameLine();
            ImGui::Checkbox("Noise map", &g.view.show_noise);
            tooltip("Show the tileable noise map generated from the input (used by Cell Bombing and the irregular blend).");
        }
        if (o.is_hdr()) ImGui::SliderFloat("Exposure", &g.view.exposure, -8.0f, 8.0f, "%+.1f EV");
        ImGui::PopItemWidth();
    }

    // ---------------------------------------------------------------- fix
    if (section("Fix seams & repetition")) {
        const bool busy = g.job != nullptr;
        struct M { FixMethod m; const char *label; const char *desc; } methods[] = {
            {FixMethod::OffsetBlend, "Offset + Edge Blend", "Offsets by half and blends the old edges away. Works on almost anything."},
            {FixMethod::HistogramBlend, "Histogram-Preserving Blend", "Wide blend that keeps contrast (Heitz & Neyret). Best for organic textures: dirt, grass, rock."},
            {FixMethod::CellBomb, "Cell Bombing + Noise", "Rebuilds the tile from random patches with noise-shaped borders. Breaks up repetition."},
        };
        for (auto &mm : methods) {
            bool sel = g.params.method == mm.m && d->has_result;
            ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(0.30f, 0.52f, 0.19f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_Button));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.37f, 0.63f, 0.23f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(fs * 0.6f, fs * 0.45f));
            if (ImGui::Button(mm.label, ImVec2(-1, 0))) apply_fix(mm.m);
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            tooltip(mm.desc);
        }
        if (busy) {
            ImGui::ProgressBar(g.job->prog.value.load(), ImVec2(-fs * 4.5f, 0), "Working...");
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) { g.rerun_pending = false; finish_job(true); set_status("Cancelled"); }
        }
        ImGui::Spacing();
        char hdr[96];
        snprintf(hdr, sizeof hdr, "Options: %s", method_name(g.params.method));
        if (ImGui::TreeNodeEx(hdr, ImGuiTreeNodeFlags_DefaultOpen)) {
            int m = (int)g.params.method;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::Combo("##method", &m, "Offset + Edge Blend\0Histogram-Preserving Blend\0Cell Bombing + Noise\0")) {
                g.params.method = (FixMethod)m;
                if (d->has_result) g.changed_at = now_s();
            }
            draw_fix_options(g.params.method);
            ImGui::TreePop();
        }
        if (ImGui::TreeNodeEx("Reduce repetition", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::PushItemWidth(-fs * 7.5f);
            slider("Flatten shading", &g.params.flatten, 0.0f, 1.0f, "%.2f",
                   "Removes large-scale brightness and colour variation (lighting gradients, big blotches) before fixing. "
                   "This is what makes a seamless tile still look repetitive.");
            if (g.params.flatten > 0)
                slider("Flatten radius", &g.params.flatten_radius, 0.03f, 0.5f, "%.2f", "Features larger than this share of the image are flattened.");
            ImGui::PopItemWidth();
            ImGui::TreePop();
        }
        if (d->has_result && !g.live) {
            if (ImGui::Button("Apply changes", ImVec2(-1, 0))) apply_fix(g.params.method);
        }
    }

    // ---------------------------------------------------------------- save
    if (section("Save")) {
        const bool writable = can_write(d->path);
        ImGui::BeginDisabled(!d->has_result || !writable);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(fs * 0.6f, fs * 0.45f));
        if (ImGui::Button("Save over original", ImVec2(-1, 0))) {
            if (g.confirm_overwrite) g.open_overwrite = true;
            else do_overwrite();
        }
        ImGui::PopStyleVar();
        ImGui::EndDisabled();
        if (!writable) tooltip("This format can't be written. Use Save as... (PNG, TGA, JPEG, BMP, TIFF, HDR).");
        else if (!d->has_result) tooltip("Apply a fix first.");
        else tooltip(d->format == "jpg" || d->format == "jpeg" ? "Re-encodes the JPEG at quality 95." : "Keeps the file's format, bit depth and channels.");
        ImGui::Checkbox("Keep backup (.bak)", &g.backup);
        const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        if (ImGui::Button("Save as...", ImVec2(half, 0))) do_save_as();
        ImGui::SameLine();
        ImGui::BeginDisabled(!d->has_result);
        if (ImGui::Button("Revert", ImVec2(half, 0))) revert();
        ImGui::EndDisabled();
        if (d->has_result)
            ImGui::TextColored(d->unsaved ? kWarn : kGood, d->unsaved ? "Result not saved yet" : "Saved");
    }
    ImGui::End();
}

static void draw_viewport(float x, float y, float w, float h)
{
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##view", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGuiIO &io = ImGui::GetIO();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const int vw = std::max(8, (int)w), vh = std::max(8, (int)h);
    ViewState &v = g.view;
    Doc *d = active_doc();

    if (v.zoom <= 0) g.vp.fit_2d(v, vw, vh);

    ImGui::InvisibleButton("##canvas", ImVec2((float)vw, (float)vh),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    const ImVec2 m = ImVec2(io.MousePos.x - p0.x, io.MousePos.y - p0.y);
    static bool dragging_split = false;
    const Doc *dd = d;
    const float aspect = dd ? (float)dd->original().h / std::max(1, dd->original().w) : 1.0f;

    if (ImGui::IsItemActivated() && v.show == Show::Split && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
        std::fabs(m.x - v.split * vw) < 8.0f * g.dpi)
        dragging_split = true;
    if (!active) dragging_split = false;
    if (hovered && v.show == Show::Split && std::fabs(m.x - v.split * vw) < 8.0f * g.dpi) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

    if (dragging_split) {
        v.split = std::min(0.98f, std::max(0.02f, m.x / vw));
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    } else if (v.shape == Shape::Flat) {
        if (active && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) {
            v.cx -= io.MouseDelta.x / v.zoom;
            v.cy -= io.MouseDelta.y / (v.zoom * aspect);
        }
        if (hovered && io.MouseWheel != 0) {
            float ux = v.cx + (m.x - vw * 0.5f) / v.zoom, uy = v.cy + (m.y - vh * 0.5f) / (v.zoom * aspect);
            v.zoom = std::min(65536.0f, std::max(4.0f, v.zoom * std::pow(1.2f, io.MouseWheel)));
            v.cx = ux - (m.x - vw * 0.5f) / v.zoom;
            v.cy = uy - (m.y - vh * 0.5f) / (v.zoom * aspect);
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) v.zoom = 0;
    } else {
        if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            v.yaw -= io.MouseDelta.x * 0.008f;
            v.pitch = std::min(1.5f, std::max(-1.5f, v.pitch + io.MouseDelta.y * 0.008f));
        } else if (active) {
            float k = v.dist * 0.0012f / g.dpi;
            v.tx -= io.MouseDelta.x * k * std::cos(v.yaw);
            v.tz += io.MouseDelta.x * k * std::sin(v.yaw);
            v.ty += io.MouseDelta.y * k;
        }
        if (hovered && io.MouseWheel != 0) v.dist = std::min(20.0f, std::max(0.6f, v.dist * std::pow(0.88f, io.MouseWheel)));
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) reset_camera();
    }

    ViewState eff = v;
    if (!io.WantTextInput && ImGui::IsKeyDown(ImGuiKey_Space) && eff.show == Show::Result) eff.show = Show::Original;
    if (d && !d->has_result && eff.show == Show::Split) eff.show = Show::Original;
    GLuint tex = g.vp.render(vw, vh, eff, (float)now_s());
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddImage((ImTextureID)(intptr_t)tex, p0, ImVec2(p0.x + vw, p0.y + vh), ImVec2(0, 1), ImVec2(1, 0));

    // overlay
    const float pad = 10.0f * g.dpi;
    char line[256];
    const char *what = !d ? "" : (eff.show == Show::Original ? "Original" : eff.show == Show::Split ? "Original | Result"
                                  : v.show_noise && d->has_noise ? "Noise map" : d->has_result ? "Result" : "Original");
    snprintf(line, sizeof line, "%s  -  %s  -  %d x %d", shape_name(v.shape), what, v.tiling, v.tiling);
    if (d) {
        dl->AddText(ImVec2(p0.x + pad + 1, p0.y + pad + 1), IM_COL32(0, 0, 0, 200), line);
        dl->AddText(ImVec2(p0.x + pad, p0.y + pad), IM_COL32(235, 235, 235, 255), line);
    } else {
        const char *t = "Drop an image here";
        ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(p0.x + (vw - ts.x) * 0.5f, p0.y + (vh - ts.y) * 0.5f), IM_COL32(150, 150, 150, 255), t);
    }
    if (eff.show == Show::Split && d) {
        float sx = p0.x + v.split * vw;
        const float ly = p0.y + pad * 3 + ImGui::GetFontSize();
        dl->AddText(ImVec2(sx - ImGui::CalcTextSize("Original").x - pad, ly), IM_COL32(255, 255, 255, 230), "Original");
        dl->AddText(ImVec2(sx + pad, ly), IM_COL32(255, 255, 255, 230), "Result");
        dl->AddCircleFilled(ImVec2(sx, p0.y + vh * 0.5f), 7.0f * g.dpi, IM_COL32(255, 255, 255, 230));
    }
    const char *hint = v.shape == Shape::Flat ? "Drag: pan   Wheel: zoom   Double-click: fit   Space: hold for original"
                                              : "Left-drag: orbit   Right/middle-drag: pan   Wheel: zoom   Space: hold for original";
    ImVec2 hs = ImGui::CalcTextSize(hint);
    if (d) {
        ImVec2 hp(p0.x + vw - hs.x - pad, p0.y + vh - pad - hs.y);
        dl->AddRectFilled(ImVec2(hp.x - 6 * g.dpi, hp.y - 3 * g.dpi), ImVec2(hp.x + hs.x + 6 * g.dpi, hp.y + hs.y + 3 * g.dpi), IM_COL32(0, 0, 0, 120), 4 * g.dpi);
        dl->AddText(hp, IM_COL32(220, 220, 220, 170), hint);
    }
    if (g.job) {
        const char *t = "Working...";
        dl->AddRectFilled(ImVec2(p0.x + pad, p0.y + pad * 2 + ImGui::GetFontSize()), ImVec2(p0.x + pad + 160 * g.dpi, p0.y + pad * 2 + ImGui::GetFontSize() + 6 * g.dpi), IM_COL32(40, 40, 40, 200));
        dl->AddRectFilled(ImVec2(p0.x + pad, p0.y + pad * 2 + ImGui::GetFontSize()),
                          ImVec2(p0.x + pad + 160 * g.dpi * g.job->prog.value.load(), p0.y + pad * 2 + ImGui::GetFontSize() + 6 * g.dpi), IM_COL32(110, 190, 70, 255));
        (void)t;
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

static void draw_status_bar(float x, float y, float w, float h)
{
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ImGui::GetFontSize() * 0.6f, ImGui::GetFontSize() * 0.2f));
    ImGui::Begin("##status", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
    if (!g.status.empty()) ImGui::TextColored(g.status_error ? kBad : ImVec4(0.75f, 0.75f, 0.75f, 1.0f), "%s", g.status.c_str());
    Doc *d = active_doc();
    if (d && g.view.shape == Shape::Flat) {
        char z[64];
        snprintf(z, sizeof z, "%.0f%%", 100.0f * g.view.zoom / std::max(1, d->original().w));
        ImGui::SameLine(w - ImGui::CalcTextSize(z).x - ImGui::GetFontSize());
        ImGui::TextDisabled("%s", z);
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

static void draw_modals()
{
    const float fs = ImGui::GetFontSize();
    if (g.open_first_run) { ImGui::OpenPopup("Add to the right-click menu?"); g.open_first_run = false; }
    if (g.open_overwrite) { ImGui::OpenPopup("Save over the original?"); g.open_overwrite = false; }
    if (g.open_about) { ImGui::OpenPopup("About Tiling Seam Inspector"); g.open_about = false; }
    if (g.open_controls) { ImGui::OpenPopup("Controls"); g.open_controls = false; }

    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(fs * 30, 0));
    if (ImGui::BeginPopupModal("Add to the right-click menu?", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        ImGui::TextWrapped("Tiling Seam Inspector can add itself to the shared JAB GameDev Tools entry in "
                           "Explorer's right-click menu for image files:");
        ImGui::Spacing();
        ImGui::Indent(fs);
        ImGui::TextColored(kAccent, "Right-click a .png / .tga / .jpg ...");
        ImGui::Text("  JAB GameDev Tools  >  Tiling Seam Inspector  >");
        ImGui::TextDisabled("        Inspect Tiling (3x3)");
        ImGui::TextDisabled("        Inspect on 3D Shape");
        ImGui::TextDisabled("        Make Seamless Copy");
        ImGui::Unindent(fs);
        ImGui::Spacing();
        ImGui::TextWrapped("It is added for your user account only (no admin rights) and shares the menu with other "
                           "JAB tools. You can change this later under Settings.");
        ImGui::TextDisabled("On Windows 11 it is under 'Show more options' (or Shift+right-click).");
        ImGui::Spacing();
        ImGui::Separator();
        float bw = fs * 9;
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - bw * 2 - ImGui::GetStyle().ItemSpacing.x - ImGui::GetStyle().WindowPadding.x);
        if (ImGui::Button("Add to menu", ImVec2(bw, 0)) || ImGui::IsKeyPressed(ImGuiKey_Enter)) {
            set_first_run_answered(true);
            toggle_menu(true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Not now", ImVec2(bw, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            set_first_run_answered(false);
            set_status("Not added. You can add it any time under Settings > Show in Explorer right-click menu.");
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(fs * 28, 0));
    if (ImGui::BeginPopupModal("Save over the original?", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        Doc *d = active_doc();
        if (d) {
            ImGui::TextWrapped("%s will be replaced by the seamless result.", d->path.c_str());
            if (d->format == "jpg" || d->format == "jpeg") ImGui::TextDisabled("The JPEG is re-encoded at quality 95.");
            ImGui::Checkbox("Keep the original as a .bak file next to it", &g.backup);
            bool dont_ask = !g.confirm_overwrite;
            if (ImGui::Checkbox("Don't ask again", &dont_ask)) g.confirm_overwrite = !dont_ask;
            tooltip("You can turn the question back on under Settings.");
        }
        ImGui::Separator();
        float bw = fs * 8;
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - bw * 2 - ImGui::GetStyle().ItemSpacing.x - ImGui::GetStyle().WindowPadding.x);
        if (ImGui::Button("Save over", ImVec2(bw, 0)) || ImGui::IsKeyPressed(ImGuiKey_Enter)) {
            do_overwrite();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(bw, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("About Tiling Seam Inspector", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushFont(g.font_big);
        ImGui::Text("Tiling Seam Inspector %s", TSI_VERSION);
        ImGui::PopFont();
        ImGui::TextDisabled("A JAB GameDev Tool");
        ImGui::Spacing();
        ImGui::TextUnformatted("Histogram-preserving blending after Heitz & Neyret, \"High-Performance By-Example\n"
                               "Noise using a Histogram-Preserving Blending Operator\" (HPG 2018).");
        ImGui::Spacing();
        ImGui::TextDisabled("Uses Dear ImGui (MIT), stb_image / stb_image_write (public domain / MIT)\nand the Roboto font (Apache 2.0).");
        ImGui::Spacing();
        if (ImGui::Button("Close", ImVec2(-1, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Controls", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        static const char *const rows[][2] = {
            {"2D: drag", "pan"}, {"2D: wheel", "zoom at the cursor"}, {"2D: double-click", "fit"},
            {"3D: left-drag", "orbit"}, {"3D: right/middle-drag", "pan"}, {"3D: wheel", "zoom"},
            {"Space (hold)", "show the original"}, {"1 - 6", "Flat 2D, Cube, Sphere, Cylinder, Torus, Plane"},
            {"G", "tile borders"}, {"R", "auto-rotate"}, {"F", "reset camera"}, {"Ctrl+O / Ctrl+S", "open / save over original"},
            {"Ctrl+Shift+S", "save as"}, {"Ctrl+W", "close image"}, {"Drag & drop", "open images"},
        };
        if (ImGui::BeginTable("##keys", 2)) {
            for (auto &r : rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextColored(kAccent, "%s", r[0]);
                ImGui::TableNextColumn(); ImGui::TextUnformatted(r[1]);
            }
            ImGui::EndTable();
        }
        if (ImGui::Button("Close", ImVec2(-1, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static void handle_shortcuts()
{
    ImGuiIO &io = ImGui::GetIO();
    if (io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
    Doc *d = active_doc();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O)) do_open();
    if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S) && d && d->has_result && can_write(d->path))
        g.confirm_overwrite ? (void)(g.open_overwrite = true) : do_overwrite();
    if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S) && d) do_save_as();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_W) && d) close_doc(g.active);
    if (io.KeyCtrl || io.KeyAlt) return;
    for (int i = 0; i < 6; i++)
        if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_1 + i), false)) set_shape((Shape)i);
    if (ImGui::IsKeyPressed(ImGuiKey_G, false)) g.view.grid = !g.view.grid;
    if (ImGui::IsKeyPressed(ImGuiKey_R, false)) g.view.auto_rotate = !g.view.auto_rotate;
    if (ImGui::IsKeyPressed(ImGuiKey_F, false)) reset_camera();
}

static void draw_ui()
{
    draw_menu_bar();
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const float fs = ImGui::GetFontSize();
    const float top = vp->WorkPos.y, status_h = fs + fs * 0.6f;
    const float panel_w = std::min(vp->WorkSize.x * 0.45f, fs * 23.5f);
    const float body_h = vp->WorkSize.y - status_h;
    draw_panel(vp->WorkPos.x, top, panel_w, body_h);
    draw_viewport(vp->WorkPos.x + panel_w, top, vp->WorkSize.x - panel_w, body_h);
    draw_status_bar(vp->WorkPos.x, top + body_h, vp->WorkSize.x, status_h);
    draw_modals();
    handle_shortcuts();
}

// ====================================================================== style & fonts

static void setup_style()
{
    ImGuiStyle &s = ImGui::GetStyle();
    s = ImGuiStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 0;
    s.FrameRounding = 4;
    s.GrabRounding = 4;
    s.PopupRounding = 6;
    s.TabRounding = 4;
    s.WindowBorderSize = 0;
    s.FrameBorderSize = 0;
    s.ItemSpacing = ImVec2(8, 6);
    s.FramePadding = ImVec2(8, 4);
    s.WindowPadding = ImVec2(12, 10);
    ImVec4 *c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.115f, 0.118f, 0.125f, 1.0f);
    c[ImGuiCol_PopupBg] = ImVec4(0.14f, 0.145f, 0.155f, 0.98f);
    c[ImGuiCol_MenuBarBg] = ImVec4(0.09f, 0.092f, 0.10f, 1.0f);
    c[ImGuiCol_FrameBg] = ImVec4(0.19f, 0.20f, 0.21f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.24f, 0.26f, 0.27f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.28f, 0.30f, 0.31f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.22f, 0.235f, 0.25f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.30f, 0.45f, 0.24f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.34f, 0.56f, 0.22f, 1.0f);
    c[ImGuiCol_Header] = ImVec4(0.19f, 0.20f, 0.21f, 1.0f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.25f, 0.30f, 0.22f, 1.0f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.30f, 0.40f, 0.24f, 1.0f);
    c[ImGuiCol_CheckMark] = kAccent;
    c[ImGuiCol_SliderGrab] = ImVec4(0.43f, 0.75f, 0.27f, 0.85f);
    c[ImGuiCol_SliderGrabActive] = kAccent;
    c[ImGuiCol_PlotHistogram] = kAccent;
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.16f, 0.165f, 0.175f, 1.0f);
    c[ImGuiCol_Separator] = ImVec4(0.25f, 0.26f, 0.27f, 1.0f);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);
    s.ScaleAllSizes(g.dpi);
}

static void setup_fonts()
{
    ImGuiIO &io = ImGui::GetIO();
    io.Fonts->Clear();
    const float size = std::round(15.0f * g.dpi), big = std::round(19.0f * g.dpi);
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2013, 0x2014, 0x2026, 0x2026, 0x2190, 0x2193, 0x2264, 0x2265, 0};
    ImFont *f = nullptr;
    char segoe[MAX_PATH];
    if (GetWindowsDirectoryA(segoe, MAX_PATH)) {
        strncat(segoe, "\\Fonts\\segoeui.ttf", MAX_PATH - strlen(segoe) - 1);
        if (GetFileAttributesA(segoe) != INVALID_FILE_ATTRIBUTES) {
            f = io.Fonts->AddFontFromFileTTF(segoe, size + std::round(1.0f * g.dpi), &cfg, ranges);
            if (f) g.font_big = io.Fonts->AddFontFromFileTTF(segoe, big + std::round(1.0f * g.dpi), &cfg, ranges);
        }
    }
    if (!f) {
        f = io.Fonts->AddFontFromMemoryCompressedTTF(roboto_medium_compressed_data, roboto_medium_compressed_size, size, &cfg, ranges);
        g.font_big = io.Fonts->AddFontFromMemoryCompressedTTF(roboto_medium_compressed_data, roboto_medium_compressed_size, big, &cfg, ranges);
    }
    if (!f) { io.Fonts->AddFontDefault(); g.font_big = io.Fonts->Fonts[0]; }
    io.FontDefault = io.Fonts->Fonts[0];
}

// ====================================================================== window

static void process_payload(const std::wstring &payload)
{
    // "OPEN\n<view>\n<file>\n<file>..." or "FOCUS"
    std::vector<std::wstring> lines;
    size_t i = 0;
    while (i <= payload.size()) {
        size_t e = payload.find(L'\n', i);
        if (e == std::wstring::npos) e = payload.size();
        lines.push_back(payload.substr(i, e - i));
        i = e + 1;
    }
    if (lines.empty() || lines[0] != L"OPEN") return;
    if (lines.size() > 1 && !lines[1].empty()) g.pending_view = parse_shape(narrow(lines[1]));
    for (size_t k = 2; k < lines.size(); k++)
        if (!lines[k].empty()) g.pending_files.push_back(narrow(lines[k]));
}

static LRESULT WINAPI wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    switch (msg) {
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) { g.fb_w = LOWORD(lp); g.fb_h = HIWORD(lp); }
        return 0;
    case WM_GETMINMAXINFO: {
        auto *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize.x = (LONG)(720 * g.dpi);
        mm->ptMinTrackSize.y = (LONG)(480 * g.dpi);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT k = 0; k < n; k++) {
            UINT len = DragQueryFileW(drop, k, nullptr, 0);
            std::wstring f(len + 1, L'\0');
            DragQueryFileW(drop, k, &f[0], len + 1);
            f.resize(len);
            g.pending_files.push_back(narrow(f));
        }
        DragFinish(drop);
        return 0;
    }
    case WM_COPYDATA: {
        auto *cds = (COPYDATASTRUCT *)lp;
        if (cds && cds->dwData == 0x54534931 && cds->cbData >= sizeof(wchar_t)) {
            std::wstring payload((const wchar_t *)cds->lpData, cds->cbData / sizeof(wchar_t) - 1);
            process_payload(payload);
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
            return 1;
        }
        return 0;
    }
    case WM_DPICHANGED: {
        g.dpi = HIWORD(wp) / 96.0f;
        g.rebuild_fonts = true;
        const RECT *r = (const RECT *)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CLOSE: {
        int unsaved = 0;
        for (auto &d : g.docs) unsaved += d->unsaved ? 1 : 0;
        if (unsaved) {
            std::string q = unsaved == 1 ? "There is a fixed result that was not saved.\n\nQuit anyway?"
                                         : std::to_string(unsaved) + " images have fixed results that were not saved.\n\nQuit anyway?";
            if (message_box(hwnd, q, MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
        }
        save_settings();
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool create_gl(HWND hwnd)
{
    g.hdc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    int pf = ChoosePixelFormat(g.hdc, &pfd);
    if (!pf || !SetPixelFormat(g.hdc, pf, &pfd)) return false;
    HGLRC legacy = wglCreateContext(g.hdc);
    if (!legacy || !wglMakeCurrent(g.hdc, legacy)) return false;
    g.glrc = legacy;
    // A legacy context is usually the highest compatibility version. If it is older than 3.3,
    // ask for a 3.3 core context explicitly.
    const char *ver = (const char *)glGetString(GL_VERSION);
    int major = ver ? atoi(ver) : 0, minor = 0;
    if (ver) { const char *dot = strchr(ver, '.'); if (dot) minor = atoi(dot + 1); }
    if (major < 3 || (major == 3 && minor < 3)) {
        typedef HGLRC(WINAPI * CreateAttribs)(HDC, HGLRC, const int *);
        auto create = (CreateAttribs)wglGetProcAddress("wglCreateContextAttribsARB");
        if (create) {
            const int attribs[] = {0x2091, 3, 0x2092, 3, 0x9126, 0x00000001, 0};   // 3.3 core
            HGLRC core = create(g.hdc, nullptr, attribs);
            if (core) {
                wglMakeCurrent(nullptr, nullptr);
                wglDeleteContext(legacy);
                wglMakeCurrent(g.hdc, core);
                g.glrc = core;
            }
        }
    }
    typedef BOOL(WINAPI * SwapInterval)(int);
    auto swap = (SwapInterval)wglGetProcAddress("wglSwapIntervalEXT");
    if (swap) swap(1);
    return true;
}

static void capture_frame(const std::string &path)
{
    int w = g.fb_w, h = g.fb_h;
    std::vector<unsigned char> px((size_t)w * h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    Image img;
    img.alloc(w, h);
    img.channels = 3;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int c = 0; c < 4; c++) img.at(x, y)[c] = px[((size_t)(h - 1 - y) * w + x) * 4 + c] / 255.0f;
    std::string err;
    save_image(path, img, err);
}

// ====================================================================== headless

static int run_headless_fix(const std::string &method, const std::string &mode, const std::string &out,
                            const std::vector<std::string> &sets, const std::vector<std::string> &files, bool quiet)
{
    FixParams p;
    if (method == "last") {
        params_from_string(p, setting_get_str(L"LastParams", ""));
    } else if (!parse_method(method.c_str(), p.method)) {
        if (!quiet) message_box(nullptr, "Unknown method '" + method + "'. Use offset, histogram, cellbomb or last.", MB_ICONERROR);
        return 2;
    }
    for (auto &kv : sets) {
        size_t eq = kv.find('=');
        if (eq != std::string::npos) set_param(p, kv.substr(0, eq), kv.substr(eq + 1));
    }
    DWORD bk = 1;
    bool backup = !setting_get_dword(L"Backup", bk) || bk != 0;
    std::string errors;
    int failed = 0;
    for (auto &f : files) {
        Image img, res;
        LoadInfo li;
        if (!load_image(f, img, li)) { errors += file_name_of(f) + ": " + li.error + "\n"; failed++; continue; }
        if (!fix_image(img, p, res)) { errors += file_name_of(f) + ": processing failed\n"; failed++; continue; }
        std::string err, target;
        bool ok;
        if (mode == "overwrite") {
            if (!can_write(f)) { errors += file_name_of(f) + ": this format can't be written\n"; failed++; continue; }
            ok = overwrite_file(f, res, backup, err, nullptr);
            target = f;
        } else {
            if (!out.empty() && files.size() == 1) target = out;
            else {
                size_t dot = f.find_last_of('.');
                std::string stem = dot == std::string::npos ? f : f.substr(0, dot);
                std::string ext = can_write(f) ? li.format : "png";
                target = stem + "_seamless." + ext;
            }
            ok = save_image(target, res, err);
        }
        if (!ok) { errors += file_name_of(target) + ": " + err + "\n"; failed++; }
    }
    if (failed && !quiet) message_box(nullptr, "Could not make a seamless copy:\n\n" + errors, MB_ICONWARNING);
    if (!errors.empty()) fputs(errors.c_str(), stderr);
    return failed ? 1 : 0;
}

// ====================================================================== main

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
    int argc = 0;
    wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) args.push_back(narrow(wargv[i]));
    LocalFree(wargv);

    bool quiet = false, do_reg = false, do_unreg = false, new_window = false;
    std::string fix_method, fix_mode = "copy", fix_out, view_arg, show_arg;
    std::vector<std::string> sets, files;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string &a = args[i];
        auto next = [&]() { return i + 1 < args.size() ? args[++i] : std::string(); };
        if (a == "--quiet" || a == "-q") quiet = true;
        else if (a == "--register") do_reg = true;
        else if (a == "--unregister") do_unreg = true;
        else if (a == "--fix") fix_method = next();
        else if (a == "--copy") fix_mode = "copy";
        else if (a == "--overwrite") fix_mode = "overwrite";
        else if (a == "--out") { fix_mode = "copy"; fix_out = next(); }
        else if (a == "--set") sets.push_back(next());
        else if (a == "--view") view_arg = next();
        else if (a == "--show") show_arg = next();
        else if (a == "--new-window") new_window = true;
        else if (a == "--capture") g.capture_path = next();
        else if (a == "--capture-frame") g.capture_frame = atoi(next().c_str());
        else if (a == "--capture-exit") g.capture_exit = true;
        else if (a == "--capture-delay") g.capture_delay = atof(next().c_str());
        else if (a == "--apply") g.apply_on_start = next();
        else if (a == "--version") { if (!quiet) message_box(nullptr, std::string("Tiling Seam Inspector ") + TSI_VERSION, MB_OK); return 0; }
        else if (a.size() > 1 && a[0] == '-' && a[1] == '-') { /* unknown option: ignore */ }
        else files.push_back(a);
    }

    // ------------------------------------------------ command-line only modes
    if (do_reg || do_unreg) {
        bool ok = do_reg ? menu_register() : menu_unregister();
        setting_set_dword(L"MenuPrompted", 1);
        setting_set_dword(L"InContextMenu", do_reg && ok ? 1 : 0);
        if (!quiet)
            message_box(nullptr, ok ? (do_reg ? "Added to the Explorer right-click menu:\nJAB GameDev Tools > Tiling Seam Inspector"
                                              : "Removed from the Explorer right-click menu.")
                                    : "Could not update the Explorer right-click menu.",
                        ok ? MB_ICONINFORMATION : MB_ICONERROR);
        return ok ? 0 : 1;
    }
    if (!fix_method.empty()) {
        if (files.empty()) { if (!quiet) message_box(nullptr, "--fix needs at least one image file.", MB_ICONERROR); return 2; }
        return run_headless_fix(fix_method, fix_mode, fix_out, sets, files, quiet);
    }

    // ------------------------------------------------ single instance
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\JAB.TilingSeamInspector");
    const bool first = GetLastError() != ERROR_ALREADY_EXISTS;
    if (!first && !new_window && g.capture_path.empty()) {
        std::wstring payload = L"OPEN\n" + widen(view_arg);
        for (auto &f : files) {
            wchar_t full[4096];
            DWORD n = GetFullPathNameW(widen(f).c_str(), 4096, full, nullptr);
            payload += L"\n" + (n && n < 4096 ? std::wstring(full) : widen(f));
        }
        if (forward_to_running_instance(payload)) return 0;
    }

    // ------------------------------------------------ window
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ImGui_ImplWin32_EnableDpiAwareness();
    load_settings();
    g.menu_on = menu_is_registered();
    if (!view_arg.empty()) { int s = parse_shape(view_arg); if (s >= 0) g.view.shape = (Shape)s; }
    reset_camera();
    if (show_arg == "split") g.view.show = Show::Split;
    else if (show_arg == "original") g.view.show = Show::Original;
    else if (show_arg == "noise") g.view.show_noise = true;

    WNDCLASSEXW wc = {sizeof wc};
    wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = TSI_WINDOW_CLASS;
    RegisterClassExW(&wc);

    POINT origin = {0, 0};
    HMONITOR mon = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    g.dpi = ImGui_ImplWin32_GetDpiScaleForMonitor(mon);
    int ww = (int)(1400 * g.dpi), wh = (int)(860 * g.dpi), wx = CW_USEDEFAULT, wy = CW_USEDEFAULT;
    bool maximized = false;
    {
        long l, t, r, b;
        unsigned mx;
        std::string ws = setting_get_str(L"Window", "");
        if (g.capture_path.empty() && sscanf(ws.c_str(), "%ld,%ld,%ld,%ld,%u", &l, &t, &r, &b, &mx) == 5 && r - l > 300 && b - t > 200) {
            RECT rc = {(LONG)l, (LONG)t, (LONG)r, (LONG)b};
            if (MonitorFromRect(&rc, MONITOR_DEFAULTTONULL)) { wx = l; wy = t; ww = r - l; wh = b - t; maximized = mx != 0; }
        }
    }
    g.hwnd = CreateWindowExW(WS_EX_ACCEPTFILES, TSI_WINDOW_CLASS, TSI_TOOL_LABEL, WS_OVERLAPPEDWINDOW, wx, wy, ww, wh,
                             nullptr, nullptr, inst, nullptr);
    if (!g.hwnd || !create_gl(g.hwnd)) {
        message_box(nullptr, "Could not create an OpenGL window. Please update your graphics driver.", MB_ICONERROR);
        return 1;
    }
    g.dpi = ImGui_ImplWin32_GetDpiScaleForHwnd(g.hwnd);
    if (const char *missing = gl_load()) {
        message_box(g.hwnd, std::string("OpenGL 3.3 is required (missing ") + missing + "). Please update your graphics driver.", MB_ICONERROR);
        return 1;
    }
    ShowWindow(g.hwnd, maximized ? SW_SHOWMAXIMIZED : show);
    UpdateWindow(g.hwnd);
    RECT cr;
    GetClientRect(g.hwnd, &cr);
    g.fb_w = cr.right; g.fb_h = cr.bottom;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    setup_style();
    setup_fonts();
    ImGui_ImplWin32_InitForOpenGL(g.hwnd);
    ImGui_ImplOpenGL3_Init("#version 330");

    char err[1024] = "";
    if (!g.vp.init(err, sizeof err)) {
        message_box(g.hwnd, std::string("Could not set up the preview renderer:\n") + err, MB_ICONERROR);
        return 1;
    }

    for (auto &f : files) open_doc(f);
    if (files.empty()) set_status("Open an image: drag & drop, File > Open, or right-click an image in Explorer.");

    // first start: offer the right-click menu (once). An installer may already have registered it.
    if (!first_run_answered()) {
        if (g.menu_on) set_first_run_answered(true);
        else g.open_first_run = true;
    } else if (g.menu_on && !menu_points_here()) {
        menu_register();   // the exe was moved: point the menu at the new location
    }

    if (!g.apply_on_start.empty() && active_doc()) {
        FixMethod m;
        if (parse_method(g.apply_on_start.c_str(), m)) apply_fix(m);
    }

    double last_activity = now_s();
    std::string last_title;
    while (g.running) {
        MSG msg;
        bool had = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            had = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) g.running = false;
        }
        if (!g.running) break;
        if (had) last_activity = now_s();

        // background work and pending input
        finish_job(false);
        if (!g.pending_files.empty()) {
            std::vector<std::string> fl;
            fl.swap(g.pending_files);
            for (auto &f : fl) open_doc(f);
            if (g.pending_view >= 0) set_shape((Shape)g.pending_view);
            g.pending_view = -1;
        }
        if (g.live && g.changed_at > 0 && now_s() - g.changed_at > 0.25 && !ImGui::IsAnyItemActive()) {
            g.changed_at = -1;
            Doc *d = active_doc();
            if (d && d->has_result) apply_fix(g.params.method);
        } else if (!g.live && g.changed_at > 0) {
            g.changed_at = -1;
        }
        if (g.textures_dirty || g.uploaded_for != g.active) upload_textures();

        if (g.rebuild_fonts) {
            g.rebuild_fonts = false;
            setup_style();
            setup_fonts();
            ImGui_ImplOpenGL3_DestroyFontsTexture();
            ImGui_ImplOpenGL3_CreateFontsTexture();
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        draw_ui();
        ImGui::Render();

        Doc *d = active_doc();
        std::string title = d ? file_name_of(d->path) + (d->unsaved ? " *" : "") + "  -  Tiling Seam Inspector" : "Tiling Seam Inspector";
        if (title != last_title) { SetWindowTextW(g.hwnd, widen(title).c_str()); last_title = title; }

        glViewport(0, 0, g.fb_w, g.fb_h);
        glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        g.frame++;
        if (!g.capture_path.empty() && g.capture_frame >= 0 && g.frame >= g.capture_frame && now_s() >= g.capture_delay && !g.job) {
            capture_frame(g.capture_path);
            g.capture_frame = -1;
            if (g.capture_exit) { g.running = false; }
        }
        SwapBuffers(g.hdc);

        // idle: wait for input instead of spinning, unless something is animating
        const bool animating = g.job || (g.view.auto_rotate && g.view.shape != Shape::Flat) || g.changed_at > 0 ||
                               now_s() - last_activity < 0.5 || g.capture_frame >= 0;
        if (!animating) MsgWaitForMultipleObjectsEx(0, nullptr, 250, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }

    finish_job(true);
    g.vp.shutdown();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(g.glrc);
    ReleaseDC(g.hwnd, g.hdc);
    if (IsWindow(g.hwnd)) DestroyWindow(g.hwnd);
    if (mutex) CloseHandle(mutex);
    CoUninitialize();
    return 0;
}
