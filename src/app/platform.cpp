// Tiling Seam Inspector - Windows integration. See platform.h.
#include "platform.h"

#include <commdlg.h>
#include <shlobj.h>

#include <algorithm>
#include <cwchar>
#include <vector>

#include "../core/image_io.h"
#include "jabmenu.h"

namespace tsi {

static const wchar_t *const kSettingsKey = L"Software\\JAB GameDev Tools\\TilingSeamInspector";

// Every image type the tool can open. Mirrors Channel Packer's list so both tools appear together.
static const wchar_t *const kTargets[] = {L".png", L".tga", L".jpg", L".jpeg", L".bmp", L".psd", L".gif", L".hdr",
                                          L".dds", L".tif", L".tiff", L".pgm", L".ppm", L".pnm", L".webp", L".jxr", nullptr};

// Right-click > JAB GameDev Tools > Tiling Seam Inspector > ...
static const JabMenuItem kItems[] = {
    {L"open", L"Inspect Tiling (3\x00D7" L"3)", L"", 0},
    {L"open3d", L"Inspect on 3D Shape", L"--view sphere", 0},
    {L"copy", L"Make Seamless Copy", L"--fix last --copy", 1},
};

std::wstring widen(const std::string &s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string narrow(const std::wstring &s)
{
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string o((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &o[0], n, nullptr, nullptr);
    return o;
}

std::wstring exe_path()
{
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
        if (n < buf.size()) return std::wstring(buf.data(), n);
        buf.resize(buf.size() * 2);
    }
}

std::string file_name_of(const std::string &path)
{
    size_t s = path.find_last_of("/\\");
    return s == std::string::npos ? path : path.substr(s + 1);
}

// ------------------------------------------------------------------ settings

bool setting_get_dword(const wchar_t *name, DWORD &v)
{
    DWORD size = sizeof v, type = 0;
    return RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, &type, &v, &size) == ERROR_SUCCESS;
}

void setting_set_dword(const wchar_t *name, DWORD v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof v);
    RegCloseKey(k);
}

std::string setting_get_str(const wchar_t *name, const std::string &def)
{
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes == 0)
        return def;
    std::wstring w(bytes / sizeof(wchar_t) + 1, L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_SZ, nullptr, &w[0], &bytes) != ERROR_SUCCESS) return def;
    w.resize(wcslen(w.c_str()));
    return narrow(w);
}

void setting_set_str(const wchar_t *name, const std::string &v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    std::wstring w = widen(v);
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)w.c_str(), (DWORD)((w.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
}

// ------------------------------------------------------------------ JAB menu

bool menu_register()
{
    std::wstring exe = exe_path();
    JabTool t = {TSI_TOOL_ID, TSI_TOOL_LABEL, exe.c_str(), nullptr, kTargets, kItems, (int)(sizeof kItems / sizeof kItems[0])};
    size_t n = 0;
    const void *ico = jab_menu_resource(GetModuleHandleW(nullptr), TSI_RES_JABICO, &n);
    return jab_menu_register(&t, ico, n, nullptr) != FALSE;
}

bool menu_unregister() { return jab_menu_unregister(TSI_TOOL_ID) != FALSE; }

bool menu_is_registered() { return jab_menu_is_registered(TSI_TOOL_ID) != FALSE; }

bool menu_points_here()
{
    wchar_t buf[2048];
    DWORD bytes = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Classes\\JAB.GameDevTools\\Tools\\" TSI_TOOL_ID L"\\shell\\01_open\\command",
                     nullptr, RRF_RT_REG_SZ, nullptr, buf, &bytes) != ERROR_SUCCESS)
        return false;
    std::wstring cmd(buf), want = L"\"" + exe_path() + L"\"";
    if (cmd.size() < want.size()) return false;
    return CompareStringOrdinal(cmd.c_str(), (int)want.size(), want.c_str(), (int)want.size(), TRUE) == CSTR_EQUAL;
}

bool first_run_answered()
{
    DWORD v = 0;
    return setting_get_dword(L"MenuPrompted", v) && v != 0;
}

void set_first_run_answered(bool added)
{
    setting_set_dword(L"MenuPrompted", 1);
    setting_set_dword(L"InContextMenu", added ? 1 : 0);
}

// ------------------------------------------------------------------ dialogs

