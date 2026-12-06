// Tiling Seam Inspector - seam and repetition fixes. See seamfix.h for the methods.
#include "seamfix.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace tsi {

static const float PI = 3.14159265358979f;

// ------------------------------------------------------------------ helpers

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline float smoothstep(float e0, float e1, float x)
{
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
static inline int wrapi(int i, int n) { i %= n; return i < 0 ? i + n : i; }
static inline int mirrori(int i, int n)
{
    if (n == 1) return 0;
    int period = 2 * n;
    i = wrapi(i, period);
    return i < n ? i : period - 1 - i;
}

static inline uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return x;
}
static inline uint32_t hash4(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return hash32(a ^ hash32(b ^ hash32(c ^ hash32(d + 0x9e3779b9U))));
}
static inline float hash01(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return (hash4(a, b, c, d) >> 8) * (1.0f / 16777216.0f);
}

static bool cancelled(Progress *p) { return p && p->cancel.load(std::memory_order_relaxed); }

// Runs f(y) for every row on all cores. Reports progress in [p0, p1]. Returns false if cancelled.
template <class F>
static bool parallel_rows(int h, F &&f, Progress *prog = nullptr, float p0 = 0, float p1 = 1)
{
    unsigned n = std::max(1u, std::min(32u, std::thread::hardware_concurrency()));
    if (h < 64) n = 1;
    std::atomic<int> next{0}, done{0};
    auto work = [&]() {
        for (;;) {
            if (cancelled(prog)) return;
            int y0 = next.fetch_add(8);
            if (y0 >= h) return;
            int y1 = std::min(h, y0 + 8);
            for (int y = y0; y < y1; y++) f(y);
            int d = done.fetch_add(y1 - y0) + (y1 - y0);
            if (prog) prog->value.store(p0 + (p1 - p0) * (float)d / (float)h, std::memory_order_relaxed);
        }
    };
    std::vector<std::thread> th;
    for (unsigned i = 1; i < n; i++) th.emplace_back(work);
    work();
    for (auto &t : th) t.join();
    return !cancelled(prog);
}

// Box blur of one contiguous plane, repeated `passes` times (3 passes ~ Gaussian).
// Edges wrap (tileable data) or mirror. Both directions use running sums over whole rows,
// so the vertical pass streams memory instead of walking columns.
static void blur_plane(float *plane, int w, int h, int radius, bool wrap, int passes = 3)
{
    if (radius < 1) return;
    std::vector<float> tmp((size_t)w * h);
    auto idx = [&](int i, int n) { return wrap ? wrapi(i, n) : mirrori(i, n); };
    const float inv = 1.0f / (2 * radius + 1);
    for (int pass = 0; pass < passes; pass++) {
        parallel_rows(h, [&](int y) {
            const float *row = plane + (size_t)y * w;
            float *dst = &tmp[(size_t)y * w];
            double s = 0;
            for (int i = -radius; i <= radius; i++) s += row[idx(i, w)];
            for (int x = 0; x < w; x++) {
                dst[x] = (float)(s * inv);
                s += row[idx(x + radius + 1, w)] - row[idx(x - radius, w)];
            }
        });
        const int strip = 512;
        const int nstrips = (w + strip - 1) / strip;
        parallel_rows(nstrips, [&](int sidx) {
            const int x0 = sidx * strip, x1 = std::min(w, x0 + strip), n = x1 - x0;
            std::vector<double> acc((size_t)n, 0.0);
            for (int i = -radius; i <= radius; i++) {
                const float *r = &tmp[(size_t)idx(i, h) * w + x0];
                for (int x = 0; x < n; x++) acc[x] += r[x];
            }
            for (int y = 0; y < h; y++) {
                float *dst = plane + (size_t)y * w + x0;
                const float *add = &tmp[(size_t)idx(y + radius + 1, h) * w + x0];
                const float *sub = &tmp[(size_t)idx(y - radius, h) * w + x0];
                for (int x = 0; x < n; x++) {
                    dst[x] = (float)(acc[x] * inv);
                    acc[x] += add[x] - sub[x];
                }
            }
        });
    }
}

// Box blur of the first `use` channels of an interleaved buffer with nch channels per pixel.
static void box_blur(std::vector<float> &data, int w, int h, int nch, int use, int radius, bool wrap, int passes = 3)
{
    if (radius < 1) return;
    const size_t n = (size_t)w * h;
    std::vector<float> plane(n);
    for (int c = 0; c < use; c++) {
        for (size_t i = 0; i < n; i++) plane[i] = data[i * nch + c];
        blur_plane(plane.data(), w, h, radius, wrap, passes);
        for (size_t i = 0; i < n; i++) data[i * nch + c] = plane[i];
    }
}

// Standard normal CDF and its inverse (Acklam's rational approximation, |error| < 1.2e-9 after refinement).
static inline float phi(float x) { return 0.5f * std::erfc(-x * 0.70710678f); }
static double inv_phi(double p)
{
    static const double a[] = {-3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02, 1.383577518672690e+02, -3.066479806614716e+01, 2.506628277459239e+00};
    static const double b[] = {-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02, 6.680131188771972e+01, -1.328068155288572e+01};
    static const double c[] = {-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00, -2.549732539343734e+00, 4.374664141464968e+00, 2.938163982698783e+00};
    static const double d[] = {7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00, 3.754408661907416e+00};
    p = std::min(1.0 - 1e-12, std::max(1e-12, p));
    double q, r, x;
    if (p < 0.02425) {
        q = std::sqrt(-2 * std::log(p));
        x = (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1);
    } else if (p > 1 - 0.02425) {
        q = std::sqrt(-2 * std::log(1 - p));
        x = -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1);
    } else {
        q = p - 0.5;
        r = q * q;
        x = (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q / (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1);
    }
    double e = 0.5 * std::erfc(-x / std::sqrt(2.0)) - p;   // one Halley step
    double u = e * std::sqrt(2 * 3.14159265358979) * std::exp(x * x / 2);
    return x - u / (1 + x * u / 2);
}

