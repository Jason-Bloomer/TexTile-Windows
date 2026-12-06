// Tiling Seam Inspector - seam and repetition fixes (portable C++17, no platform headers).
//
// Three one-click methods, all of which produce an image whose left/right and top/bottom edges
// meet without a visible seam:
//
//  OffsetBlend     The classic "offset by half and blend": the image is blended with a copy of
//                  itself shifted by half its size, using a mask that is 0 at the edges (where the
//                  shifted copy is continuous) and 1 in the middle (where the original is). Two
//                  separable passes (X, then Y) so the shifted copy's own centre cross never shows.
//  HistogramBlend  Same masks, but the blend is done with the histogram-preserving operator of
//                  Heitz & Neyret 2018: colours are decorrelated (PCA), each channel is mapped to
//                  a standard Gaussian, blended with variance-preserving weights, and mapped back.
//                  The transition band keeps the source's contrast and value distribution instead
//                  of turning into a blurry, washed-out ghost.
//  CellBomb        Texture bombing baked into the tile: a toroidal grid of jittered cells, each
//                  showing a randomly placed (optionally rotated/flipped) patch of the source.
//                  Cell borders are distorted by a tileable noise map generated from the input
//                  (fBm mixed with the input's own luminance structure) and favour the brighter
//                  ("higher") sample, then blended linearly or with the histogram-preserving
//                  operator. Breaks up large features that make repetition obvious.
//
// An optional pre-pass ("flatten") removes large-scale shading, the main cause of visible
// repetition even in perfectly seamless tiles.
#pragma once
#include "image.h"
#include <atomic>
#include <cstdint>
#include <string>

namespace tsi {

enum class FixMethod { OffsetBlend = 0, HistogramBlend = 1, CellBomb = 2 };

struct FixParams {
    FixMethod method = FixMethod::HistogramBlend;

    // pre-pass: remove large-scale shading (reduces visible repetition), all methods
    float flatten = 0.0f;          // 0..1 strength
    float flatten_radius = 0.15f;  // blur radius as a fraction of min(w, h)

    // OffsetBlend / HistogramBlend
    float blend_width = 0.5f;      // 0.05..1: share of each half of the image that is blended
    float irregularity = 0.3f;     // 0..1: how much the noise map wobbles the blend boundary
    bool best_cut = true;          // OffsetBlend only: blend along the best-matching seam (min-cut) instead of a band
    float feather = 0.015f;        // width of the feather across that seam, fraction of min(w, h)

    // CellBomb
    int cells = 4;                 // cells across (2..32)
    float jitter = 0.8f;           // 0..1 random offset of cell centres
    float randomize = 1.0f;        // 0 = keep the layout (seam fix only) .. 1 = fully random placement
    float softness = 0.06f;        // 0.02..0.4 cell border softness (in cell units)
    float noise_amount = 0.35f;    // 0..1 border distortion by the noise map
    float noise_scale = 6.0f;      // noise base frequency (periods across the tile)
    float structure = 0.5f;        // noise map: 0 = pure fBm .. 1 = follows the input's luminance
    float height_blend = 0.6f;     // 0..1 favour the brighter sample at cell borders
    bool rotate = false;           // random rotation per cell (avoid for directional textures)
    bool flip = false;             // random mirror per cell
    bool hp_cells = true;          // histogram-preserving blend between cells
    uint32_t seed = 1;
};

struct SeamStats {
    float seam_x = 0;       // average step across the left/right seam / average interior step (~1 = invisible)
    float seam_y = 0;       // same for top/bottom
    float large_scale = 0;  // share of the luminance variation that is large-scale (0..1); high = repetition shows
};

SeamStats analyze(const Image &img);

struct Progress {
    std::atomic<float> value{0.0f};
    std::atomic<bool> cancel{false};
};

// Holds one source image and caches the expensive intermediate results (flattened source,
// Gaussianised source, noise map) so that changing a slider re-runs quickly.
// Not thread-safe: run one job at a time per engine.
class FixEngine {
public:
    FixEngine();
    ~FixEngine();
    FixEngine(const FixEngine &) = delete;
    FixEngine &operator=(const FixEngine &) = delete;

    void set_source(const Image &src);
    void set_source(Image &&src);
    const Image &source() const;
    void release_cache();   // frees the cached intermediates (they are rebuilt on the next run)

    // Writes the result to out (same size and metadata as the source). If noise is given and the
    // method uses a noise map, it receives that map (1-channel, 16-bit). Returns false if cancelled.
    bool run(const FixParams &p, Image &out, Image *noise = nullptr, Progress *progress = nullptr);

    // The tileable noise map the given parameters would use (for display/export).
    bool noise_map(const FixParams &p, Image &out, Progress *progress = nullptr);

private:
    struct Impl;
    Impl *d;
};

// Convenience: one-shot fix without caching.
bool fix_image(const Image &src, const FixParams &p, Image &out, Image *noise = nullptr, Progress *progress = nullptr);

const char *method_name(FixMethod m);

// Parameters as "key=value" pairs separated by ';' (for settings and the command line).
// Keys: method flatten flatten_radius blend_width irregularity best_cut feather cells jitter randomize softness
//       noise_amount noise_scale structure height_blend rotate flip hp_cells seed
std::string params_to_string(const FixParams &p);
void params_from_string(FixParams &p, const std::string &s);   // unknown keys are ignored
bool set_param(FixParams &p, const std::string &key, const std::string &value);
// "offset" | "histogram" | "cellbomb" (also accepts the method names); false if unknown.
bool parse_method(const char *s, FixMethod &m);

} // namespace tsi
