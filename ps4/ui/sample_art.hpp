// SPDX-License-Identifier: GPL-3.0-or-later
// For pictures and measurements, without a network: the sample account gets pictures of the sizes that
// Discord sends. SAMPLE_PICTURES=<folder> uses avatar.png, icon.png and banner.png from there.
#pragma once

#include "app/concept.hpp"
#include "core/save_file.hpp"
#include "discord/client.hpp"
#include "gfx/renderer.hpp"
#include "third_party/stb/stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace ps4
{

class SampleArt
{
  public:
    SampleArt(hui::gfx::Renderer &renderer, hui::app::ArtSet &art) : renderer_(renderer)
    {
        art.remote = [this](const std::string &url) { return picture(url); };
    }
    static void fill(discord::Snapshot &s)
    {
        const auto user = [](discord::User &u) { u.avatar_url = "avatar.png?" + std::to_string(u.art); };
        user(s.me);
        for (discord::User &u : s.friends)
            user(u);
        for (discord::Room &r : s.live_rooms)
            r.art_url = "banner.png?" + std::to_string(r.art);
        for (discord::Guild &g : s.guilds)
        {
            g.icon_url = "icon.png?" + std::to_string(g.art);
            g.banner_url = "banner.png?" + std::to_string(g.art);
            for (discord::Room &r : g.rooms)
                r.art_url = g.banner_url;
        }
    }

  private:
    // As the client makes them.
    hui::app::ArtSet::Remote shaped(const std::string &url, int w, int h, std::vector<std::uint8_t> &&rgba)
    {
        discord::Image image;
        image.url = url, image.w = w, image.h = h, image.rgba = std::move(rgba);
        discord::shape_picture(image);
        return {renderer_.batch().create_texture(image.w, image.h, image.rgba.data()), image.w, image.h};
    }
    hui::app::ArtSet::Remote picture(const std::string &url)
    {
        std::string name = url.substr(0, url.find('?'));
        std::string which = url;
        if (name != "avatar.png" && name != "icon.png" && name != "banner.png") // a picture someone sent
            which = "banner.png?" + std::to_string(std::hash<std::string>{}(url) % 1000), name = name.rfind("file://", 0) == 0 ? name : "banner.png";
        if (name.rfind("file://", 0) == 0 || name.empty())
            return {};
        const auto [at, fresh] = made_.try_emplace(url);
        if (!fresh)
            return at->second;
        std::string file;
        const char *folder = std::getenv("SAMPLE_PICTURES");
        if (folder && hui::save::read_file(std::string(folder) + "/" + name, &file, 16u << 20))
        {
            int n = 0;
            stbi_uc *px = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(file.data()), static_cast<int>(file.size()),
                                                &at->second.w, &at->second.h, &n, 4);
            if (px)
                at->second = shaped(url, at->second.w, at->second.h, {px, px + static_cast<std::size_t>(at->second.w) * static_cast<std::size_t>(at->second.h) * 4});
            stbi_image_free(px);
            return at->second;
        }
        const bool banner = name == "banner.png";
        const int w = banner ? 600 : 128, h = banner ? 338 : 128;
        const unsigned seed = static_cast<unsigned>(std::atoi(which.c_str() + name.size() + 1)) * 2654435761u + 77u;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        const auto hue = [](float at, float light, float *rgb) // a colour of the wheel, softened
        {
            for (int c = 0; c < 3; ++c)
                rgb[c] = light * (0.62f + 0.38f * std::cos(6.2832f * (at - static_cast<float>(c) / 3.0f)));
        };
        const float at_hue = static_cast<float>(seed >> 24) / 256.0f;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                const float u = static_cast<float>(x) / static_cast<float>(w), v = static_cast<float>(y) / static_cast<float>(h);
                float top[3], low[3], rgb[3];
                hue(at_hue, 0.42f, top), hue(at_hue + 0.13f, 0.95f, low);
                if (banner) // a sky, a sun, and hills one behind another
                {
                    for (int c = 0; c < 3; ++c)
                        rgb[c] = top[c] + (low[c] - top[c]) * v;
                    const float sx = u - 0.2f - static_cast<float>(seed >> 8 & 255) / 420.0f, sy = (v - 0.42f) * 0.56f, sun = std::sqrt(sx * sx + sy * sy);
                    for (float &c : rgb)
                        c += std::clamp((0.07f - sun) * 160.0f, 0.0f, 1.0f) * 0.4f + std::max(0.0f, 0.3f - sun) * 0.5f;
                    for (int k = 0; k < 4; ++k)
                    {
                        const float phase = static_cast<float>((seed >> (k * 5)) & 31), at = 0.5f + 0.13f * static_cast<float>(k) +
                            0.06f * std::sin(u * (4.0f + static_cast<float>(k)) + phase) + 0.025f * std::sin(u * (13.0f + 3.0f * static_cast<float>(k)) + phase * 1.7f);
                        const float in = std::clamp((v - at) * static_cast<float>(h), 0.0f, 1.0f);
                        float hill[3];
                        hue(at_hue + 0.05f * static_cast<float>(k), 0.5f - 0.11f * static_cast<float>(k), hill);
                        for (int c = 0; c < 3; ++c)
                            rgb[c] += (hill[c] - rgb[c]) * in;
                    }
                }
                else // a head and shoulders, on a colour
                {
                    const float dx = u - 0.5f, head = std::sqrt(dx * dx + (v - 0.4f) * (v - 0.4f)), body = std::sqrt(dx * dx * 0.75f + (v - 1.06f) * (v - 1.06f));
                    const float shape = name == "icon.png" ? 0.3f - std::fabs(dx) - std::fabs(v - 0.5f) : std::max(0.19f - head, 0.4f - body); // a server: a diamond
                    const float in = std::clamp(shape * static_cast<float>(h), 0.0f, 1.0f);
                    for (int c = 0; c < 3; ++c)
                        rgb[c] = (top[c] + (low[c] - top[c]) * (u + v) * 0.5f) * (1.0f - in) + in * (0.35f * low[c] + 0.62f);
                }
                std::uint8_t *p = &px[static_cast<std::size_t>(y * w + x) * 4];
                for (int c = 0; c < 3; ++c)
                    p[c] = static_cast<std::uint8_t>(std::clamp(rgb[c], 0.0f, 1.0f) * 255.0f);
                p[3] = 255;
            }
        return at->second = shaped(url, w, h, std::move(px));
    }

    hui::gfx::Renderer &renderer_;
    std::map<std::string, hui::app::ArtSet::Remote> made_;
};

} // namespace ps4
