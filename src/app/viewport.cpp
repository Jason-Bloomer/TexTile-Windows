// Tiling Seam Inspector - preview renderer. See viewport.h.
#include "viewport.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace tsi {

const char *shape_name(Shape s)
{
    static const char *const n[] = {"Flat 2D", "Cube", "Sphere", "Cylinder", "Torus", "Plane"};
    return (int)s >= 0 && (int)s < (int)Shape::Count ? n[(int)s] : "?";
}

// ------------------------------------------------------------------ shaders

static const char *kCommon = R"(
uniform sampler2D uTexA;      // result (or noise map)
uniform sampler2D uTexB;      // original
uniform int uDecodeA, uDecodeB; // 1: values are sRGB-encoded floats, decode in the shader
uniform int uHdrA, uHdrB;
uniform float uExposure;
uniform vec2 uSizeA, uSizeB;
uniform int uMode;            // 0 result, 1 original, 2 split
uniform float uSplit;         // split position in pixels
uniform float uTiling;
uniform int uGrid;
out vec4 frag;

vec3 srgb_to_lin(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
vec3 lin_to_srgb(vec3 c) { c = clamp(c, 0.0, 1.0); return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }

vec4 fetch(sampler2D t, vec2 uv, vec2 size, int decode, int hdr, bool pixel)
{
    vec4 c = pixel ? texelFetch(t, ivec2(floor(fract(uv) * size)), 0) : texture(t, uv);
    vec3 lin = decode == 1 ? srgb_to_lin(c.rgb) : c.rgb;
    if (hdr == 1) lin *= exp2(uExposure);
    return vec4(lin, c.a);
}

vec4 albedo(vec2 uv, bool pixel)
{
    bool useB = uMode == 1 || (uMode == 2 && gl_FragCoord.x < uSplit);
    return useB ? fetch(uTexB, uv, uSizeB, uDecodeB, uHdrB, pixel) : fetch(uTexA, uv, uSizeA, uDecodeA, uHdrA, pixel);
}

// 0..1 coverage of a ~1.3 px line on every integer of uv
float grid_line(vec2 uv)
{
    vec2 g = abs(uv - floor(uv + 0.5)) / max(fwidth(uv), vec2(1e-6));
    return 1.0 - clamp(min(g.x, g.y) - 0.15, 0.0, 1.0);
}
)";

static const char *kVs2D = R"(#version 330
void main()
{
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

static const char *kFs2DMain = R"(
uniform vec2 uView;     // viewport size in pixels
uniform vec2 uCenter;   // image units at the viewport centre
uniform float uZoom;    // pixels per image width
uniform float uAspect;  // image height / width
uniform int uPixel;

void main()
{
    vec2 f = gl_FragCoord.xy;
    vec2 uv = vec2(uCenter.x + (f.x - uView.x * 0.5) / uZoom, uCenter.y - (f.y - uView.y * 0.5) / (uZoom * uAspect));
    float ck = mod(floor(f.x / 10.0) + floor(f.y / 10.0), 2.0);
    vec3 bg = mix(vec3(0.085), vec3(0.11), ck);
    vec3 col;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > uTiling || uv.y > uTiling) {
        col = bg * 0.7;
    } else {
        bool pixel = uPixel == 1 && uZoom / uSizeA.x > 1.5;
        vec4 a = albedo(uv, pixel);
        vec3 checker = mix(vec3(0.32), vec3(0.42), ck);
        col = mix(srgb_to_lin(checker), a.rgb, clamp(a.a, 0.0, 1.0));
        if (uGrid == 1) col = mix(col, vec3(0.95, 0.55, 0.05), 0.75 * grid_line(uv));
    }
    if (uMode == 2 && abs(f.x - uSplit) < 1.0) col = vec3(1.0);
    frag = vec4(lin_to_srgb(col), 1.0);
}
)";

