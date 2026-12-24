// ps5-discord - Loads the shipped emoji atlas (assets/art) into a texture.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app/concept.hpp"
#include "gfx/renderer.hpp"

namespace hui::app
{

// A missing file leaves a 0 texture; emoji are then drawn as text.
ArtSet load_art(gfx::Renderer &renderer, const std::string &dir);
// The atlas alone, as RGBA pixels and one spare: slow, so the PS4 app does it on another thread.
bool decode_emoji(const std::string &dir, std::vector<std::uint32_t> &pixels, int &w, int &h);

} // namespace hui::app