// Symmetric 3x3 eigen decomposition (Jacobi). Columns of v are the eigenvectors.
static void eigen3(double a[3][3], double v[3][3])
{
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) v[i][j] = (i == j);
    for (int sweep = 0; sweep < 50; sweep++) {
        double off = a[0][1] * a[0][1] + a[0][2] * a[0][2] + a[1][2] * a[1][2];
        if (off < 1e-30) break;
        for (int p = 0; p < 2; p++)
            for (int q = p + 1; q < 3; q++) {
                if (std::fabs(a[p][q]) < 1e-30) continue;
                double theta = (a[q][q] - a[p][p]) / (2 * a[p][q]);
                double t = (theta >= 0 ? 1.0 : -1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1));
                double c = 1 / std::sqrt(t * t + 1), s = t * c;
                for (int k = 0; k < 3; k++) {
                    double akp = a[k][p], akq = a[k][q];
                    a[k][p] = c * akp - s * akq;
                    a[k][q] = s * akp + c * akq;
                }
                for (int k = 0; k < 3; k++) {
                    double apk = a[p][k], aqk = a[q][k];
                    a[p][k] = c * apk - s * aqk;
                    a[q][k] = s * apk + c * aqk;
                }
                for (int k = 0; k < 3; k++) {
                    double vkp = v[k][p], vkq = v[k][q];
                    v[k][p] = c * vkp - s * vkq;
                    v[k][q] = s * vkp + c * vkq;
                }
            }
    }
}

// ------------------------------------------------------------------ Gaussianised source

// The source in a space where every channel is a standard normal variable: colours are
// decorrelated with PCA, then each channel's histogram is mapped to N(0,1) by rank.
// decode() maps back through per-channel inverse look-up tables.
struct Gaussian {
    int w = 0, h = 0;
    std::vector<float> g;             // 4 per pixel
    float mean[3] = {0, 0, 0};
    float basis[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};   // d_i = sum_j basis[i][j] * (c_j - mean_j)
    std::vector<float> lut[4];

    bool build(const Image &src, Progress *prog)
    {
        w = src.w; h = src.h;
        const size_t n = src.count();
        double m[3] = {0, 0, 0};
        for (size_t i = 0; i < n; i++) for (int c = 0; c < 3; c++) m[c] += src.px[i * 4 + c];
        for (int c = 0; c < 3; c++) m[c] /= (double)n;
        double cov[3][3] = {{0}};
        for (size_t i = 0; i < n; i++) {
            double d0 = src.px[i * 4] - m[0], d1 = src.px[i * 4 + 1] - m[1], d2 = src.px[i * 4 + 2] - m[2];
            cov[0][0] += d0 * d0; cov[0][1] += d0 * d1; cov[0][2] += d0 * d2;
            cov[1][1] += d1 * d1; cov[1][2] += d1 * d2; cov[2][2] += d2 * d2;
        }
        cov[1][0] = cov[0][1]; cov[2][0] = cov[0][2]; cov[2][1] = cov[1][2];
        double v[3][3];
        eigen3(cov, v);
        for (int i = 0; i < 3; i++) {
            mean[i] = (float)m[i];
            for (int j = 0; j < 3; j++) basis[i][j] = (float)v[j][i];
        }
        if (cancelled(prog)) return false;

        // decorrelated channels
        std::vector<float> chan[4];
        for (int k = 0; k < 4; k++) chan[k].resize(n);
        for (size_t i = 0; i < n; i++) {
            const float *p = &src.px[i * 4];
            float d[3] = {p[0] - mean[0], p[1] - mean[1], p[2] - mean[2]};
            for (int k = 0; k < 3; k++) chan[k][i] = basis[k][0] * d[0] + basis[k][1] * d[1] + basis[k][2] * d[2];
            chan[3][i] = p[3];
        }
        g.assign(n * 4, 0.0f);
        const size_t L = std::max<size_t>(256, std::min<size_t>(n, 16384));
        // rank -> Gaussian value; ranks of equal values are spread evenly (sorted by position)
        std::vector<float> gauss_of_rank(n);
        for (size_t r = 0; r < n; r++) gauss_of_rank[r] = (float)inv_phi((r + 0.5) / (double)n);

        std::atomic<bool> ok{true};
        auto do_channel = [&](int k) {
            std::vector<uint64_t> keys(n);
            for (size_t i = 0; i < n; i++) {
                uint32_t b;
                memcpy(&b, &chan[k][i], 4);
                b = (b & 0x80000000u) ? ~b : (b | 0x80000000u);   // float bits -> sortable unsigned
                keys[i] = ((uint64_t)b << 32) | (uint64_t)i;
            }
            if (cancelled(prog)) { ok = false; return; }
            std::sort(keys.begin(), keys.end());
            for (size_t r = 0; r < n; r++) g[(size_t)(keys[r] & 0xffffffffu) * 4 + k] = gauss_of_rank[r];
            lut[k].resize(L);
            for (size_t i = 0; i < L; i++) {
                size_t r = std::min(n - 1, (size_t)(((double)i + 0.5) / (double)L * (double)n));
                lut[k][i] = chan[k][(size_t)(keys[r] & 0xffffffffu)];
            }
        };
        std::thread t1(do_channel, 1), t2(do_channel, 2), t3(do_channel, 3);
        do_channel(0);
        t1.join(); t2.join(); t3.join();
        if (prog) prog->value.store(0.3f);
        return ok && !cancelled(prog);
    }

