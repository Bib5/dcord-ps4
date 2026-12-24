// ps5-discord - Embeds, pictures and invites under a message, at the measures of Discord's own page.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

#include "screens/draw.hpp"
#include "screens/rich_text.hpp"

namespace screens
{

// What drawing one needs besides itself. k: one CSS pixel of Discord's page, here.
struct Page
{
    const Ink &ink;
    float k = 1.6875f;
    float width = 0.0f; // the room there is
    std::int64_t now_ms = 0;
    int utc_offset_minutes = 0;
    bool reveal = false; // spoilers show
};

struct Size
{
    float w = 0.0f, h = 0.0f;
};

// Each measures, and draws at (x, y) when list is given.
Size embed_card(const Page &page, const discord::Embed &embed, DrawList *list = nullptr, float x = 0.0f, float y = 0.0f);
Size invite_card(const Page &page, const discord::Snapshot &s, const discord::Invite &invite, bool mine, DrawList *list = nullptr,
                 float x = 0.0f, float y = 0.0f);

// Pictures side by side as Discord lays them out: one whole, more as tiles.
struct Tile
{
    std::string url; // without a size
    int w = 0, h = 0;
    std::string badge; // "GIF", "ALT", a video's play mark is ">"
    discord::ArtIndex art = 0;
    bool moving = false; // url gives an animated picture when asked
    std::string film{};  // the moving one, when it is elsewhere
};
Size picture_tiles(const Page &page, const std::vector<Tile> &tiles, DrawList *list = nullptr, float x = 0.0f, float y = 0.0f);

// url at the size it is drawn, through Discord's media proxy.
std::string sized(const std::string &url, float w, float h);
// The address of the same picture moving, "" when it does not, or GIFs are off.
std::string film_url(const Tile &tile, float w, float h);

} // namespace screens
