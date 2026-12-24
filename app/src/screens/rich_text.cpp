// ps5-discord - Discord's markdown laid out and drawn.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/rich_text.hpp"

#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "screens/style.hpp"

namespace screens
{

using namespace style;
using discord::Block;
using discord::Span;

namespace
{

const Color kLink = Color::rgb(0x00a8fc);
const Color kMentionText = Color::rgb(0xc9cdfb);
const Color kMentionBox = Color::rgb(0x5865f2, 0.3f);
const Color kHidden = Color::rgb(0x454a57);

// The next piece a line can break after: a word with the spaces behind it, or one letter of
// a script that is written without spaces.
std::size_t word_length(std::string_view s)
{
    const auto letter = [&](std::size_t i)
    {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        return std::min<std::size_t>(c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4, s.size() - i);
    };
    const auto wide = [&](std::size_t i) // CJK and kana: 0xE2BA80 (U+2E80) up to 0xEDFFFF
    { return s.size() - i >= 3 && static_cast<unsigned char>(s[i]) >= 0xe3 && static_cast<unsigned char>(s[i]) <= 0xed; };
    std::size_t i = 0;
    if (s.empty())
        return 0;
    if (wide(0))
        return letter(0);
    while (i < s.size() && s[i] != ' ' && !(i > 0 && wide(i)))
        i += letter(i);
    while (i < s.size() && s[i] == ' ')
        ++i;
    return std::max<std::size_t>(i, 1);
}

} // namespace

// Lays the blocks out one under another.
class Setter
{
  public:
    Setter(const Ink &ink, const discord::Rich &rich, float width, const TextLook &look, std::int64_t now_ms, int utc)
        : ink_(ink), rich_(rich), width_(width), look_(look), now_ms_(now_ms), utc_(utc)
    {
    }

    std::shared_ptr<const Laid> run(const std::string &tail)
    {
        const std::vector<Block> &all = rich_.blocks;
        for (std::size_t i = 0; i < all.size(); ++i)
        {
            const Block &b = all[i];
            const bool first = i == 0, last = i + 1 == all.size();
            indent_ = b.quote ? 12.0f * look_.k : 0.0f;
            // Margins above and below fall together, as in a browser: the larger one counts.
            const auto above = [&](float margin) { y_ += std::max(0.0f, margin - below_); };
            const float top = y_;
            Look now{look_.size * (rich_.jumbo ? 1.8f : 1.0f), look_.line * (rich_.jumbo ? 1.75f : 1.0f), look_.color, look_.bold};
            switch (b.kind)
            {
            case Block::Kind::heading:
                above((first ? 8.0f : 16.0f) * look_.k);
                now.size = (b.level == 1 ? 24.0f : b.level == 2 ? 20.0f : 16.0f) * look_.k;
                now.line = now.size * 1.375f;
                now.color = kText, now.bold = true;
                break;
            case Block::Kind::small:
                now.size = 13.0f * look_.k, now.line = now.size * 1.375f, now.color = kDim;
                break;
            case Block::Kind::item: {
                above(first || all[i - 1].kind != Block::Kind::item ? 4.0f * look_.k : 0.0f);
                const float at = indent_ + (6.0f + 20.0f * static_cast<float>(b.level)) * look_.k;
                begin(now);
                if (b.marker.empty())
                {
                    const float r = 2.6f * look_.k;
                    box(at, y_ + now.line * 0.5f - r, 2.0f * r, 2.0f * r, r, look_.color);
                }
                else
                    word(b.marker, 0, {}, at);
                indent_ = at + (b.marker.empty() ? 14.0f * look_.k : ink_.fonts.regular.measure(b.marker, now.size) + 6.0f * look_.k);
                break;
            }
            case Block::Kind::code:
                code(b.spans[0].text);
                quote_bar(b, top);
                below_ = 0.0f;
                continue;
            default:
                break;
            }
            begin(now);
            x_ = indent_;
            for (const Span &s : b.spans)
                span(s);
            if (last && !tail.empty())
            {
                now_.size = 12.0f * look_.k, now_.color = kFaint, now_.bold = false;
                word((x_ > indent_ ? "  " : "") + tail, 0, {}, x_);
            }
            end_line();
            below_ = b.kind == Block::Kind::heading && !last ? 8.0f * look_.k : b.kind == Block::Kind::item ? 4.0f * look_.k : 0.0f;
            y_ += below_;
            quote_bar(b, top);
        }
        if (!all.empty() && all.back().kind == Block::Kind::code && !tail.empty())
        {
            indent_ = x_ = 0.0f;
            begin({12.0f * look_.k, look_.line, kFaint, false});
            word(tail, 0, {}, 0.0f);
            end_line();
        }
        out_->h = y_;
        return out_;
    }