    inline void decode(const float G[4], float out[4]) const
    {
        float d[4];
        for (int k = 0; k < 4; k++) {
            const std::vector<float> &t = lut[k];
            float pos = phi(G[k]) * (float)t.size() - 0.5f;
            pos = clampf(pos, 0.0f, (float)(t.size() - 1));
            int i0 = (int)pos;
            int i1 = std::min((int)t.size() - 1, i0 + 1);
            float f = pos - (float)i0;
            d[k] = t[i0] + (t[i1] - t[i0]) * f;
        }
        for (int c = 0; c < 3; c++) out[c] = mean[c] + basis[0][c] * d[0] + basis[1][c] * d[1] + basis[2][c] * d[2];
        out[3] = d[3];
    }
};

// ------------------------------------------------------------------ noise map

// Periodic 2-D gradient noise: lattice period px x py, so it tiles over [0,px) x [0,py).
struct GradTable {
    float g[256][2];
    GradTable()
    {
        for (int i = 0; i < 256; i++) {
            float a = (i + 0.5f) * (2.0f * PI / 256.0f);
            g[i][0] = std::cos(a);
            g[i][1] = std::sin(a);
        }
    }
};
static const GradTable grad_table;

static inline float grad_noise(float x, float y, int px, int py, const unsigned char *lattice)
{
    int ix = (int)std::floor(x), iy = (int)std::floor(y);
    float fx = x - ix, fy = y - iy;
    int x0 = wrapi(ix, px), x1 = wrapi(ix + 1, px), y0 = wrapi(iy, py), y1 = wrapi(iy + 1, py);
    auto g = [&](int cx, int cy, float dx, float dy) {
        const float *v = grad_table.g[lattice[(size_t)cy * px + cx]];
        return v[0] * dx + v[1] * dy;
    };
    float u = fx * fx * fx * (fx * (fx * 6 - 15) + 10), v = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
    float n00 = g(x0, y0, fx, fy), n10 = g(x1, y0, fx - 1, fy);
    float n01 = g(x0, y1, fx, fy - 1), n11 = g(x1, y1, fx - 1, fy - 1);
    float a = n00 + (n10 - n00) * u, b = n01 + (n11 - n01) * u;
    return a + (b - a) * v;
}

// Maps values to [0,1] using the 1st and 99th percentiles.
static void normalize01(std::vector<float> &v)
{
    if (v.empty()) return;
    std::vector<float> s(v);
    size_t lo = s.size() / 100, hi = s.size() - 1 - s.size() / 100;
    std::nth_element(s.begin(), s.begin() + lo, s.end());
    float a = s[lo];
    std::nth_element(s.begin(), s.begin() + hi, s.end());
    float b = s[hi];
    float inv = (b - a) > 1e-12f ? 1.0f / (b - a) : 0.0f;
    for (auto &x : v) x = clampf((x - a) * inv, 0.0f, 1.0f);
}

// ------------------------------------------------------------------ the engine

struct FixEngine::Impl {
    Image src;
    uint64_t src_version = 0;

    bool have_pre = false;
    float pre_flatten = -1, pre_radius = -1;
    Image pre_img;                     // flattened source (only when flatten > 0)
    const Image *pre_ptr = nullptr;    // &src or &pre_img
    const Image &pre() const { return *pre_ptr; }

    bool have_gauss = false;          // Gaussian of `pre`
    Gaussian gauss;

    bool have_noise = false;
    float n_scale = -1, n_structure = -1;
    uint32_t n_seed = 0;
    std::vector<float> noise;          // w*h in [0,1], tileable

    // ---------------------------------------------------------- pre-pass
    bool prepare(const FixParams &p, Progress *prog)
    {
        float fl = clampf(p.flatten, 0.0f, 1.0f), fr = clampf(p.flatten_radius, 0.01f, 1.0f);
        if (fl <= 0.0f) fr = 0;
        if (have_pre && fl == pre_flatten && fr == pre_radius) return true;
        have_gauss = false;
        have_noise = false;
        pre_img = Image();
        pre_ptr = &src;
        if (fl > 0.0f) {
            pre_img = src;
            pre_ptr = &pre_img;
            Image &pre = pre_img;
            const int w = src.w, h = src.h;
            std::vector<float> low(src.px);
            int r = std::max(1, (int)std::lround(fr * std::min(w, h) / 2.0f));
            box_blur(low, w, h, 4, 3, r, false);
            if (cancelled(prog)) return false;
            double mean[3] = {0, 0, 0};
            for (size_t i = 0; i < src.count(); i++) for (int c = 0; c < 3; c++) mean[c] += src.px[i * 4 + c];
            for (int c = 0; c < 3; c++) mean[c] /= (double)src.count();
            const bool hdr = src.is_hdr();
            for (size_t i = 0; i < src.count(); i++)
                for (int c = 0; c < 3; c++) {
                    float v = src.px[i * 4 + c];
                    if (hdr) {   // multiplicative for radiance
                        float l = std::max(1e-6f, low[i * 4 + c]);
                        v *= std::pow((float)mean[c] / l, fl);
                    } else {
                        v += fl * ((float)mean[c] - low[i * 4 + c]);
                        v = clampf(v, 0.0f, 1.0f);
                    }
                    pre.px[i * 4 + c] = v;
                }
        }
        pre_flatten = fl; pre_radius = fr; have_pre = true;
        return true;
    }

    bool ensure_gauss(Progress *prog)
    {
        if (have_gauss) return true;
        if (!gauss.build(pre(), prog)) return false;
        have_gauss = true;
        return true;
    }

    // ---------------------------------------------------------- offset + blend
    // Edge-blend mask for one axis: 0 at the edges, 1 in the middle, perturbed by the noise.
    static inline float axis_mask(int i, int n, float width, float irr, float noise)
    {
        float d = std::min(i + 0.5f, n - i - 0.5f) / (n * 0.5f);           // 0 at edge .. 1 at centre
        d += irr * (noise - 0.5f) * 1.5f * width * std::sin(PI * clampf(d, 0.0f, 1.0f));
        return smoothstep(0.0f, width, d);
    }

