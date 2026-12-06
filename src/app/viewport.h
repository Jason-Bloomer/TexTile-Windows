// Tiling Seam Inspector - the preview: a flat N x N tiling or a tiled material on a 3-D primitive.
#pragma once
#include "../core/image.h"
#include "gl.h"

namespace tsi {

enum class Shape { Flat = 0, Cube, Sphere, Cylinder, Torus, Plane, Count };
const char *shape_name(Shape s);

enum class Show { Result = 0, Original, Split };

struct ViewState {
    Shape shape = Shape::Flat;
    Show show = Show::Result;
    float split = 0.5f;          // split position (0..1 of the viewport width)
    int tiling = 3;              // repeats per UV unit (3 = the classic 3x3 check)
    bool grid = true;            // outline the tile borders
    bool pixelated = true;       // nearest-neighbour when zoomed in (2-D)
    bool show_noise = false;     // show the noise map instead of the result
    float exposure = 0.0f;       // stops, for HDR images
    // 2-D camera: centre in image units (0..tiling), zoom = pixels per image width
    float cx = 1.5f, cy = 1.5f, zoom = 0.0f;   // zoom 0 = fit on next frame
    // 3-D camera
    float yaw = 0.6f, pitch = 0.35f, dist = 3.4f, tx = 0, ty = 0, tz = 0;
    bool auto_rotate = false;
    float light_yaw = -0.8f, light_pitch = 0.7f;
};

class Viewport {
public:
    bool init(char *err, int err_size);
    void shutdown();

    // 0 = original, 1 = result, 2 = noise map. An empty image clears the slot.
    void upload(int slot, const Image &img);
    bool has(int slot) const { return tex_[slot] != 0; }

    // Renders into an off-screen buffer of w x h pixels; returns its colour texture (origin bottom-left).
    GLuint render(int w, int h, const ViewState &v, float time_s);

    void fit_2d(ViewState &v, int w, int h) const;
    int max_texture_size() const { return max_tex_; }

private:
    struct Mesh { GLuint vao = 0, vbo = 0, ibo = 0; int count = 0; };
    void build_meshes();
    void ensure_fbo(int w, int h);

    GLuint prog2d_ = 0, prog3d_ = 0, empty_vao_ = 0;
    GLuint tex_[3] = {0, 0, 0};
    int tex_w_[3] = {0, 0, 0}, tex_h_[3] = {0, 0, 0}, decode_[3] = {0, 0, 0};
    bool hdr_[3] = {false, false, false};
    Mesh mesh_[(int)Shape::Count];
    GLuint fbo_ms_ = 0, rb_color_ = 0, rb_depth_ = 0, fbo_ = 0, color_tex_ = 0, rb_depth1_ = 0;
    int fbo_w_ = 0, fbo_h_ = 0, samples_ = 0, max_tex_ = 4096;
    float aniso_ = 1.0f;
};

} // namespace tsi
