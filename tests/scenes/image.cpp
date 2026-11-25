// SPDX-License-Identifier: GPL-3.0-or-later
#include "image.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace sonar::scenes {
namespace {

int channel_difference(const uint8_t* a, const uint8_t* b) {
    int largest = 0;
    for (int c = 0; c < 4; ++c)
        largest = std::max(largest, std::abs(a[c] - b[c]));
    return largest;
}

} // namespace

bool load_png(const char* path, Image& out) {
    SDL_Surface* loaded = SDL_LoadPNG(path);
    if (!loaded)
        return false;
    SDL_Surface* rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(loaded);
    if (!rgba)
        return false;
    out.width = static_cast<uint32_t>(rgba->w);
    out.height = static_cast<uint32_t>(rgba->h);
    out.rgba.resize(size_t{out.width} * out.height * 4);
    const size_t row = size_t{out.width} * 4;
    for (uint32_t y = 0; y < out.height; ++y)
        std::memcpy(out.rgba.data() + y * row, static_cast<const uint8_t*>(rgba->pixels) + y * size_t(rgba->pitch),
                    row);
    SDL_DestroySurface(rgba);
    return true;
}

bool save_png(const char* path, const Image& image) {
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    SDL_Surface* surface =
        SDL_CreateSurfaceFrom(static_cast<int>(image.width), static_cast<int>(image.height), SDL_PIXELFORMAT_RGBA32,
                              const_cast<uint8_t*>(image.rgba.data()), static_cast<int>(image.width * 4));
    if (!surface)
        return false;
    const bool saved = SDL_SavePNG(surface, path);
    SDL_DestroySurface(surface);
    return saved;
}

Diff compare(const Image& actual, const Image& expected, int threshold) {
    Diff diff;
    const size_t pixels = size_t{actual.width} * actual.height;
    for (size_t i = 0; i < pixels; ++i) {
        const int d = channel_difference(actual.rgba.data() + i * 4, expected.rgba.data() + i * 4);
        diff.largest = std::max(diff.largest, d);
        if (d > threshold)
            ++diff.differing;
    }
    diff.share = pixels ? static_cast<double>(diff.differing) / static_cast<double>(pixels) : 0.0;
    return diff;
}

Image diff_image(const Image& actual, const Image& expected, int threshold) {
    Image out{actual.width, actual.height, std::vector<uint8_t>(actual.rgba.size())};
    for (size_t i = 0; i < actual.rgba.size(); i += 4) {
        uint8_t* o = out.rgba.data() + i;
        const uint8_t* e = expected.rgba.data() + i;
        if (channel_difference(actual.rgba.data() + i, e) > threshold) {
            o[0] = 255, o[1] = 0, o[2] = 0;
        } else {
            const auto gray = static_cast<uint8_t>((e[0] + e[1] + e[2]) / 12);
            o[0] = o[1] = o[2] = gray;
        }
        o[3] = 255;
    }
    return out;
}

} // namespace sonar::scenes
