// ps5-discord - Loads the shipped emoji atlas into a texture.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/art.hpp"

#include <cstring>

#include "core/save_file.hpp"
#include "third_party/stb/stb_image.h"

namespace hui::app
{

bool decode_emoji(const std::string &dir, std::vector<std::uint32_t> &pixels, int &w, int &h)
{
    std::string data;
    if (!save::read_file(dir + "/emoji.png", &data, 16u << 20)) // past the 4 MB default
        return false;
    int n = 0;
    std::uint8_t *px = stbi_load_from_memory(reinterpret_cast<const std::uint8_t *>(data.data()),
                                             static_cast<int>(data.size()), &w, &h, &n, 4);
    if (!px)
        return false;
    const std::size_t size = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    pixels.resize(size + 1, 0xff000000u);
    std::memcpy(pixels.data(), px, size * 4);
    stbi_image_free(px);
    return true;
}

ArtSet load_art(gfx::Renderer &renderer, const std::string &dir)
{
    ArtSet art;
    std::vector<std::uint32_t> pixels;
    if (decode_emoji(dir, pixels, art.emoji_w, art.emoji_h))
        art.emoji = renderer.batch().create_texture(art.emoji_w, art.emoji_h,
                                                    reinterpret_cast<const std::uint8_t *>(pixels.data()));
    return art;
}

} // namespace hui::app