    // Two-pass offset blend of a 4-channel buffer. If hp, buf holds Gaussian values and the
    // variance-preserving operator is used. origin receives, per pixel, the source pixel index the
    // value comes from unchanged, or -1 if it was blended.
    // Cheapest path through a band: one position in [lo, hi] for each step t (moving at most one
    // position per step), minimising the summed cost. cyclic: the last position meets the first.
    template <class Cost>
    static std::vector<int> min_path(int len, int lo, int hi, Cost cost, bool cyclic)
    {
        const int n = hi - lo + 1;
        std::vector<float> E((size_t)n), En((size_t)n);
        std::vector<signed char> back((size_t)len * n, 0);
        for (int i = 0; i < n; i++) E[i] = cost(0, lo + i);
        for (int t = 1; t < len; t++) {
            for (int i = 0; i < n; i++) {
                int bi = 0;
                float be = E[i];
                if (i > 0 && E[i - 1] < be) { be = E[i - 1]; bi = -1; }
                if (i + 1 < n && E[i + 1] < be) { be = E[i + 1]; bi = 1; }
                En[i] = be + cost(t, lo + i);
                back[(size_t)t * n + i] = (signed char)bi;
            }
            std::swap(E, En);
        }
        int bi = (int)(std::min_element(E.begin(), E.end()) - E.begin());
        std::vector<int> path((size_t)len);
        for (int t = len - 1; t >= 0; t--) {
            path[t] = lo + bi;
            bi += back[(size_t)t * n + bi];
        }
        if (cyclic && len > 8) {   // bend the tail so that the path closes on itself
            int delta = path[0] - path[len - 1];
            int k = std::min(len / 3, 4 * std::abs(delta) + 16);
            for (int t = len - k; t < len; t++)
                path[t] += (int)std::lround(delta * smoothstep((float)(len - k), (float)(len - 1), (float)t));
        }
        return path;
    }

