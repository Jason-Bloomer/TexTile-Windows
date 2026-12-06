// Tiling Seam Inspector - image loading and saving.
//
// stb_image covers PNG (8/16-bit), JPEG, TGA, BMP, PSD, GIF, HDR and PNM everywhere.
// On Windows, WIC adds TIFF, WebP, JPEG XR and DDS (reading) and TIFF (writing).
// Paths are UTF-8.
#pragma once
#include "image.h"
#include <string>

namespace tsi {

struct LoadInfo {
    std::string format;   // lower-case extension without the dot: "png", "tif" ...
    std::string error;
};

bool load_image(const std::string &path, Image &out, LoadInfo &info);

// Saves in the format named by the path's extension, keeping the image's channel count and
// bit depth where the format allows it (16-bit PNG and TIFF, float HDR). JPEG quality 1..100.
bool save_image(const std::string &path, const Image &img, std::string &error, int jpeg_quality = 95);

// True if save_image can write this extension ("png", ".PNG" and "file.png" all work).
bool can_write(const std::string &path_or_ext);

// Lower-case extension without the dot ("" if none).
std::string ext_of(const std::string &path);

// Every extension the loader understands on this platform (with dots), e.g. {".png", ".jpg", ...}.
const char *const *readable_extensions();

// Platform hooks (implemented in wic_io.cpp on Windows; absent elsewhere).
#ifdef _WIN32
bool wic_load(const std::string &path, Image &out, std::string &error);
bool wic_save(const std::string &path, const Image &img, std::string &error);
#endif

// Reads/writes whole files with UTF-8 paths (wide APIs on Windows).
bool read_file(const std::string &path, std::vector<unsigned char> &data);
bool write_file(const std::string &path, const void *data, size_t size);

} // namespace tsi