static const char *kVs3D = R"(#version 330
in vec3 aPos;
in vec3 aNormal;
in vec2 aUV;
uniform mat4 uMVP;
uniform mat4 uModel;
out vec3 vN;
out vec2 vUV;
out vec3 vW;
void main()
{
    vN = mat3(uModel) * aNormal;
    vUV = aUV;
    vW = (uModel * vec4(aPos, 1.0)).xyz;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

static const char *kFs3DMain = R"(
in vec3 vN;
in vec2 vUV;
in vec3 vW;
uniform vec3 uLight;
uniform vec3 uEye;
void main()
{
    vec2 uv = vUV * uTiling;
    vec4 a = albedo(uv, false);
    vec3 n = normalize(vN);
    if (!gl_FrontFacing) n = -n;
    vec3 l = normalize(uLight), v = normalize(uEye - vW), h = normalize(l + v);
    float ndl = max(dot(n, l), 0.0);
    vec3 amb = mix(vec3(0.05, 0.05, 0.06), vec3(0.22, 0.23, 0.26), n.y * 0.5 + 0.5);
    vec3 col = a.rgb * (amb + ndl * vec3(1.0, 0.97, 0.92) * 1.15) + vec3(0.06) * pow(max(dot(n, h), 0.0), 40.0) * ndl;
    float rim = pow(1.0 - max(dot(n, v), 0.0), 3.0);
    col += rim * vec3(0.03, 0.035, 0.04);
    if (uGrid == 1) col = mix(col, vec3(0.95, 0.55, 0.05), 0.7 * grid_line(uv));
    frag = vec4(lin_to_srgb(col), 1.0);
}
)";

// ------------------------------------------------------------------ math