    // Masks along the best-matching cuts between a and b (both w*h*4). horizontal = false: two
    // vertical cuts, near the left and right edges; true: two horizontal cuts near top and bottom
    // (cyclic in x). The mask is 1 between the cuts and 0 outside, feathered over +-f pixels.
    static void cut_mask(const std::vector<float> &a, const std::vector<float> &b, int w, int h, float width,
                         int f, bool horizontal, std::vector<float> &mask)
    {
        const int len = horizontal ? w : h, span = horizontal ? h : w;
        int lo = f + 2, hi = std::max(lo, (int)(width * span * 0.5f));
        hi = std::min(hi, span / 2 - f - 2);
        if (hi < lo) hi = lo;
        auto diff = [&](int x, int y) {
            const float *p = &a[((size_t)y * w + x) * 4], *q = &b[((size_t)y * w + x) * 4];
            float s = 0;
            for (int c = 0; c < 4; c++) s += (p[c] - q[c]) * (p[c] - q[c]);
            return s + 1e-6f;
        };
        std::vector<int> c1, c2;
        if (!horizontal) {
            c1 = min_path(len, lo, hi, [&](int t, int pos) { return diff(pos, t); }, false);
            c2 = min_path(len, span - 1 - hi, span - 1 - lo, [&](int t, int pos) { return diff(pos, t); }, false);
        } else {
            c1 = min_path(len, lo, hi, [&](int t, int pos) { return diff(t, pos); }, true);
            c2 = min_path(len, span - 1 - hi, span - 1 - lo, [&](int t, int pos) { return diff(t, pos); }, true);
        }
        mask.resize((size_t)w * h);
        const float ff = (float)std::max(1, f);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int t = horizontal ? x : y, pos = horizontal ? y : x;
                float m = smoothstep(-ff, ff, (float)(pos - c1[t])) * (1.0f - smoothstep(-ff, ff, (float)(pos - c2[t])));
                mask[(size_t)y * w + x] = m;
            }
    }

    bool offset_blend(const std::vector<float> &buf, int w, int h, const FixParams &p, bool hp,
                      const std::vector<float> *noise, std::vector<float> &out, std::vector<int> &origin, Progress *prog)
    {
        const float width = clampf(p.blend_width, 0.02f, 1.0f);
        const float irr = noise ? clampf(p.irregularity, 0.0f, 1.0f) : 0.0f;
        const int hw = w / 2, hh = h / 2;
        const bool cut = p.best_cut && !hp && w >= 16 && h >= 16;
        const int feather = std::max(1, (int)std::lround(clampf(p.feather, 0.0f, 0.2f) * std::min(w, h)));
        std::vector<float> pass1(buf.size());
        std::vector<int> org1((size_t)w * h);
        std::vector<float> cmask;
        if (cut) {
            std::vector<float> shifted(buf.size());
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                    memcpy(&shifted[((size_t)y * w + x) * 4], &buf[((size_t)y * w + (x + hw) % w) * 4], 16);
            cut_mask(buf, shifted, w, h, width, feather, false, cmask);
        }
        auto blend = [hp](const float *a, const float *b, float m, float *o) {
            if (hp) {
                float wa = m, wb = 1 - m, inv = 1.0f / std::sqrt(wa * wa + wb * wb);
                for (int c = 0; c < 4; c++) o[c] = (wa * a[c] + wb * b[c]) * inv;
            } else {
                for (int c = 0; c < 4; c++) o[c] = b[c] + (a[c] - b[c]) * m;
            }
        };
        // pass 1: X
        if (!parallel_rows(h, [&](int y) {
            for (int x = 0; x < w; x++) {
                float nz = noise ? (*noise)[(size_t)y * w + x] : 0.5f;
                float m = cut ? cmask[(size_t)y * w + x] : axis_mask(x, w, width, irr, nz);
                size_t ia = (size_t)y * w + x, ib = (size_t)y * w + (x + hw) % w;
                blend(&buf[ia * 4], &buf[ib * 4], m, &pass1[ia * 4]);
                org1[ia] = m >= 1.0f ? (int)ia : (m <= 0.0f ? (int)ib : -1);
            }
        }, prog, 0.35f, 0.6f)) return false;
        // pass 2: Y
        out.resize(buf.size());
        origin.resize((size_t)w * h);
        if (cut) {
            std::vector<float> shifted(buf.size());
            for (int y = 0; y < h; y++)
                memcpy(&shifted[(size_t)y * w * 4], &pass1[(size_t)((y + hh) % h) * w * 4], (size_t)w * 16);
            cut_mask(pass1, shifted, w, h, width, feather, true, cmask);
        }
        return parallel_rows(h, [&](int y) {
            for (int x = 0; x < w; x++) {
                float nz = noise ? (*noise)[(size_t)((y + h / 3) % h) * w + (x + w / 3) % w] : 0.5f;
                float m = cut ? cmask[(size_t)y * w + x] : axis_mask(y, h, width, irr, nz);
                size_t ia = (size_t)y * w + x, ib = (size_t)((y + hh) % h) * w + x;
                blend(&pass1[ia * 4], &pass1[ib * 4], m, &out[ia * 4]);
                origin[ia] = m >= 1.0f ? org1[ia] : (m <= 0.0f ? org1[ib] : -1);
            }
        }, prog, 0.6f, 0.95f);
    }

    // ---------------------------------------------------------- noise map
    bool ensure_noise(const FixParams &p, Progress *prog)
    {
        float sc = clampf(p.noise_scale, 1.0f, 64.0f), st = clampf(p.structure, 0.0f, 1.0f);
        if (have_noise && sc == n_scale && st == n_structure && p.seed == n_seed) return true;
        const int w = src.w, h = src.h;
        const size_t n = src.count();
        // fBm of periodic gradient noise, seeded by the user seed and the image content
        uint32_t img_hash = 2166136261u;
        for (size_t i = 0; i < n; i += std::max<size_t>(1, n / 4096)) {
            uint32_t b;
            memcpy(&b, &src.px[i * 4], 4);
            img_hash = (img_hash ^ b) * 16777619u;
        }
        const uint32_t seed = hash32(p.seed * 7919u + img_hash);
        int px0 = std::max(1, (int)std::lround(sc));
        int py0 = std::max(1, (int)std::lround(sc * (float)h / (float)w));
        const int octaves = 5;
        std::vector<std::vector<unsigned char>> lattice(octaves);   // gradient index per lattice point
        for (int o = 0; o < octaves; o++) {
            int px = px0 << o, py = py0 << o;
            lattice[o].resize((size_t)px * py);
            for (int j = 0; j < py; j++)
                for (int i = 0; i < px; i++)
                    lattice[o][(size_t)j * px + i] = (unsigned char)(hash4((uint32_t)i, (uint32_t)j, seed + (uint32_t)o * 101u, 0x51ED27u) & 255u);
        }
        std::vector<float> fbm(n);
        if (!parallel_rows(h, [&](int y) {
            for (int x = 0; x < w; x++) {
                float sum = 0, amp = 1;
                for (int o = 0; o < octaves; o++) {
                    int px = px0 << o, py = py0 << o;
                    float u = (x + 0.5f) / w * px, v = (y + 0.5f) / h * py;
                    sum += amp * grad_noise(u, v, px, py, lattice[o].data());
                    amp *= 0.5f;
                }
                fbm[(size_t)y * w + x] = sum;
            }
        }, prog, 0.0f, 0.15f)) return false;
        normalize01(fbm);

        noise.assign(n, 0.0f);
        if (st > 0.0f) {
            // the input's own luminance structure, made tileable and high-passed
            std::vector<float> lum(n * 4);
            for (size_t i = 0; i < n; i++) {
                float l = luma(&pre().px[i * 4]);
                if (pre().is_hdr()) l = l / (1.0f + l);
                lum[i * 4] = lum[i * 4 + 1] = lum[i * 4 + 2] = l;
                lum[i * 4 + 3] = 1;
            }
            FixParams lp;
            lp.blend_width = 0.6f;
            std::vector<float> tl;
            std::vector<int> org;
            if (!offset_blend(lum, w, h, lp, false, nullptr, tl, org, nullptr)) return false;
            std::vector<float> low(tl);
            int r = std::max(1, (int)std::lround((float)w / sc * 0.5f));
            box_blur(low, w, h, 4, 1, r, true);
            std::vector<float> hp(n);
            for (size_t i = 0; i < n; i++) hp[i] = tl[i * 4] - low[i * 4];
            normalize01(hp);
            for (size_t i = 0; i < n; i++) noise[i] = (1 - st) * fbm[i] + st * hp[i];
            normalize01(noise);
        } else {
            noise = fbm;
        }
        n_scale = sc; n_structure = st; n_seed = p.seed; have_noise = true;
        return !cancelled(prog);
    }

    // ---------------------------------------------------------- cell bombing
    struct Cell {
        float cx, cy;       // centre (pixels)
        float sx, sy;       // where its patch is taken from in the source (pixels)
        float cs, sn;       // rotation
        bool flip;
        int nx, ny;         // noise lookup offset
    };

    static inline void sample_bilinear(const float *data, int w, int h, float x, float y, float *o)
    {
        x -= 0.5f; y -= 0.5f;
        int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
        float fx = x - x0, fy = y - y0;
        int xa = mirrori(x0, w), xb = mirrori(x0 + 1, w), ya = mirrori(y0, h), yb = mirrori(y0 + 1, h);
        const float *p00 = &data[((size_t)ya * w + xa) * 4], *p10 = &data[((size_t)ya * w + xb) * 4];
        const float *p01 = &data[((size_t)yb * w + xa) * 4], *p11 = &data[((size_t)yb * w + xb) * 4];
        for (int c = 0; c < 4; c++) {
            float a = p00[c] + (p10[c] - p00[c]) * fx, b = p01[c] + (p11[c] - p01[c]) * fx;
            o[c] = a + (b - a) * fy;
        }
    }

    bool cell_bomb(const FixParams &p, Image &out, Progress *prog)
    {
        const int w = src.w, h = src.h;
        const int ncx = std::max(2, std::min(32, p.cells));
        const float cw = (float)w / ncx;
        const int ncy = std::max(2, std::min(64, (int)std::lround(h / cw)));
        const float chh = (float)h / ncy;
        const float jitter = clampf(p.jitter, 0.0f, 1.0f);
        const float rnd = clampf(p.randomize, 0.0f, 1.0f);
        const float soft = clampf(p.softness, 0.01f, 0.5f);
        const float namt = clampf(p.noise_amount, 0.0f, 1.0f);
        const float hb = clampf(p.height_blend, 0.0f, 1.0f) * 8.0f;
        const bool hp = p.hp_cells;
        const uint32_t seed = p.seed;

        std::vector<Cell> cells((size_t)ncx * ncy);
        const float mx = std::min(cw, w * 0.5f - 1.0f), my = std::min(chh, h * 0.5f - 1.0f);
        for (int j = 0; j < ncy; j++)
            for (int i = 0; i < ncx; i++) {
                Cell &c = cells[(size_t)j * ncx + i];
                float r[8];
                for (int k = 0; k < 8; k++) r[k] = hash01(seed, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                c.cx = (i + 0.5f + jitter * (r[0] - 0.5f)) * cw;
                c.cy = (j + 0.5f + jitter * (r[1] - 0.5f)) * chh;
                float idx = clampf(c.cx, mx, w - 1 - mx), idy = clampf(c.cy, my, h - 1 - my);
                float rx = mx + r[2] * std::max(0.0f, w - 1 - 2 * mx), ry = my + r[3] * std::max(0.0f, h - 1 - 2 * my);
                float sx = idx + (rx - idx) * rnd, sy = idy + (ry - idy) * rnd;
                // keep source - centre an integer so unrotated cells copy pixels exactly
                c.sx = c.cx + std::round(sx - c.cx);
                c.sy = c.cy + std::round(sy - c.cy);
                float ang = p.rotate ? r[4] * 2 * PI : 0.0f;
                if (p.rotate && rnd < 1.0f) ang *= rnd;
                c.cs = std::cos(ang); c.sn = std::sin(ang);
                c.flip = p.flip && r[5] < 0.5f * rnd;
                c.nx = (int)(r[6] * w); c.ny = (int)(r[7] * h);
            }

        const float *col = pre().px.data();
        const float *gs = hp ? gauss.g.data() : nullptr;
        const bool hdr = pre().is_hdr();
        out = src.like();
        return parallel_rows(h, [&](int y) {
            struct Cand { int cell; float dx, dy, dn, cut; };
            Cand cand[25];
            for (int x = 0; x < w; x++) {
                const float pxf = x + 0.5f, pyf = y + 0.5f;
                const int ci = (int)(pxf / cw), cj = (int)(pyf / chh);
                int nc = 0;
                float dmin = 1e9f;
                for (int dj = -2; dj <= 2; dj++)
                    for (int di = -2; di <= 2; di++) {
                        int k = wrapi(cj + dj, ncy) * ncx + wrapi(ci + di, ncx);
                        const Cell &c = cells[k];
                        float dx = pxf - c.cx, dy = pyf - c.cy;
                        dx -= w * std::round(dx / w);
                        dy -= h * std::round(dy / h);
                        float u = dx / cw, v = dy / chh;
                        float d = std::sqrt(u * u + v * v);
                        if (d >= 2.0f) continue;
                        float nz = noise[(size_t)wrapi(y + c.ny, h) * w + wrapi(x + c.nx, w)];
                        float dn = d + namt * (nz - 0.5f);
                        cand[nc++] = {k, dx, dy, dn, smoothstep(2.0f, 1.6f, d)};
                        dmin = std::min(dmin, dn);
                    }
                float wsum = 0, w2sum = 0, wmax = 0;
                float accC[4] = {0, 0, 0, 0}, accG[4] = {0, 0, 0, 0}, best[4] = {0, 0, 0, 0};
                float wts[25], colr[25][4], gss[25][4], hmax = -1e9f;
                int nu = 0;
                for (int q = 0; q < nc; q++) {
                    float wt = cand[q].cut * std::exp(-(cand[q].dn - dmin) / soft);
                    if (wt < 1e-4f) continue;
                    const Cell &c = cells[cand[q].cell];
                    float dx = cand[q].dx, dy = cand[q].dy;
                    if (c.flip) dx = -dx;
                    float rx = c.cs * dx - c.sn * dy, ry = c.sn * dx + c.cs * dy;
                    float sxp = c.sx + rx, syp = c.sy + ry;
                    if (c.cs == 1.0f && c.sn == 0.0f) {   // exact pixel copy
                        int ix = mirrori((int)std::floor(sxp), w), iy = mirrori((int)std::floor(syp), h);
                        memcpy(colr[nu], &col[((size_t)iy * w + ix) * 4], 16);
                        if (hp) memcpy(gss[nu], &gs[((size_t)iy * w + ix) * 4], 16);
                    } else {
                        sample_bilinear(col, w, h, sxp, syp, colr[nu]);
                        if (hp) sample_bilinear(gs, w, h, sxp, syp, gss[nu]);
                    }
                    float l = luma(colr[nu]);
                    if (hdr) l = l / (1.0f + l);
                    hmax = std::max(hmax, l);
                    wts[nu] = wt;
                    nu++;
                }
                for (int q = 0; q < nu; q++) {
                    float l = luma(colr[q]);
                    if (hdr) l = l / (1.0f + l);
                    float wt = wts[q] * std::exp(hb * (l - hmax));
                    wts[q] = wt;
                    wsum += wt;
                    w2sum += wt * wt;
                    if (wt > wmax) { wmax = wt; memcpy(best, colr[q], 16); }
                }
                float *o = out.at(x, y);
                if (nu == 0 || wsum <= 0) { memcpy(o, src.at(x, y), 16); continue; }
                if (wmax / wsum > 0.999f) { memcpy(o, best, 16); continue; }
                if (hp) {
                    float inv = 1.0f / std::sqrt(w2sum);
                    for (int q = 0; q < nu; q++) for (int c = 0; c < 4; c++) accG[c] += wts[q] * gss[q][c];
                    for (int c = 0; c < 4; c++) accG[c] *= inv;
                    gauss.decode(accG, o);
                } else {
                    float inv = 1.0f / wsum;
                    for (int q = 0; q < nu; q++) for (int c = 0; c < 4; c++) accC[c] += wts[q] * colr[q][c];
                    for (int c = 0; c < 4; c++) o[c] = accC[c] * inv;
                }
                if (!hdr) for (int c = 0; c < 4; c++) o[c] = clampf(o[c], 0.0f, 1.0f);
                else for (int c = 0; c < 4; c++) o[c] = std::max(0.0f, o[c]);
            }
        }, prog, 0.4f, 1.0f);
    }

    // ---------------------------------------------------------- run
    bool run(const FixParams &p, Image &out, Image *noise_out, Progress *prog)
    {
        if (src.empty()) return false;
        if (prog) prog->value.store(0.0f);
        if (src.w < 4 || src.h < 4) { out = src; return true; }
        if (!prepare(p, prog)) return false;
        const int w = src.w, h = src.h;
        const bool uses_noise = p.method == FixMethod::CellBomb || (p.irregularity > 0.0f && !(p.best_cut && p.method == FixMethod::OffsetBlend));
        if (uses_noise && !ensure_noise(p, prog)) return false;

        if (p.method == FixMethod::OffsetBlend || p.method == FixMethod::HistogramBlend) {
            const bool hp = p.method == FixMethod::HistogramBlend;
            if (hp && !ensure_gauss(prog)) return false;
            std::vector<float> res;
            std::vector<int> origin;
            if (!offset_blend(hp ? gauss.g : pre().px, w, h, p, hp, uses_noise ? &noise : nullptr, res, origin, prog))
                return false;
            out = src.like();
            const bool hdr = src.is_hdr();
            for (size_t i = 0; i < src.count(); i++) {
                float *o = &out.px[i * 4];
                if (origin[i] >= 0) memcpy(o, &pre().px[(size_t)origin[i] * 4], 16);
                else if (hp) {
                    gauss.decode(&res[i * 4], o);
                    for (int c = 0; c < 4; c++) o[c] = hdr ? std::max(0.0f, o[c]) : clampf(o[c], 0.0f, 1.0f);
                } else memcpy(o, &res[i * 4], 16);
            }
        } else {
            if (p.hp_cells && !ensure_gauss(prog)) return false;
            if (!cell_bomb(p, out, prog)) return false;
        }
        if (noise_out && uses_noise) export_noise(*noise_out);
        if (prog) prog->value.store(1.0f);
        return true;
    }

    void export_noise(Image &o) const
    {
        o = Image();
        o.alloc(src.w, src.h);
        o.channels = 1;
        o.kind = PixelKind::U16;
        for (size_t i = 0; i < src.count(); i++) {
            float v = noise[i];
            o.px[i * 4] = o.px[i * 4 + 1] = o.px[i * 4 + 2] = v;
            o.px[i * 4 + 3] = 1.0f;
        }
    }
};