  private:
    struct Look
    {
        float size, line;
        Color color;
        bool bold;
    };
    void begin(const Look &look)
    {
        now_ = look;
    }
    float baseline() const
    {
        return y_ + now_.line * 0.73f;
    }
    void end_line()
    {
        y_ += now_.line;
        x_ = indent_;
    }
    void box(float x, float y, float w, float h, float radius, Color color, std::uint16_t style = 0)
    {
        Laid::Piece p;
        p.kind = Laid::Piece::Kind::box;
        p.x = x, p.y = y, p.w = w, p.h = h, p.radius = radius, p.color = color, p.style = style;
        out_->pieces_.push_back(std::move(p));
    }
    // One word on the line; joins the last one when both look the same.
    void word(const std::string &text, std::uint16_t style, const std::string &id, float x)
    {
        const bool mono = (style & Span::code) != 0;
        const hui::ui::FontRef &font = mono ? ink_.fonts.mono : (style & Span::bold) != 0 || now_.bold ? ink_.fonts.semibold : ink_.fonts.regular;
        const float size = mono ? now_.size * 0.85f : now_.size, w = font.measure(text, size);
        Color color = now_.color;
        if ((style & Span::link) != 0)
            color = kLink;
        if ((style & Span::mention) != 0)
            color = (style & Span::me) != 0 ? kText : kMentionText;
        std::vector<Laid::Piece> &all = out_->pieces_;
        if (!all.empty() && all.back().kind == Laid::Piece::Kind::text && all.back().y == baseline() && all.back().style == style && all.back().font.font == font.font &&
            all.back().size == size && all.back().id == id && all.back().x + all.back().w == x)
        {
            all.back().text += text;
            all.back().w += w;
        }
        else
        {
            Laid::Piece p;
            p.x = x, p.y = baseline(), p.w = w, p.h = now_.line, p.size = size, p.font = font, p.color = color, p.text = text, p.id = id, p.style = style;
            all.push_back(std::move(p));
        }
        x_ = x + w;
        std::size_t spaces = text.size() - (text.find_last_not_of(' ') + 1);
        out_->w = std::max(out_->w, x_ - static_cast<float>(spaces) * font.measure(" ", size));
    }

    // A mention, a time or a bit of code: on its own little ground, not broken unless it must be.
    void chip(const std::string &text, std::uint16_t style, Color ground)
    {
        const bool mono = (style & Span::code) != 0;
        const hui::ui::FontRef &font = mono ? ink_.fonts.mono : (style & (Span::bold | Span::me)) != 0 ? ink_.fonts.semibold : ink_.fonts.regular;
        const float size = mono ? now_.size * 0.85f : now_.size, pad = (mono ? 3.0f : 2.0f) * look_.k;
        if ((style & Span::me) != 0)
            style |= Span::bold;
        const float w = font.measure(text, size) + 2.0f * pad;
        if (x_ > indent_ && x_ + w > width_)
            end_line();
        if (indent_ + w > width_) // longer than a line: as plain words
            return words(text, style);
        box(x_, y_ + now_.line * 0.06f, w, now_.line * 0.88f, 3.0f * look_.k, ground, style & Span::spoiler);
        word(text, style, {}, x_ + pad);
        x_ += pad;
        out_->w = std::max(out_->w, x_);
    }