struct M4 { float m[16]; };
static M4 mul(const M4 &a, const M4 &b)
{
    M4 r;
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
            r.m[c * 4 + rr] = s;
        }
    return r;
}
static M4 ident() { M4 r = {}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
static M4 perspective(float fovy, float aspect, float zn, float zf)
{
    float f = 1.0f / std::tan(fovy * 0.5f);
    M4 r = {};
    r.m[0] = f / aspect; r.m[5] = f;
    r.m[10] = (zf + zn) / (zn - zf); r.m[11] = -1;
    r.m[14] = 2 * zf * zn / (zn - zf);
    return r;
}
static M4 look_at(const float e[3], const float c[3])
{
    float f[3] = {c[0] - e[0], c[1] - e[1], c[2] - e[2]};
    float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (float &x : f) x /= fl;
    float up[3] = {0, 1, 0};
    float s[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    float sl = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (float &x : s) x /= sl;
    float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
    M4 r = ident();
    r.m[0] = s[0]; r.m[4] = s[1]; r.m[8] = s[2];
    r.m[1] = u[0]; r.m[5] = u[1]; r.m[9] = u[2];
    r.m[2] = -f[0]; r.m[6] = -f[1]; r.m[10] = -f[2];
    r.m[12] = -(s[0] * e[0] + s[1] * e[1] + s[2] * e[2]);
    r.m[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]);
    r.m[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2];
    return r;
}

// ------------------------------------------------------------------ meshes

struct V { float p[3], n[3], uv[2]; };

static void push_quad_grid(std::vector<V> &v, std::vector<unsigned> &idx, int nu, int nv,
                           void (*fn)(float u, float vv, V &out, const float *arg), const float *arg)
{
    unsigned base = (unsigned)v.size();
    for (int j = 0; j <= nv; j++)
        for (int i = 0; i <= nu; i++) {
            V o;
            fn((float)i / nu, (float)j / nv, o, arg);
            v.push_back(o);
        }
    for (int j = 0; j < nv; j++)
        for (int i = 0; i < nu; i++) {
            unsigned a = base + j * (nu + 1) + i, b = a + 1, c = a + (nu + 1), d = c + 1;
            idx.insert(idx.end(), {a, c, b, b, c, d});
        }
}

static const float PI = 3.14159265358979f;

static void sphere_fn(float u, float v, V &o, const float *)
{
    float th = u * 2 * PI, ph = v * PI;
    float x = std::sin(ph) * std::cos(th), y = std::cos(ph), z = -std::sin(ph) * std::sin(th);
    o = {{x * 0.95f, y * 0.95f, z * 0.95f}, {x, y, z}, {u * 2.0f, v}};
}
static void cyl_side_fn(float u, float v, V &o, const float *)
{
    float th = u * 2 * PI, r = 0.55f, hgt = 1.7f;
    float x = std::cos(th), z = -std::sin(th);
    o = {{x * r, hgt * 0.5f - v * hgt, z * r}, {x, 0, z}, {u * 2.0f, v}};
}
static void torus_fn(float u, float v, V &o, const float *)
{
    float R = 0.72f, r = 0.3f, th = u * 2 * PI, ph = v * 2 * PI;
    float cx = std::cos(th), sz = -std::sin(th);
    float nx = std::cos(ph) * cx, ny = std::sin(ph), nz = std::cos(ph) * sz;
    o = {{(R + r * std::cos(ph)) * cx, r * ny, (R + r * std::cos(ph)) * sz}, {nx, ny, nz}, {u * 2.0f, v}};
}
static void plane_fn(float u, float v, V &o, const float *)
{
    o = {{(u - 0.5f) * 2.4f, 0, (v - 0.5f) * 2.4f}, {0, 1, 0}, {u, v}};
}
// arg: axis frame {origin xyz, U xyz, V xyz, N xyz}
static void face_fn(float u, float v, V &o, const float *a)
{
    o.p[0] = a[0] + a[3] * u + a[6] * v; o.p[1] = a[1] + a[4] * u + a[7] * v; o.p[2] = a[2] + a[5] * u + a[8] * v;
    o.n[0] = a[9]; o.n[1] = a[10]; o.n[2] = a[11];
    o.uv[0] = u; o.uv[1] = v;
}
static void disk(std::vector<V> &v, std::vector<unsigned> &idx, float y, float r, bool top, int seg, float uvscale)
{
    unsigned base = (unsigned)v.size();
    v.push_back({{0, y, 0}, {0, top ? 1.0f : -1.0f, 0}, {0.5f * uvscale, 0.5f * uvscale}});
    for (int i = 0; i <= seg; i++) {
        float th = (float)i / seg * 2 * PI, x = std::cos(th) * r, z = -std::sin(th) * r;
        v.push_back({{x, y, z}, {0, top ? 1.0f : -1.0f, 0}, {(x / (2 * r) + 0.5f) * uvscale, (z / (2 * r) + 0.5f) * uvscale}});
    }
    for (int i = 0; i < seg; i++) {
        unsigned a = base + 1 + i, b = a + 1;
        if (top) idx.insert(idx.end(), {base, a, b});
        else idx.insert(idx.end(), {base, b, a});
    }
}

void Viewport::build_meshes()
{
    for (int s = 1; s < (int)Shape::Count; s++) {
        std::vector<V> v;
        std::vector<unsigned> idx;
        switch ((Shape)s) {
        case Shape::Cube: {
            const float h = 0.62f, d = 2 * h;
            const float faces[6][12] = {
                {-h, h, h, d, 0, 0, 0, -d, 0, 0, 0, 1},     // front (+z)
                {h, h, -h, -d, 0, 0, 0, -d, 0, 0, 0, -1},   // back
                {h, h, h, 0, 0, -d, 0, -d, 0, 1, 0, 0},     // right
                {-h, h, -h, 0, 0, d, 0, -d, 0, -1, 0, 0},   // left
                {-h, h, -h, d, 0, 0, 0, 0, d, 0, 1, 0},     // top
                {-h, -h, h, d, 0, 0, 0, 0, -d, 0, -1, 0},   // bottom
            };
            for (auto &f : faces) {
                size_t b = v.size(), ib = idx.size();
                push_quad_grid(v, idx, 1, 1, face_fn, f);
                // make the winding counter-clockwise when seen from outside
                float *p0 = v[b].p, *p1 = v[b + 1].p, *p2 = v[b + 2].p;
                float e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]}, e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
                float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                if (n[0] * f[9] + n[1] * f[10] + n[2] * f[11] > 0)
                    for (size_t k = ib; k < idx.size(); k += 3) std::swap(idx[k + 1], idx[k + 2]);
            }
        } break;
        case Shape::Sphere: push_quad_grid(v, idx, 128, 64, sphere_fn, nullptr); break;
        case Shape::Cylinder:
            push_quad_grid(v, idx, 128, 8, cyl_side_fn, nullptr);
            disk(v, idx, 0.85f, 0.55f, true, 128, 1.1f / 1.7f);
            disk(v, idx, -0.85f, 0.55f, false, 128, 1.1f / 1.7f);
            break;
        case Shape::Torus: push_quad_grid(v, idx, 160, 64, torus_fn, nullptr); break;
        case Shape::Plane: push_quad_grid(v, idx, 1, 1, plane_fn, nullptr); break;
        default: break;
        }
        // grid winding: (a, c, b) is counter-clockwise for the parameterisations above when seen
        // from outside; we draw without culling anyway and light both faces.
        Mesh &m = mesh_[s];
        glGenVertexArrays(1, &m.vao);
        glBindVertexArray(m.vao);
        glGenBuffers(1, &m.vbo);
        glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(v.size() * sizeof(V)), v.data(), GL_STATIC_DRAW);
        glGenBuffers(1, &m.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(idx.size() * sizeof(unsigned)), idx.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(V), (void *)offsetof(V, p));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(V), (void *)offsetof(V, n));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(V), (void *)offsetof(V, uv));
        m.count = (int)idx.size();
        glBindVertexArray(0);
    }
}