FixEngine::FixEngine() : d(new Impl) {}
FixEngine::~FixEngine() { delete d; }

void FixEngine::set_source(const Image &src)
{
    d->src = src;
    d->pre_img = Image();
    d->pre_ptr = &d->src;
    d->have_pre = d->have_gauss = d->have_noise = false;
}

void FixEngine::set_source(Image &&src)
{
    d->src = std::move(src);
    d->pre_img = Image();
    d->pre_ptr = &d->src;
    d->have_pre = d->have_gauss = d->have_noise = false;
}

void FixEngine::release_cache()
{
    d->pre_img = Image();
    d->pre_ptr = &d->src;
    d->gauss = Gaussian();
    d->noise.clear();
    d->noise.shrink_to_fit();
    d->have_pre = d->have_gauss = d->have_noise = false;
}

const Image &FixEngine::source() const { return d->src; }

bool FixEngine::run(const FixParams &p, Image &out, Image *noise, Progress *progress)
{
    return d->run(p, out, noise, progress);
}

bool FixEngine::noise_map(const FixParams &p, Image &out, Progress *progress)
{
    if (d->src.empty() || !d->prepare(p, progress) || !d->ensure_noise(p, progress)) return false;
    d->export_noise(out);
    return true;
}

bool fix_image(const Image &src, const FixParams &p, Image &out, Image *noise, Progress *progress)
{
    FixEngine e;
    e.set_source(src);
    return e.run(p, out, noise, progress);
}

