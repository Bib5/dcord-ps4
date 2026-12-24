// ps5-discord - Discord's markdown laid out and drawn (discord/markdown.hpp).
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Sizes follow Discord's own page: k is one of its CSS pixels here. A layout is kept while
// it is in use, so a chat full of text is measured once, not every frame.

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "discord/markdown.hpp"
#include "screens/draw.hpp"

namespace screens
{

struct TextLook
{
    float size = 27.0f; // the body's
    float line = 37.0f;
    float k = 1.6875f;
    Color color = Color::rgb(0xdfe2e8);
    bool bold = false;  // a title: everything in it
    bool embed = false; // inside an embed: code sits on a darker ground
};

class Laid
{
  public:
    float w = 0.0f; // the widest line
    float h = 0.0f;

  private:
    friend class Setter;
    friend void draw_rich(DrawList &, const Ink &, const Laid &, float, float, bool);
    struct Piece
    {
        enum class Kind : std::uint8_t
        {
            box, // behind the text
            text,
            emoji,
        };
        Kind kind = Kind::text;
        float x = 0, y = 0, w = 0, h = 0; // text: y is the baseline
        float size = 0, radius = 0;
        hui::ui::FontRef font; // by value: the layout outlives the screen that made it
        Color color;
        std::string text, id;
        std::uint16_t style = 0;
    };
    std::vector<Piece> pieces_;
};

// tail: small print after the last word ("(edited)").
std::shared_ptr<const Laid> lay_out(const Ink &ink, const discord::Rich &text, float width, const TextLook &look,
                                    std::int64_t now_ms, int utc_offset_minutes, const std::string &tail = {});
// x, y: the top left corner. reveal: spoilers show.
void draw_rich(DrawList &list, const Ink &ink, const Laid &laid, float x, float y, bool reveal);

} // namespace screens
