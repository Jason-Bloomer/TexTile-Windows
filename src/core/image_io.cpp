// Tiling Seam Inspector - image loading and saving. See image_io.h.
#include "image_io.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_FAILURE_USERMSG
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace tsi {

// ------------------------------------------------------------------ files

#ifdef _WIN32
static std::wstring widen(const std::string &s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
static FILE *open_utf8(const std::string &path, const char *mode)
{
    wchar_t wm[8] = {0};
    for (int i = 0; mode[i] && i < 7; i++) wm[i] = (wchar_t)mode[i];
    return _wfopen(widen(path).c_str(), wm);
}
#else
static FILE *open_utf8(const std::string &path, const char *mode) { return fopen(path.c_str(), mode); }
#endif

bool read_file(const std::string &path, std::vector<unsigned char> &data)
{
    FILE *f = open_utf8(path, "rb");
    if (!f) return false;
    data.clear();
    unsigned char buf[1 << 16];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n);
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}

bool write_file(const std::string &path, const void *data, size_t size)
{
    FILE *f = open_utf8(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, size, f) == size;
    ok = (fclose(f) == 0) && ok;
    return ok;
}

std::string ext_of(const std::string &path)
{
    size_t dot = path.find_last_of('.');
    size_t sep = path.find_last_of("/\\");
    if (dot == std::string::npos || (sep != std::string::npos && dot < sep)) {
        // a bare extension such as "png" or ".png"
        if (path.find_first_of("/\\") == std::string::npos && path.size() <= 5) {
            std::string e = path;
            for (auto &c : e) c = (char)tolower((unsigned char)c);
            return e;
        }
        return std::string();
    }
    std::string e = path.substr(dot + 1);
    for (auto &c : e) c = (char)tolower((unsigned char)c);
    return e;
}

const char *const *readable_extensions()
{
    static const char *const exts[] = {
        ".png", ".tga", ".jpg", ".jpeg", ".bmp", ".psd", ".gif", ".hdr", ".pgm", ".ppm", ".pnm",
#ifdef _WIN32
        ".dds", ".tif", ".tiff", ".webp", ".jxr",
#endif
        nullptr};
    return exts;
}

bool can_write(const std::string &path_or_ext)
{
    std::string e = ext_of(path_or_ext);
    if (!e.empty() && e[0] == '.') e.erase(0, 1);
    if (e == "png" || e == "jpg" || e == "jpeg" || e == "tga" || e == "bmp" || e == "hdr") return true;
#ifdef _WIN32
    if (e == "tif" || e == "tiff") return true;
#endif
    return false;
}

// ------------------------------------------------------------------ load

static bool stb_load(const std::vector<unsigned char> &d, Image &out, std::string &err)
{
    int w = 0, h = 0, comp = 0;
    const stbi_uc *p = d.data();
    int n = (int)d.size();
    if (stbi_is_hdr_from_memory(p, n)) {
        float *f = stbi_loadf_from_memory(p, n, &w, &h, &comp, 4);
        if (!f) { err = stbi_failure_reason() ? stbi_failure_reason() : "unreadable"; return false; }
        out.alloc(w, h);
        memcpy(out.px.data(), f, (size_t)w * h * 4 * sizeof(float));
        stbi_image_free(f);
        out.kind = PixelKind::F32;
    } else if (stbi_is_16_bit_from_memory(p, n)) {
        stbi_us *s = stbi_load_16_from_memory(p, n, &w, &h, &comp, 4);
        if (!s) { err = stbi_failure_reason() ? stbi_failure_reason() : "unreadable"; return false; }
        out.alloc(w, h);
        for (size_t i = 0; i < (size_t)w * h * 4; i++) out.px[i] = s[i] / 65535.0f;
        stbi_image_free(s);
        out.kind = PixelKind::U16;
    } else {
        stbi_uc *s = stbi_load_from_memory(p, n, &w, &h, &comp, 4);
        if (!s) { err = stbi_failure_reason() ? stbi_failure_reason() : "unreadable"; return false; }
        out.alloc(w, h);
        for (size_t i = 0; i < (size_t)w * h * 4; i++) out.px[i] = s[i] / 255.0f;
        stbi_image_free(s);
        out.kind = PixelKind::U8;
    }
    out.channels = comp < 1 ? 4 : comp;
    return true;
}

bool load_image(const std::string &path, Image &out, LoadInfo &info)
{
    info.format = ext_of(path);
    info.error.clear();
    out = Image();
#ifdef _WIN32
    const std::string &e = info.format;
    bool wic_first = (e == "tif" || e == "tiff" || e == "webp" || e == "jxr" || e == "wdp" || e == "dds");
    if (wic_first) {
        if (wic_load(path, out, info.error)) return true;
        std::string wic_err = info.error;
        std::vector<unsigned char> d;
        if (read_file(path, d) && stb_load(d, out, info.error)) return true;
        info.error = wic_err;
        return false;
    }
#endif
    std::vector<unsigned char> d;
    if (!read_file(path, d)) { info.error = "cannot open the file"; return false; }
    if (d.empty()) { info.error = "the file is empty"; return false; }
    if (stb_load(d, out, info.error)) return true;
#ifdef _WIN32
    std::string stb_err = info.error;
    if (wic_load(path, out, info.error)) return true;
    info.error = stb_err;
#endif
    return false;
}

// ------------------------------------------------------------------ save

static void to_vec(void *ctx, void *data, int size)
{
    auto *v = (std::vector<unsigned char> *)ctx;
    v->insert(v->end(), (unsigned char *)data, (unsigned char *)data + size);
}

// Packs the RGBA floats into n channels of 8-bit (n = 1..4).
static std::vector<unsigned char> pack8(const Image &img, int n)
{
    std::vector<unsigned char> o(img.count() * n);
    for (size_t i = 0; i < img.count(); i++) {
        const float *p = &img.px[i * 4];
        float v[4];
        if (n <= 2) { v[0] = p[0]; v[1] = p[3]; }
        else { v[0] = p[0]; v[1] = p[1]; v[2] = p[2]; v[3] = p[3]; }
        for (int c = 0; c < n; c++) o[i * n + c] = (unsigned char)std::lround(std::min(1.0f, std::max(0.0f, v[c])) * 255.0f);
    }
    return o;
}

static uint32_t crc32_of(const unsigned char *d, size_t n, uint32_t crc = 0)
{
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = table[(crc ^ d[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static void put32(std::vector<unsigned char> &v, uint32_t x)
{
    v.push_back((unsigned char)(x >> 24)); v.push_back((unsigned char)(x >> 16));
    v.push_back((unsigned char)(x >> 8)); v.push_back((unsigned char)x);
}

static void png_chunk(std::vector<unsigned char> &out, const char *type, const std::vector<unsigned char> &data)
{
    put32(out, (uint32_t)data.size());
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    put32(out, crc32_of(&out[start], out.size() - start));
}

// 16-bit PNG (stb_image_write only writes 8-bit). Adaptive per-row filtering, zlib via stb.
static bool encode_png16(const Image &img, int n, std::vector<unsigned char> &out)
{
    const int bpp = n * 2;
    const size_t stride = (size_t)img.w * bpp;
    std::vector<unsigned char> raw(stride * img.h);
    for (int y = 0; y < img.h; y++)
        for (int x = 0; x < img.w; x++) {
            const float *p = img.at(x, y);
            float v[4];
            if (n <= 2) { v[0] = p[0]; v[1] = p[3]; }
            else { v[0] = p[0]; v[1] = p[1]; v[2] = p[2]; v[3] = p[3]; }
            for (int c = 0; c < n; c++) {
                unsigned s = (unsigned)std::lround(std::min(1.0f, std::max(0.0f, v[c])) * 65535.0f);
                raw[y * stride + x * bpp + c * 2] = (unsigned char)(s >> 8);
                raw[y * stride + x * bpp + c * 2 + 1] = (unsigned char)s;
            }
        }
    std::vector<unsigned char> filt((stride + 1) * img.h), line(stride), best(stride);
    for (int y = 0; y < img.h; y++) {
        const unsigned char *cur = &raw[y * stride];
        const unsigned char *prev = y ? &raw[(y - 1) * stride] : nullptr;
        long best_score = -1;
        int best_type = 0;
        for (int type = 0; type < 5; type++) {
            long score = 0;
            for (size_t i = 0; i < stride; i++) {
                int a = i >= (size_t)bpp ? cur[i - bpp] : 0;
                int b = prev ? prev[i] : 0;
                int c = (prev && i >= (size_t)bpp) ? prev[i - bpp] : 0;
                int pred = 0;
                switch (type) {
                case 1: pred = a; break;
                case 2: pred = b; break;
                case 3: pred = (a + b) >> 1; break;
                case 4: {
                    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
                    pred = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                } break;
                }
                unsigned char v = (unsigned char)(cur[i] - pred);
                line[i] = v;
                score += (signed char)v < 0 ? -(signed char)v : (signed char)v;
            }
            if (best_score < 0 || score < best_score) { best_score = score; best_type = type; best = line; }
        }
        filt[y * (stride + 1)] = (unsigned char)best_type;
        memcpy(&filt[y * (stride + 1) + 1], best.data(), stride);
    }
    int zlen = 0;
    unsigned char *z = stbi_zlib_compress(filt.data(), (int)filt.size(), &zlen, 8);
    if (!z) return false;
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    out.assign(sig, sig + 8);
    std::vector<unsigned char> ihdr;
    put32(ihdr, (uint32_t)img.w);
    put32(ihdr, (uint32_t)img.h);
    static const unsigned char color_type[5] = {0, 0, 4, 2, 6};
    ihdr.push_back(16);
    ihdr.push_back(color_type[n]);
    ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    png_chunk(out, "IHDR", ihdr);
    png_chunk(out, "IDAT", std::vector<unsigned char>(z, z + zlen));
    free(z);
    png_chunk(out, "IEND", {});
    return true;
}

bool save_image(const std::string &path, const Image &img, std::string &error, int jpeg_quality)
{
    if (img.empty()) { error = "nothing to save"; return false; }
    const std::string e = ext_of(path);
    const int ch = std::min(4, std::max(1, img.channels));
    std::vector<unsigned char> out;
    bool ok = false;

    if (e == "png") {
        if (img.kind == PixelKind::U16) ok = encode_png16(img, ch, out);
        else {
            auto d = pack8(img, ch);
            ok = stbi_write_png_to_func(to_vec, &out, img.w, img.h, ch, d.data(), img.w * ch) != 0;
        }
    } else if (e == "jpg" || e == "jpeg") {
        int n = img.is_gray() ? 1 : 3;
        auto d = pack8(img, n == 1 ? 1 : 3);
        ok = stbi_write_jpg_to_func(to_vec, &out, img.w, img.h, n, d.data(), std::min(100, std::max(1, jpeg_quality))) != 0;
    } else if (e == "tga") {
        auto d = pack8(img, ch);
        ok = stbi_write_tga_to_func(to_vec, &out, img.w, img.h, ch, d.data()) != 0;
    } else if (e == "bmp") {
        int n = img.has_alpha() ? 4 : 3;
        auto d = pack8(img, n);
        ok = stbi_write_bmp_to_func(to_vec, &out, img.w, img.h, n, d.data()) != 0;
    } else if (e == "hdr") {
        int n = img.is_gray() ? 1 : 3;
        std::vector<float> d(img.count() * n);
        for (size_t i = 0; i < img.count(); i++)
            for (int c = 0; c < n; c++) d[i * n + c] = std::max(0.0f, img.px[i * 4 + c]);
        ok = stbi_write_hdr_to_func(to_vec, &out, img.w, img.h, n, d.data()) != 0;
#ifdef _WIN32
    } else if (e == "tif" || e == "tiff") {
        return wic_save(path, img, error);
#endif
    } else {
        error = "cannot write ." + e + " files (save as PNG, TGA, JPEG, BMP, TIFF or HDR)";
        return false;
    }
    if (!ok) { error = "encoding failed"; return false; }
    if (!write_file(path, out.data(), out.size())) { error = "cannot write the file (is it read-only or open elsewhere?)"; return false; }
    return true;
}

} // namespace tsi
