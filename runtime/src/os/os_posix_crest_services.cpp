// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"

#include <cstdio>
#include <limits>
#include <vector>
#include <dlfcn.h>
#include <link.h>

#include "miniz.h"

std::filesystem::path nx_os_executable_path(std::error_code& ec) {
    return std::filesystem::read_symlink("/proc/self/exe", ec);
}

bool nx_os_write_png(const std::filesystem::path& file, const uint8_t* rgba, uint32_t width, uint32_t height, std::string* err) {
    // After Recompia (Dittobyte/Recompia, runtime/src/services/album.cpp at cc422cb3).
    // The album keeps RGB only. miniz's PNG helper writes 16-bit dimensions and uses int for scanline sizes.
    if (!rgba || !width || !height || width > 0xffff || height > 0xffff ||
        (static_cast<size_t>(width) * 3 + 1) * height > std::numeric_limits<int>::max() - 57) {
        if (err) *err = "invalid PNG image";
        return false;
    }
    const size_t pixels = static_cast<size_t>(width) * height;
    std::vector<uint8_t> rgb(pixels * 3);
    for (size_t i = 0; i < pixels; ++i) {
        rgb[i * 3 + 0] = rgba[i * 4 + 0];
        rgb[i * 3 + 1] = rgba[i * 4 + 1];
        rgb[i * 3 + 2] = rgba[i * 4 + 2];
    }
    size_t size = 0;
    void* png = tdefl_write_image_to_png_file_in_memory(rgb.data(), static_cast<int>(width), static_cast<int>(height), 3, &size);
    if (!png) {
        if (err) *err = "PNG encoding failed";
        return false;
    }
    std::FILE* out = std::fopen(file.c_str(), "wb");
    if (!out) {
        mz_free(png);
        if (err) *err = "cannot open PNG file";
        return false;
    }
    const bool written = std::fwrite(png, 1, size, out) == size;
    const bool closed = std::fclose(out) == 0;
    mz_free(png);
    if (!written || !closed) {
        if (err) *err = "cannot write PNG file";
        std::error_code ec;
        std::filesystem::remove(file, ec);
        return false;
    }
    return true;
}

void* nx_os_open_code_mod(const char* path, std::string& err) {
    void* mod = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        const char* why = dlerror();
        err = why ? why : "dlopen failed";
    }
    return mod;
}

void* nx_os_code_mod_symbol(void* mod, const char* name) {
    link_map* image = nullptr;
    if (!mod || dlinfo(mod, RTLD_DI_LINKMAP, &image) != 0 || !image) return nullptr;
    void* sym = dlsym(mod, name);
    Dl_info owner{};
    void* owner_map = nullptr;
    // dlsym also searches DT_NEEDED libraries. Compare link maps, not load biases, which need not be unique.
    return sym && dladdr1(sym, &owner, &owner_map, RTLD_DL_LINKMAP) && owner_map == image ? sym : nullptr;
}
void nx_os_close_code_mod(void* mod) { dlclose(mod); }