// ------------------------------------------------------------------ setup

bool Viewport::init(char *err, int err_size)
{
    std::string fs2 = std::string("#version 330\n") + kCommon + kFs2DMain;
    std::string fs3 = std::string("#version 330\n") + kCommon + kFs3DMain;
    prog2d_ = gl_program(kVs2D, fs2.c_str(), err, err_size);
    if (!prog2d_) return false;
    prog3d_ = gl_program(kVs3D, fs3.c_str(), err, err_size);
    if (!prog3d_) return false;
    glGenVertexArrays(1, &empty_vao_);
    build_meshes();
    GLint mt = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mt);
    max_tex_ = mt;
    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    if (ext && strstr(ext, "texture_filter_anisotropic")) {
        GLfloat a = 1;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &a);
        aniso_ = std::min(16.0f, a);
    }
    while (glGetError() != GL_NO_ERROR) {}
    return true;
}

void Viewport::shutdown()
{
    for (GLuint &t : tex_) if (t) { glDeleteTextures(1, &t); t = 0; }
    if (color_tex_) glDeleteTextures(1, &color_tex_);
    if (fbo_) glDeleteFramebuffers(1, &fbo_);
    if (fbo_ms_) glDeleteFramebuffers(1, &fbo_ms_);
    if (rb_color_) glDeleteRenderbuffers(1, &rb_color_);
    if (rb_depth_) glDeleteRenderbuffers(1, &rb_depth_);
    if (rb_depth1_) glDeleteRenderbuffers(1, &rb_depth1_);
    for (auto &m : mesh_) {
        if (m.vao) glDeleteVertexArrays(1, &m.vao);
        if (m.vbo) glDeleteBuffers(1, &m.vbo);
        if (m.ibo) glDeleteBuffers(1, &m.ibo);
    }
    if (empty_vao_) glDeleteVertexArrays(1, &empty_vao_);
    if (prog2d_) glDeleteProgram(prog2d_);
    if (prog3d_) glDeleteProgram(prog3d_);
}