// ------------------------------------------------------------------ analysis

SeamStats analyze(const Image &img)
{
    SeamStats s;
    if (img.w < 4 || img.h < 4) return s;
    const int w = img.w, h = img.h;
    std::vector<float> L(img.count());
    for (size_t i = 0; i < img.count(); i++) {
        float l = luma(&img.px[i * 4]);
        if (img.is_hdr()) l = l / (1.0f + l);
        L[i] = l;
    }
    auto at = [&](int x, int y) { return L[(size_t)y * w + x]; };
    // Typical neighbour step inside the image, measured right next to each seam (the 8 columns or
    // rows on either side) so that strong gradients elsewhere don't hide a seam.
    double seamx = 0, inx = 0, seamy = 0, iny = 0;
    long nin_x = 0, nin_y = 0;
    for (int y = 0; y < h; y++) {
        seamx += std::fabs(at(w - 1, y) - at(0, y));
        for (int k = 0; k < 8 && k + 1 < w / 2; k++) {
            inx += std::fabs(at(k + 1, y) - at(k, y)) + std::fabs(at(w - 1 - k, y) - at(w - 2 - k, y));
            nin_x += 2;
        }
    }
    for (int x = 0; x < w; x++) {
        seamy += std::fabs(at(x, h - 1) - at(x, 0));
        for (int k = 0; k < 8 && k + 1 < h / 2; k++) {
            iny += std::fabs(at(x, k + 1) - at(x, k)) + std::fabs(at(x, h - 1 - k) - at(x, h - 2 - k));
            nin_y += 2;
        }
    }
    seamx /= h; seamy /= w;
    inx /= std::max(1L, nin_x); iny /= std::max(1L, nin_y);
    s.seam_x = (float)(seamx / std::max(1e-5, inx));
    s.seam_y = (float)(seamy / std::max(1e-5, iny));
    if (seamx < 1e-5) s.seam_x = std::min(s.seam_x, 1.0f);
    if (seamy < 1e-5) s.seam_y = std::min(s.seam_y, 1.0f);

    // large-scale share: std dev of a heavily blurred copy / std dev of the original
    std::vector<float> b((size_t)w * h * 4, 0.0f);
    for (size_t i = 0; i < img.count(); i++) b[i * 4] = L[i];
    double mean = 0;
    for (float v : L) mean += v;
    mean /= (double)L.size();
    double var = 0;
    for (float v : L) var += (v - mean) * (v - mean);
    var /= (double)L.size();
    int r = std::max(1, std::min(w, h) / 16);
    box_blur(b, w, h, 4, 1, r, true);
    double varb = 0;
    for (size_t i = 0; i < img.count(); i++) varb += (b[i * 4] - mean) * (b[i * 4] - mean);
    varb /= (double)img.count();
    s.large_scale = var > 1e-12 ? (float)std::sqrt(varb / var) : 0.0f;
    return s;
}