    void words(std::string_view s, std::uint16_t style, const std::string &id = {})
    {
        const bool mono = (style & Span::code) != 0;
        const hui::ui::FontRef &font = mono ? ink_.fonts.mono : (style & Span::bold) != 0 || now_.bold ? ink_.fonts.semibold : ink_.fonts.regular;
        const float size = mono ? now_.size * 0.85f : now_.size;
        while (!s.empty())
        {
            std::size_t n = word_length(s);
            const std::size_t bare = s.substr(0, n).find_last_not_of(' ') + 1;
            float w = font.measure(s.substr(0, bare), size);
            if (x_ > indent_ && x_ + w > width_ + 0.5f)
                end_line();
            if (indent_ + w > width_) // longer than a line (an address): cut where it is full
            {
                std::size_t cut = 0;
                for (std::size_t next = 0; next < bare; cut = next)
                {
                    const unsigned char c = static_cast<unsigned char>(s[next]);
                    next = std::min<std::size_t>(next + (c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4), bare);
                    if (cut > 0 && font.measure(s.substr(0, next), size) > width_ - indent_)
                        break;
                }
                n = cut;
            }
            word(std::string(s.substr(0, n)), style, id, x_);
            s.remove_prefix(n);
        }
    }

    void span(const Span &s)
    {
        if ((s.style & Span::emoji) != 0)
        {
            const float side = now_.size * 1.3f;
            if (x_ > indent_ && x_ + side > width_)
                end_line();
            Laid::Piece p;
            p.kind = Laid::Piece::Kind::emoji;
            p.x = x_, p.y = y_ + (now_.line - side) * 0.5f, p.w = p.h = side, p.text = s.text, p.id = s.id, p.style = s.style;
            out_->pieces_.push_back(std::move(p));
            x_ += side + now_.size * 0.08f;
            out_->w = std::max(out_->w, x_);
        }
        else if ((s.style & Span::time) != 0)
            chip(discord::time_text(std::strtoll(s.id.c_str(), nullptr, 10), s.text.empty() ? 'f' : s.text[0], now_ms_, utc_), s.style & Span::spoiler,
                 Color::rgb(0xffffff, 0.07f));
        else if ((s.style & Span::mention) != 0)
            chip(s.text, s.style, (s.style & Span::me) != 0 ? kCoral : kMentionBox);
        else if ((s.style & Span::code) != 0)
            chip(s.text, s.style, look_.embed ? kGround : kRaised);
        else
            words(s.text, s.style, s.id);
    }

    void code(const std::string &text)
    {
        const float size = 14.0f * look_.k, line = 18.0f * look_.k, pad = 8.0f * look_.k;
        const float top = y_ + 6.0f * look_.k, left = indent_, before = width_;
        const std::size_t at = out_->pieces_.size();
        box(left, top, 0.0f, 0.0f, 4.0f * look_.k, look_.embed ? kGround : kRaised);
        begin({size / 0.85f, line, look_.color, false}); // word() makes code smaller by itself
        y_ = top + pad;
        indent_ = x_ = left + pad, width_ -= pad;
        for (std::size_t from = 0; from <= text.size();)
        {
            const std::size_t end = std::min(text.find('\n', from), text.size());
            words(std::string_view(text).substr(from, end - from), Span::code);
            end_line();
            from = end + 1;
        }
        y_ += pad;
        width_ = before;
        out_->w = std::max(out_->w, width_ * 0.9f);
        out_->pieces_[at].w = std::min(width_ - left, std::max(out_->w - left, width_ * 0.9f - left)), out_->pieces_[at].h = y_ - top;
        indent_ = x_ = left;
    }