void Viewport::upload(int slot, const Image &src)
{
    if (tex_[slot]) { glDeleteTextures(1, &tex_[slot]); tex_[slot] = 0; }
    if (src.empty()) return;
    // downscale (box filter) if the GPU can't hold the full size
    const Image *img = &src;
    Image small;
    int f = 1;
    while (src.w / f > max_tex_ || src.h / f > max_tex_) f *= 2;
    if (f > 1) {
        small.alloc(src.w / f, src.h / f);
        small.kind = src.kind;
        small.channels = src.channels;
        for (int y = 0; y < small.h; y++)
            for (int x = 0; x < small.w; x++) {
                float acc[4] = {0, 0, 0, 0};
                for (int j = 0; j < f; j++)
                    for (int i = 0; i < f; i++) {
                        const float *p = src.at(x * f + i, y * f + j);
                        for (int c = 0; c < 4; c++) acc[c] += p[c];
                    }
                for (int c = 0; c < 4; c++) small.at(x, y)[c] = acc[c] / (f * f);
            }
        img = &small;
    }
    glGenTextures(1, &tex_[slot]);
    glBindTexture(GL_TEXTURE_2D, tex_[slot]);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (img->kind == PixelKind::U8) {
        std::vector<unsigned char> d(img->count() * 4);
        for (size_t i = 0; i < d.size(); i++) d[i] = (unsigned char)std::lround(std::min(1.0f, std::max(0.0f, img->px[i])) * 255.0f);
        if (img->is_gray()) for (size_t i = 0; i < img->count(); i++) d[i * 4 + 1] = d[i * 4 + 2] = d[i * 4];
        glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, img->w, img->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, d.data());
        decode_[slot] = 0;
    } else {
        std::vector<float> d(img->px);
        if (img->is_gray()) for (size_t i = 0; i < img->count(); i++) d[i * 4 + 1] = d[i * 4 + 2] = d[i * 4];
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, img->w, img->h, 0, GL_RGBA, GL_FLOAT, d.data());
        decode_[slot] = img->kind == PixelKind::U16 ? 1 : 0;
    }
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if (aniso_ > 1.0f) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, aniso_);
    tex_w_[slot] = img->w;
    tex_h_[slot] = img->h;
    glBindTexture(GL_TEXTURE_2D, 0);
    hdr_[slot] = img->kind == PixelKind::F32;
}

void Viewport::ensure_fbo(int w, int h)
{
    if (w == fbo_w_ && h == fbo_h_ && fbo_) return;
    if (color_tex_) { glDeleteTextures(1, &color_tex_); color_tex_ = 0; }
    if (fbo_) { glDeleteFramebuffers(1, &fbo_); fbo_ = 0; }
    if (fbo_ms_) { glDeleteFramebuffers(1, &fbo_ms_); fbo_ms_ = 0; }
    if (rb_color_) { glDeleteRenderbuffers(1, &rb_color_); rb_color_ = 0; }
    if (rb_depth_) { glDeleteRenderbuffers(1, &rb_depth_); rb_depth_ = 0; }
    if (rb_depth1_) { glDeleteRenderbuffers(1, &rb_depth1_); rb_depth1_ = 0; }
    fbo_w_ = w; fbo_h_ = h;

    glGenTextures(1, &color_tex_);
    glBindTexture(GL_TEXTURE_2D, color_tex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_tex_, 0);
    glGenRenderbuffers(1, &rb_depth1_);
    glBindRenderbuffer(GL_RENDERBUFFER, rb_depth1_);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 0, GL_DEPTH24_STENCIL8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb_depth1_);

    GLint max_samples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
    samples_ = std::min(4, (int)max_samples);
    if (samples_ > 1) {
        glGenFramebuffers(1, &fbo_ms_);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_ms_);
        glGenRenderbuffers(1, &rb_color_);
        glBindRenderbuffer(GL_RENDERBUFFER, rb_color_);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples_, GL_RGBA8, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb_color_);
        glGenRenderbuffers(1, &rb_depth_);
        glBindRenderbuffer(GL_RENDERBUFFER, rb_depth_);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples_, GL_DEPTH24_STENCIL8, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb_depth_);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {   // no MSAA here: render directly
            glDeleteFramebuffers(1, &fbo_ms_); fbo_ms_ = 0;
            samples_ = 0;
        }
    }
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Viewport::fit_2d(ViewState &v, int w, int h) const
{
    int iw = tex_w_[1] ? tex_w_[1] : tex_w_[0], ih = tex_h_[1] ? tex_h_[1] : tex_h_[0];
    if (!iw || !ih || w <= 0 || h <= 0) return;
    float aspect = (float)ih / iw;
    float n = (float)v.tiling;
    v.zoom = std::min(w / n, h / (n * aspect)) * 0.94f;
    v.cx = v.cy = n * 0.5f;
}

