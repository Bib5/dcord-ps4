// ps5-discord - Discord's markdown, read into blocks and styled runs of text.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a message or an embed says, ready to lay out (screens/rich_text.hpp). It comes from
// other people: every rule ends, and nothing nests deeper than kDeepest.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace discord
{

struct Span
{
    enum Style : std::uint16_t
    {
        bold = 1,
        italic = 2,
        underline = 4,
        strike = 8,
        code = 16,
        spoiler = 32,
        link = 64,
        mention = 128, // someone, a role, a channel
        me = 256,      // ... the account itself
        emoji = 512,   // text is the emoji, or a server emoji's name (id: which one)
        time = 1024,   // text is Discord's style letter (id: unix seconds)
        moves = 2048,  // a server emoji that is animated
    };
    std::string text;
    std::uint16_t style = 0;
    std::string id;
};

struct Block // a line, or a block of code
{
    enum class Kind : std::uint8_t
    {
        text,
        heading, // level 1 to 3
        small,   // -# small print
        item,    // of a list, level deep; marker "" is a bullet
        code,
    };
    Kind kind = Kind::text;
    int level = 0;
    bool quote = false;
    std::string marker;
    std::vector<Span> spans;
};

struct Rich
{
    std::vector<Block> blocks;
    bool jumbo = false;   // a few emoji alone: drawn large
    bool spoiler = false; // something is hidden
    bool timed = false;   // "in 5 minutes": changes by itself
    std::uint64_t key = 0; // of what it says, for the layout's cache
    bool empty() const
    {
        return blocks.empty();
    }
};

// The names behind an id: kind is '@' a person, '&' a role, '#' a channel; "" when unknown.
using NameOf = std::function<std::string(char kind, const std::string &id)>;

Rich parse_markdown(std::string_view raw, const NameOf &name_of, const std::string &my_id = {});
// The invite codes in a message ("discord.gg/abc"), each once.
std::vector<std::string> invite_codes(std::string_view raw);
// A <t:…> as Discord writes it: style R is "in 5 minutes", t 16:20, d 20/04/2026, D 20 April 2026,
// f 20 April 2026 16:20 (also ""), F Tuesday, 20 April 2026 16:20, T 16:20:30.
std::string time_text(std::int64_t unix_s, char style, std::int64_t now_ms, int utc_offset_minutes);

} // namespace discord
