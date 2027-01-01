// PayLoader - A texture from a PNG file, decoded by the vendored stb_image.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gfx/image.hpp"

#include "core/save_file.hpp"

extern "C"
{
#include "third_party/stb/image.h"
}

#include <GL/glcorearb.h>

#include <string>
#include <vector>

namespace hui::gfx
{

std::uint32_t load_png_texture(const std::string &path, int *width_out, int *height_out)
{
    // Read with the kit's reader, not std::ifstream: libc++'s streams pull in locale functions
    // (strtod_l and others) that the console's libc lacks.
    std::string png;
    if (!save::read_file(path, &png) || png.empty())
        return 0;
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char *rgba =
        stbi_load_from_memory(reinterpret_cast<const unsigned char *>(png.data()),
                              static_cast<int>(png.size()), &width, &height, &channels, 4);
    if (rgba == nullptr)
        return 0;
    // The supplied KamTape wordmark was designed for white pages. Convert
    // the black lettering to white and key out only the connected exterior
    // around the green camera, keeping its white lettering opaque.
    if (path.ends_with("/logo.png") && width == 732 && height == 273)
    {
        constexpr int seam = 289;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < seam; ++x)
            {
                auto *p = rgba + 4 * (y * width + x);
                p[3] = 255 - p[0];
                p[0] = p[1] = p[2] = 255;
            }
        std::vector<int> pending{seam};
        while (!pending.empty())
        {
            int i = pending.back();
            pending.pop_back();
            auto *p = rgba + 4 * i;
            if (!p[3] || p[0] < 216 || p[1] < 216 || p[2] < 216)
                continue;
            p[3] = 0;
            if (i % width > seam)
                pending.push_back(i - 1);
            if (i % width < width - 1)
                pending.push_back(i + 1);
            if (i >= width)
                pending.push_back(i - width);
            if (i + width < width * height)
                pending.push_back(i + width);
        }
    }
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    // One level only: mip chains leave ps5-opengl's batched fast path.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    stbi_image_free(rgba);
    if (width_out)
        *width_out = width;
    if (height_out)
        *height_out = height;
    return texture;
}

} // namespace hui::gfx