const char *method_name(FixMethod m)
{
    switch (m) {
    case FixMethod::OffsetBlend: return "Offset + Edge Blend";
    case FixMethod::HistogramBlend: return "Histogram-Preserving Blend";
    case FixMethod::CellBomb: return "Cell Bombing";
    }
    return "?";
}

bool parse_method(const char *s, FixMethod &m)
{
    std::string v(s ? s : "");
    for (auto &c : v) c = (char)tolower((unsigned char)c);
    if (v == "offset" || v == "edge" || v == "offsetblend") { m = FixMethod::OffsetBlend; return true; }
    if (v == "histogram" || v == "hp" || v == "histogramblend") { m = FixMethod::HistogramBlend; return true; }
    if (v == "cellbomb" || v == "cells" || v == "bomb" || v == "cellbombing") { m = FixMethod::CellBomb; return true; }
    return false;
}

} // namespace tsi

namespace tsi {

bool set_param(FixParams &p, const std::string &key, const std::string &value)
{
    const char *v = value.c_str();
    float f = (float)atof(v);
    bool b = value == "1" || value == "true" || value == "on" || value == "yes";
    if (key == "method") return parse_method(v, p.method);
    if (key == "flatten") p.flatten = f;
    else if (key == "flatten_radius") p.flatten_radius = f;
    else if (key == "blend_width") p.blend_width = f;
    else if (key == "irregularity") p.irregularity = f;
    else if (key == "best_cut") p.best_cut = b;
    else if (key == "feather") p.feather = f;
    else if (key == "cells") p.cells = atoi(v);
    else if (key == "jitter") p.jitter = f;
    else if (key == "randomize") p.randomize = f;
    else if (key == "softness") p.softness = f;
    else if (key == "noise_amount") p.noise_amount = f;
    else if (key == "noise_scale") p.noise_scale = f;
    else if (key == "structure") p.structure = f;
    else if (key == "height_blend") p.height_blend = f;
    else if (key == "rotate") p.rotate = b;
    else if (key == "flip") p.flip = b;
    else if (key == "hp_cells") p.hp_cells = b;
    else if (key == "seed") p.seed = (uint32_t)strtoul(v, nullptr, 10);
    else return false;
    return true;
}

std::string params_to_string(const FixParams &p)
{
    static const char *const m[] = {"offset", "histogram", "cellbomb"};
    char buf[1024];
    snprintf(buf, sizeof buf,
             "method=%s;flatten=%g;flatten_radius=%g;blend_width=%g;irregularity=%g;best_cut=%d;feather=%g;cells=%d;jitter=%g;randomize=%g;"
             "softness=%g;noise_amount=%g;noise_scale=%g;structure=%g;height_blend=%g;rotate=%d;flip=%d;hp_cells=%d;seed=%u",
             m[(int)p.method], p.flatten, p.flatten_radius, p.blend_width, p.irregularity, (int)p.best_cut, p.feather, p.cells, p.jitter, p.randomize,
             p.softness, p.noise_amount, p.noise_scale, p.structure, p.height_blend, (int)p.rotate, (int)p.flip,
             (int)p.hp_cells, p.seed);
    return buf;
}

void params_from_string(FixParams &p, const std::string &s)
{
    size_t i = 0;
    while (i < s.size()) {
        size_t e = s.find(';', i);
        if (e == std::string::npos) e = s.size();
        std::string kv = s.substr(i, e - i);
        size_t eq = kv.find('=');
        if (eq != std::string::npos) set_param(p, kv.substr(0, eq), kv.substr(eq + 1));
        i = e + 1;
    }
}

} // namespace tsi