GLuint Viewport::render(int w, int h, const ViewState &v, float time_s)
{
    w = std::max(8, w); h = std::max(8, h);
    ensure_fbo(w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_ms_ ? fbo_ms_ : fbo_);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClearColor(0.075f, 0.078f, 0.085f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // slot A: what "result" shows (noise map, result, or the original if no result yet)
    int a = v.show_noise && tex_[2] ? 2 : (tex_[1] ? 1 : 0);
    int b = 0;
    if (tex_[0] || tex_[a]) {
        GLuint prog = v.shape == Shape::Flat ? prog2d_ : prog3d_;
        glUseProgram(prog);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex_[a] ? tex_[a] : tex_[b]);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, tex_[b] ? tex_[b] : tex_[a]);
        auto U = [&](const char *n) { return glGetUniformLocation(prog, n); };
        glUniform1i(U("uTexA"), 0);
        glUniform1i(U("uTexB"), 1);
        glUniform1i(U("uDecodeA"), decode_[a]);
        glUniform1i(U("uDecodeB"), decode_[b]);
        glUniform1i(U("uHdrA"), hdr_[a] ? 1 : 0);
        glUniform1i(U("uHdrB"), hdr_[b] ? 1 : 0);
        glUniform1f(U("uExposure"), v.exposure);
        glUniform2f(U("uSizeA"), (float)tex_w_[a], (float)tex_h_[a]);
        glUniform2f(U("uSizeB"), (float)tex_w_[b], (float)tex_h_[b]);
        glUniform1i(U("uMode"), (int)v.show);
        glUniform1f(U("uSplit"), v.split * w);
        glUniform1f(U("uTiling"), (float)v.tiling);
        glUniform1i(U("uGrid"), v.grid ? 1 : 0);

        if (v.shape == Shape::Flat) {
            int iw = tex_w_[b] ? tex_w_[b] : tex_w_[a], ih = tex_h_[b] ? tex_h_[b] : tex_h_[a];
            glUniform2f(U("uView"), (float)w, (float)h);
            glUniform2f(U("uCenter"), v.cx, v.cy);
            glUniform1f(U("uZoom"), std::max(1e-3f, v.zoom));
            glUniform1f(U("uAspect"), iw ? (float)ih / iw : 1.0f);
            glUniform1i(U("uPixel"), v.pixelated ? 1 : 0);
            glBindVertexArray(empty_vao_);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        } else {
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_LEQUAL);
            float yaw = v.yaw + (v.auto_rotate ? time_s * 0.35f : 0.0f);
            float pitch = v.pitch;
            float dist = v.dist;
            float target[3] = {v.tx, v.ty, v.tz};
            float eye[3] = {target[0] + dist * std::cos(pitch) * std::sin(yaw), target[1] + dist * std::sin(pitch),
                            target[2] + dist * std::cos(pitch) * std::cos(yaw)};
            M4 view = look_at(eye, target);
            M4 proj = perspective(38.0f * PI / 180.0f, (float)w / h, 0.05f, 100.0f);
            M4 model = ident();
            M4 mvp = mul(proj, mul(view, model));
            glUniformMatrix4fv(U("uMVP"), 1, GL_FALSE, mvp.m);
            glUniformMatrix4fv(U("uModel"), 1, GL_FALSE, model.m);
            float ly = v.light_yaw + yaw, lp = v.light_pitch;
            glUniform3f(U("uLight"), std::cos(lp) * std::sin(ly), std::sin(lp), std::cos(lp) * std::cos(ly));
            glUniform3f(U("uEye"), eye[0], eye[1], eye[2]);
            const Mesh &m = mesh_[(int)v.shape];
            glBindVertexArray(m.vao);
            glDrawElements(GL_TRIANGLES, m.count, GL_UNSIGNED_INT, nullptr);
            glDisable(GL_DEPTH_TEST);
        }
        glBindVertexArray(0);
        glUseProgram(0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (fbo_ms_) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_ms_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_);
        glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return color_tex_;
}

} // namespace tsi
