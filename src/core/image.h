// Tiling Seam Inspector - core image type (portable, no platform headers).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tsi {

// How the pixels were stored in the source file. Processing always happens in float.
enum class PixelKind { U8, U16, F32 };

// RGBA float image, row-major, top row first. Values stay in the file's own encoding
// (0..1 sRGB-encoded for LDR files, linear radiance for .hdr), so untouched pixels round-trip exactly.
struct Image {
    int w = 0, h = 0;
    std::vector<float> px;          // w*h*4
    int channels = 4;               // channels the file had: 1 gray, 2 gray+alpha, 3 RGB, 4 RGBA
    PixelKind kind = PixelKind::U8;

    bool empty() const { return w <= 0 || h <= 0 || px.empty(); }
    size_t count() const { return (size_t)w * (size_t)h; }
    void alloc(int W, int H) { w = W; h = H; px.assign((size_t)W * H * 4, 0.0f); }
    float *at(int x, int y) { return &px[((size_t)y * w + x) * 4]; }
    const float *at(int x, int y) const { return &px[((size_t)y * w + x) * 4]; }
    // Same metadata, same size, pixels zeroed.
    Image like() const { Image o; o.channels = channels; o.kind = kind; o.alloc(w, h); return o; }
    bool has_alpha() const { return channels == 2 || channels == 4; }
    bool is_gray() const { return channels <= 2; }
    bool is_hdr() const { return kind == PixelKind::F32; }
};

inline float luma(const float *p) { return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]; }

} // namespace tsi