bool open_file_dialog(HWND owner, std::string &path)
{
    std::wstring pattern;
    for (const char *const *e = readable_extensions(); *e; e++) {
        if (!pattern.empty()) pattern += L";";
        pattern += L"*" + widen(*e);
    }
    std::wstring filter = L"Images (" + pattern + L")";
    filter.push_back(L'\0');
    filter += pattern;
    filter.push_back(L'\0');
    filter += L"All files (*.*)";
    filter.push_back(L'\0');
    filter += L"*.*";
    filter.push_back(L'\0');
    wchar_t file[4096] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = 4096;
    ofn.lpstrTitle = L"Open texture";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return false;
    path = narrow(file);
    return true;
}

bool save_file_dialog(HWND owner, const std::string &suggested, std::string &path)
{
    static const wchar_t filter[] =
        L"PNG (*.png)\0*.png\0TGA (*.tga)\0*.tga\0JPEG (*.jpg)\0*.jpg;*.jpeg\0BMP (*.bmp)\0*.bmp\0TIFF (*.tif)\0*.tif;*.tiff\0"
        L"Radiance HDR (*.hdr)\0*.hdr\0";
    static const char *const exts[] = {"png", "tga", "jpg", "bmp", "tif", "hdr"};
    std::string e = ext_of(suggested);
    DWORD index = 1;
    for (int i = 0; i < 6; i++)
        if (e == exts[i] || (i == 2 && e == "jpeg") || (i == 4 && e == "tiff")) index = (DWORD)i + 1;
    wchar_t file[4096];
    std::wstring s = widen(suggested);
    wcsncpy(file, s.c_str(), 4095);
    file[4095] = 0;
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.nFilterIndex = index;
    ofn.lpstrFile = file;
    ofn.nMaxFile = 4096;
    ofn.lpstrDefExt = L"png";
    ofn.lpstrTitle = L"Save seamless texture as";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOREADONLYRETURN;
    if (!GetSaveFileNameW(&ofn)) return false;
    path = narrow(file);
    if (!can_write(path)) path += std::string(".") + exts[std::min<DWORD>(5, std::max<DWORD>(1, ofn.nFilterIndex) - 1)];
    return true;
}

// ------------------------------------------------------------------ overwrite

bool overwrite_file(const std::string &target, const Image &img, bool backup, std::string &error, std::string *backup_path)
{
    std::wstring wt = widen(target);
    DWORD attr = GetFileAttributesW(wt.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY)) { error = "the file is read-only"; return false; }
    std::string e = ext_of(target);
    size_t dot = target.find_last_of('.');
    std::string tmp = target.substr(0, dot) + ".tsi-tmp." + e;
    if (!save_image(tmp, img, error)) { DeleteFileW(widen(tmp).c_str()); return false; }
    if (backup) {
        std::string bak = target + ".bak";
        if (!CopyFileW(wt.c_str(), widen(bak).c_str(), FALSE)) {
            DeleteFileW(widen(tmp).c_str());
            error = "could not write the backup " + file_name_of(bak);
            return false;
        }
        if (backup_path) *backup_path = bak;
    }
    if (!MoveFileExW(widen(tmp).c_str(), wt.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD err = GetLastError();
        DeleteFileW(widen(tmp).c_str());
        error = err == ERROR_SHARING_VIOLATION || err == ERROR_ACCESS_DENIED
                    ? "the file is open in another program or not writable"
                    : "could not replace the file (error " + std::to_string(err) + ")";
        return false;
    }
    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, wt.c_str(), nullptr);   // refresh Explorer thumbnails
    return true;
}

// ------------------------------------------------------------------ single instance

bool forward_to_running_instance(const std::wstring &payload)
{
    HWND w = FindWindowW(TSI_WINDOW_CLASS, nullptr);
    for (int i = 0; !w && i < 100; i++) {   // another instance may still be starting up
        Sleep(50);
        w = FindWindowW(TSI_WINDOW_CLASS, nullptr);
    }
    if (!w) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    AllowSetForegroundWindow(pid);
    COPYDATASTRUCT cds;
    cds.dwData = 0x54534931;   // 'TSI1'
    cds.cbData = (DWORD)((payload.size() + 1) * sizeof(wchar_t));
    cds.lpData = (void *)payload.c_str();
    DWORD_PTR res = 0;
    if (!SendMessageTimeoutW(w, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 8000, &res)) return false;
    return res == 1;
}

int message_box(HWND owner, const std::string &text, UINT flags)
{
    return MessageBoxW(owner, widen(text).c_str(), TSI_TOOL_LABEL, flags);
}

} // namespace tsi