    void quote_bar(const Block &b, float top)
    {
        if (b.quote)
            box(0.0f, top, 4.0f * look_.k, y_ - top, 0.0f, Color::rgb(0x4e5058));
    }

    const Ink &ink_;
    const discord::Rich &rich_;
    float width_;
    const TextLook look_;
    const std::int64_t now_ms_;
    const int utc_;
    Look now_{};
    float x_ = 0.0f, y_ = 0.0f, indent_ = 0.0f;
    float below_ = 0.0f; // the margin the last block left under it
    std::shared_ptr<Laid> out_ = std::make_shared<Laid>();
};

std::shared_ptr<const Laid> lay_out(const Ink &ink, const discord::Rich &text, float width, const TextLook &look, std::int64_t now_ms, int utc,
                                    const std::string &tail)
{
    static std::unordered_map<std::uint64_t, std::shared_ptr<const Laid>> kept;
    std::uint64_t key = text.key;
    const auto mix = [&key](std::uint64_t v) { key = (key ^ v) * 1099511628211ull; };
    for (const float f : {width, look.size, look.line, look.k, look.color.r, look.color.g, look.color.b, static_cast<float>(look.bold), static_cast<float>(look.embed),
                          static_cast<float>(tail.size()), static_cast<float>(utc)})
    {
        std::uint32_t bits;
        std::memcpy(&bits, &f, sizeof bits);
        mix(bits);
    }
    if (text.timed)
        mix(static_cast<std::uint64_t>(now_ms / 20000));
    if (const auto found = kept.find(key); found != kept.end())
        return found->second;
    if (kept.size() > 1200) // a long scroll's worth
        kept.clear();
    return kept[key] = Setter(ink, text, width, look, now_ms, utc).run(tail);
}

void draw_rich(DrawList &list, const Ink &ink, const Laid &laid, float x, float y, bool reveal)
{
    using Kind = Laid::Piece::Kind;
    const auto hidden = [&](const Laid::Piece &p) { return (p.style & Span::spoiler) != 0 && !reveal; };
    for (const Laid::Piece &p : laid.pieces_)
        if (p.kind == Kind::box && !hidden(p))
            list.rounded_rect({x + p.x, y + p.y, p.w, p.h}, p.radius, p.color);
    for (const Laid::Piece &p : laid.pieces_)
    {
        if (p.kind == Kind::box)
            continue;
        const float top = p.kind == Kind::emoji ? p.y : p.y - p.h * 0.7f, h = p.kind == Kind::emoji ? p.h : p.h * 0.94f;
        if (hidden(p)) // Discord covers it; "Show spoilers" in the message's menu lifts it
        {
            list.rounded_rect({x + p.x, y + top, p.w + 1.0f, h}, 4.0f, kHidden);
            continue;
        }
        if ((p.style & Span::spoiler) != 0)
            list.rounded_rect({x + p.x, y + top, p.w + 1.0f, h}, 4.0f, Color::rgb(0xffffff, 0.1f));
        if (p.kind == Kind::emoji)
        {
            emoji_picture(list, ink, p.text, p.id, {x + p.x, y + p.y, p.w, p.h}, (p.style & Span::moves) != 0);
            continue;
        }
        list.set_italic((p.style & Span::italic) != 0);
        hui::ui::text(list, p.font, p.text, x + p.x, y + p.y, p.size, p.color);
        list.set_italic(false);
        const float thick = std::max(1.5f, p.size * 0.065f);
        if ((p.style & Span::underline) != 0)
            list.rounded_rect({x + p.x, y + p.y + p.size * 0.12f, p.w, thick}, 0.0f, p.color);
        if ((p.style & Span::strike) != 0)
            list.rounded_rect({x + p.x, y + p.y - p.size * 0.28f, p.w, thick}, 0.0f, p.color);
    }
}

} // namespace screens
