// Native (non-Windows) test driver for the portable core.
//   tsi_cli analyze <in>
//   tsi_cli fix <in> <out> [key=value ...] [noise=<noise.png>]
//   tsi_cli tile <in> <out> [n]          writes an n x n tiled preview (default 3)
#include "../src/core/image_io.h"
#include "../src/core/seamfix.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

using namespace tsi;

int main(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "analyze")) {
        Image img; LoadInfo li;
        if (!load_image(argv[2], img, li)) { fprintf(stderr, "load: %s\n", li.error.c_str()); return 2; }
        SeamStats s = analyze(img);
        printf("w=%d h=%d channels=%d kind=%d seam_x=%.3f seam_y=%.3f large_scale=%.3f\n", img.w, img.h, img.channels,
               (int)img.kind, s.seam_x, s.seam_y, s.large_scale);
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "fix")) {
        Image img, out, noise; LoadInfo li;
        if (!load_image(argv[2], img, li)) { fprintf(stderr, "load: %s\n", li.error.c_str()); return 2; }
        FixParams p;
        std::string noise_path;
        for (int i = 4; i < argc; i++) {
            std::string kv = argv[i];
            size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            if (kv.substr(0, eq) == "noise") noise_path = kv.substr(eq + 1);
            else if (!set_param(p, kv.substr(0, eq), kv.substr(eq + 1))) { fprintf(stderr, "bad param %s\n", argv[i]); return 3; }
        }
        auto t0 = std::chrono::steady_clock::now();
        Progress prog;
        if (!fix_image(img, p, out, noise_path.empty() ? nullptr : &noise, &prog)) { fprintf(stderr, "fix failed\n"); return 4; }
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::string err;
        if (!save_image(argv[3], out, err)) { fprintf(stderr, "save: %s\n", err.c_str()); return 5; }
        if (!noise_path.empty() && !save_image(noise_path, noise, err)) { fprintf(stderr, "save noise: %s\n", err.c_str()); return 5; }
        SeamStats a = analyze(img), b = analyze(out);
        printf("%s: %.0f ms  seam_x %.2f -> %.2f  seam_y %.2f -> %.2f  large %.2f -> %.2f\n", method_name(p.method), ms,
               a.seam_x, b.seam_x, a.seam_y, b.seam_y, a.large_scale, b.large_scale);
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "tile")) {
        Image img; LoadInfo li;
        if (!load_image(argv[2], img, li)) { fprintf(stderr, "load: %s\n", li.error.c_str()); return 2; }
        int n = argc >= 5 ? atoi(argv[4]) : 3;
        Image t; t.channels = img.channels; t.kind = img.kind; t.alloc(img.w * n, img.h * n);
        for (int y = 0; y < t.h; y++)
            for (int x = 0; x < t.w; x++) memcpy(t.at(x, y), img.at(x % img.w, y % img.h), 16);
        std::string err;
        if (!save_image(argv[3], t, err)) { fprintf(stderr, "save: %s\n", err.c_str()); return 5; }
        return 0;
    }
    fprintf(stderr, "usage: tsi_cli analyze|fix|tile ...\n");
    return 1;
}
