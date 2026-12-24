// ps5-discord - Embeds, pictures and invites under a message.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The numbers are CSS pixels of Discord's page in a browser (checked against the open
// replica github.com/ItzDerock/discord-components); Page::k scales them all to the TV.

#include "screens/embed.hpp"

#include <algorithm>
#include <cmath>

#include "discord/sample.hpp"
#include "screens/style.hpp"

namespace screens
{

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;
using discord::Embed;

namespace
{

constexpr float kWidest = 520.0f, kWithPicture = 432.0f; // the card, its bar included
constexpr float kPictureW = 400.0f, kPictureH = 300.0f;
constexpr float kBar = 4.0f, kLeft = 12.0f, kRightPad = 16.0f, kTop = 8.0f, kBottom = 16.0f;
const Color kCard = Color::rgb(0x22252c), kCardBar = Color::rgb(0x3a3f4a);

Size fitted(float w, float h, float most_w, float most_h)
{
    if (w <= 0.0f || h <= 0.0f)
        w = 400.0f, h = 225.0f; // Discord did not say
    const float s = std::min({1.0f, most_w / w, most_h / h});
    return {w * s, h * s};
}

// The picture, cropped to fill r; a quiet ground while it loads. hidden: a spoiler, covered.
// film: the same picture moving, shown instead once it is here.
bool picture(const Page &page, DrawList &list, const std::string &url, const Rect &r, float radius, discord::ArtIndex art = 0, bool hidden = false,
             const std::string &film = {})
{
    if (hidden)
        return list.rounded_rect(r, radius, Color::rgb(0x454a57)), false;
    hui::app::ArtSet::Remote pic = page.ink.art.remote && !film.empty() ? page.ink.art.remote(film) : hui::app::ArtSet::Remote{};
    const bool moves = pic.texture != 0;
    if (!moves && page.ink.art.remote && !url.empty())
        pic = page.ink.art.remote(fit_url(url, r.w, r.h));
    if (pic.texture == 0 || pic.w <= 0 || pic.h <= 0)
    {
        if (page.ink.art.remote)
            list.rounded_rect(r, radius, kRaisedHigh);
        else
            scene(list, page.ink, art, r, radius);
        return false;
    }
    const float want = r.w / r.h, have = static_cast<float>(pic.w) / static_cast<float>(pic.h);
    const float u = have > want ? want / have : 1.0f, v = have > want ? 1.0f : have / want;
    list.image(pic.texture, r, {(1.0f - u) * 0.5f, (1.0f - v) * 0.5f, u, v}, Color::rgb(0xffffff), radius);
    return moves;
}

void badge(const Page &page, DrawList &list, const std::string &text, const Rect &r)
{
    const float k = page.k;
    if (text == ">") // a video: the play button in the middle
    {
        const float cx = r.cx(), cy = r.cy(), s = 24.0f * k;
        list.circle(cx, cy, s, Color::rgb(0x000000, 0.6f));
        const float arrow[] = {cx - s * 0.32f, cy - s * 0.45f, cx + s * 0.5f, cy, cx - s * 0.32f, cy + s * 0.45f};
        list.polygon(arrow, 3, kText);
        return;
    }
    const float size = 11.0f * k, w = page.ink.fonts.semibold.measure(text, size) + 12.0f * k;
    list.rounded_rect({r.x + 8.0f * k, r.y + 8.0f * k, w, 18.0f * k}, 4.0f * k, Color::rgb(0x000000, 0.7f));
    ui::text(list, page.ink.fonts.semibold, text, r.x + 8.0f * k + w * 0.5f, r.y + 21.0f * k, size, kText, gfx::Align::center);
}

// One line, cut with an ellipsis; returns how wide it came out.
float line(const Page &page, DrawList *list, const ui::FontRef &font, const std::string &text, float x, float top, float size, float height, float width,
           Color color)
{
    const std::string shown = fit(font, text, size, width);
    if (list != nullptr)
        ui::text(*list, font, shown, x, top + height * 0.5f + size * 0.355f, size, color);
    (void)page;
    return font.measure(shown, size);
}

} // namespace

std::string sized(const std::string &url, float w, float h)
{
    if (url.empty() || url.rfind("https://", 0) != 0)
        return url;
    const auto even = [](float v) { return std::to_string(std::clamp(static_cast<int>(std::lround(v)), 1, 1760)); };
    return url + (url.find('?') == std::string::npos ? "?" : "&") + "format=webp&width=" + even(w) + "&height=" + even(h);
}

std::string film_url(const Tile &tile, float w, float h)
{
    if (!play_gifs || (!tile.moving && tile.film.empty()))
        return {};
    if (!tile.film.empty())
        return tile.film;
    const float k = std::min(1.0f, 400.0f / std::max({w, h, 1.0f})); // each frame is decoded as it plays: not larger than it needs to be
    return sized(tile.url, w * k, h * k) + "&animated=true";
}

Size picture_tiles(const Page &page, const std::vector<Tile> &tiles, DrawList *list, float x, float y)
{
    const float k = page.k, most_w = std::min(kPictureW * k, page.width), most_h = kPictureH * k, radius = 8.0f * k;
    if (tiles.empty())
        return {};
    if (tiles.size() == 1)
    {
        const Tile &t = tiles[0];
        const Size s = fitted(static_cast<float>(t.w) * k, static_cast<float>(t.h) * k, most_w, most_h);
        if (list != nullptr)
        {
            const Rect r{x, y, s.w, s.h};
            const bool moves = picture(page, *list, sized(t.url, s.w, s.h), r, radius, t.art, t.badge == "SPOILER", film_url(t, s.w, s.h));
            if (!t.badge.empty() && !(moves && t.badge == "GIF")) // it is plain to see
                badge(page, *list, t.badge, r);
        }
        return s;
    }
    // Rows of two or three; ten pictures are 1 + 3 + 3 + 3. Three: one large, two at its side.
    const float gap = 4.0f * k, w = most_w;
    const int n = static_cast<int>(std::min<std::size_t>(tiles.size(), 10));
    const auto tile = [&](int i, const Rect &r)
    {
        if (list == nullptr)
            return;
        const Tile &t = tiles[static_cast<std::size_t>(i)];
        const bool moves = picture(page, *list, sized(t.url, r.w, r.h), {x + r.x, y + r.y, r.w, r.h}, 4.0f * k, t.art, t.badge == "SPOILER", film_url(t, r.w, r.h));
        if (!t.badge.empty() && !(moves && t.badge == "GIF"))
            badge(page, *list, t.badge, {x + r.x, y + r.y, r.w, r.h});
    };
    if (n == 3)
    {
        const float side = (w - gap) / 3.0f, big = w - gap - side, h = side * 2.0f + gap;
        tile(0, {0, 0, big, h});
        tile(1, {big + gap, 0, side, side});
        tile(2, {big + gap, side + gap, side, side});
        return {w, h};
    }
    static constexpr int kRows[11][4] = {{}, {}, {2}, {}, {2, 2}, {2, 3}, {3, 3}, {1, 3, 3}, {2, 3, 3}, {3, 3, 3}, {1, 3, 3, 3}};
    float top = 0.0f;
    int i = 0;
    for (const int across : kRows[n])
    {
        if (across == 0)
            break;
        const float cell = (w - gap * static_cast<float>(across - 1)) / static_cast<float>(across), h = across == 1 ? cell * 0.55f : across == 2 && n == 4 ? cell * 0.75f : cell;
        for (int c = 0; c < across; ++c)
            tile(i++, {(cell + gap) * static_cast<float>(c), top, cell, h});
        top += h + gap;
    }
    return {w, top - gap};
}

Size embed_card(const Page &page, const Embed &e, DrawList *list, float x, float y)
{
    const float k = page.k;
    const Ink &ink = page.ink;
    std::vector<Tile> tiles;
    for (const discord::EmbedPicture &p : e.pictures)
        tiles.push_back({p.url, p.w, p.h, e.kind == Embed::Kind::gif || p.moving ? "GIF" : e.kind == Embed::Kind::video ? ">" : "", 0, p.moving, p.film});
    if ((e.kind == Embed::Kind::picture || e.kind == Embed::Kind::gif) && !tiles.empty())
        return picture_tiles(page, tiles, list, x, y);

    const bool small = !e.thumbnail.url.empty();
    const Size thumb = small ? fitted(static_cast<float>(e.thumbnail.w) * k, static_cast<float>(e.thumbnail.h) * k, 80.0f * k, 80.0f * k) : Size{};
    const float card = std::min((tiles.empty() ? kWidest : kWithPicture) * k, page.width);
    const float inner = card - (kBar + kLeft + kRightPad) * k, beside = small ? thumb.w + 16.0f * k : 0.0f, text_w = inner - beside;
    // Twice over the same steps: first how large it comes out, then the drawing over its ground.
    float widest = 0.0f;
    const auto pass = [&](DrawList *out) -> float
    {
        const float left = x + (kBar + kLeft) * k, top = y + kTop * k;
        float at = top;
        const auto seen = [&](float w) { widest = std::max(widest, w); };
        if (!e.provider.empty())
        {
            at += 8.0f * k;
            seen(line(page, out, ink.fonts.regular, e.provider, left, at, 12.0f * k, 16.0f * k, text_w, Color::rgb(0xdbdee1)) + beside);
            at += 16.0f * k;
        }
        if (!e.author.empty())
        {
            at += 8.0f * k;
            const float icon = e.author_icon.empty() ? 0.0f : 32.0f * k, h = e.author_icon.empty() ? 18.0f * k : 24.0f * k;
            if (out != nullptr && icon > 0.0f)
                picture(page, *out, sized(e.author_icon, 24.0f * k, 24.0f * k), {left, at, 24.0f * k, 24.0f * k}, 12.0f * k);
            seen(icon + line(page, out, ink.fonts.semibold, e.author, left + icon, at, 14.0f * k, h, text_w - icon, kText) + beside);
            at += h;
        }
        const auto rich = [&](const std::shared_ptr<const discord::Rich> &r, float dx, float width, const TextLook &look)
        {
            const std::shared_ptr<const Laid> laid = lay_out(ink, *r, width, look, page.now_ms, page.utc_offset_minutes);
            if (out != nullptr)
                draw_rich(*out, ink, *laid, left + dx, at, page.reveal);
            return Size{laid->w, laid->h};
        };
        if (e.title)
        {
            at += 8.0f * k;
            const Size s = rich(e.title, 0.0f, text_w, {16.0f * k, 22.0f * k, k, e.title_link ? Color::rgb(0x00a8fc) : kText, true, true});
            seen(s.w + beside), at += s.h;
        }
        const TextLook body{14.0f * k, 18.0f * k, k, Color::rgb(0xdbdee1), false, true}, name{14.0f * k, 18.0f * k, k, kText, true, true};
        if (e.text)
        {
            at += 8.0f * k;
            const Size s = rich(e.text, 0.0f, text_w, body);
            seen(s.w + beside), at += s.h;
        }
        if (!e.fields.empty())
        {
            // Twelve columns: a field across all of them, or two or three side by side.
            at += 8.0f * k;
            for (std::size_t i = 0; i < e.fields.size();)
            {
                std::size_t n = 1;
                if (e.fields[i].beside)
                    while (n < 3 && i + n < e.fields.size() && e.fields[i + n].beside)
                        ++n;
                const float gap = 8.0f * k, w = (text_w - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
                const float row = at;
                float tallest = 0.0f;
                for (std::size_t c = 0; c < n; ++c)
                {
                    const Embed::Field &f = e.fields[i + c];
                    const float dx = (w + gap) * static_cast<float>(c);
                    at = row;
                    float used = 0.0f;
                    if (f.name)
                    {
                        const Size s = rich(f.name, dx, w, name);
                        used = s.w, at += s.h + 2.0f * k;
                    }
                    if (f.value)
                    {
                        const Size s = rich(f.value, dx, w, body);
                        used = std::max(used, s.w), at += s.h;
                    }
                    seen((n > 1 ? static_cast<float>(c) * (w + gap) : 0.0f) + (n > 1 ? w : used) + beside);
                    tallest = std::max(tallest, at - row);
                }
                at = row + tallest;
                i += n;
                if (i < e.fields.size())
                    at += gap;
            }
        }
        if (small)
        {
            if (out != nullptr)
                picture(page, *out, sized(e.thumbnail.url, thumb.w, thumb.h), {x + widest + (kBar + kLeft) * k - thumb.w, top + 8.0f * k, thumb.w, thumb.h}, 4.0f * k);
            at = std::max(at, top + 8.0f * k + thumb.h);
        }
        if (!tiles.empty())
        {
            const bool alone = at == top;
            at += (alone ? 8.0f : 16.0f) * k;
            Page in = page;
            in.width = inner;
            const Size s = picture_tiles(in, tiles, out, left, at);
            seen(s.w), at += s.h;
        }
        if (!e.footer.empty() || e.time_ms != 0)
        {
            at += 8.0f * k;
            const float icon = e.footer_icon.empty() ? 0.0f : 28.0f * k, h = e.footer_icon.empty() ? 16.0f * k : 20.0f * k;
            if (out != nullptr && icon > 0.0f)
                picture(page, *out, sized(e.footer_icon, 20.0f * k, 20.0f * k), {left, at, 20.0f * k, 20.0f * k}, 10.0f * k);
            const std::string when = e.time_ms == 0 ? std::string() : discord::time_text(e.time_ms / 1000, 'd', page.now_ms, page.utc_offset_minutes) + " " + discord::time_text(e.time_ms / 1000, 't', page.now_ms, page.utc_offset_minutes);
            const std::string text = e.footer + (!e.footer.empty() && !when.empty() ? " \xE2\x80\xA2 " : "") + when;
            seen(icon + line(page, out, ink.fonts.regular, text, left + icon, at, 12.0f * k, h, inner - icon, Color::rgb(0xdbdee1)));
            at += h;
        }
        return at + kBottom * k - y;
    };
    const float h = pass(nullptr), w = std::min(card, widest + (kBar + kLeft + kRightPad) * k);
    if (list != nullptr)
    {
        // The coloured bar is the card's left border: the ground starts at its right.
        list->rounded_rect({x, y, w, h}, 4.0f * k, e.has_color ? Color::rgb(e.color) : kCardBar);
        list->rounded_rect({x + kBar * k, y, w - kBar * k, h}, 4.0f * k, kCard);
        list->rounded_rect({x + kBar * k, y, 6.0f * k, h}, 0.0f, kCard); // straight along the bar
        pass(list);
    }
    return {w, h};
}

Size invite_card(const Page &page, const discord::Snapshot &s, const discord::Invite &v, bool mine, DrawList *list, float x, float y)
{
    using State = discord::Invite::State;
    const float k = page.k, w = std::min(432.0f * k, page.width), pad = 16.0f * k;
    const bool refused = v.state == State::refused;
    const float h = pad + 16.0f * k + 12.0f * k + 50.0f * k + pad + (refused ? 26.0f * k : 0.0f);
    if (list == nullptr)
        return {w, h};
    const Ink &ink = page.ink;
    const bool gone = v.state == State::invalid, member = !v.guild_id.empty() && discord::find_guild(s, v.guild_id) != nullptr;
    list->rounded_rect({x, y, w, h}, 4.0f * k, kCard);
    line(page, list, ink.fonts.semibold,
         gone   ? (mine ? "YOU SENT AN INVITE, BUT…" : "YOU RECEIVED AN INVITE, BUT…")
         : mine ? "YOU SENT AN INVITE TO JOIN A SERVER"
                : "YOU'VE BEEN INVITED TO JOIN A SERVER",
         x + pad, y + pad, 12.0f * k, 16.0f * k, w - 2.0f * pad, kDim);
    const float top = y + pad + 28.0f * k, icon = 50.0f * k, text_x = x + pad + icon + 16.0f * k;
    const Rect r{x + pad, top, icon, icon};
    if (!v.icon_url.empty())
        picture(page, *list, v.icon_url, r, 15.0f * k);
    else
    {
        list->rounded_rect(r, 15.0f * k, kGround);
        if (!gone && v.state != State::loading)
            ui::text(*list, ink.fonts.semibold, initial(v.name), r.cx(), r.cy() + 7.0f * k, 20.0f * k, kText, gfx::Align::center);
    }
    // Join, or what became of it.
    const char *label = v.state == State::joining ? "Joining…" : member ? "Joined" : "Join";
    const float label_w = ink.fonts.semibold.measure(label, 14.0f * k) + 40.0f * k;
    const bool button = !gone && v.state != State::loading;
    if (button)
    {
        const Rect b{x + w - pad - label_w, top + 5.0f * k, label_w, 40.0f * k};
        const Color green = Color::rgb(0x248046);
        if (member || v.state == State::joining)
            list->bordered_rect(b, 3.0f * k, Color::rgb(0, 0.0f), 1.0f * k, green);
        else
            list->rounded_rect(b, 3.0f * k, green);
        ui::text(*list, ink.fonts.semibold, label, b.cx(), b.cy() + 5.0f * k, 14.0f * k, kText, gfx::Align::center);
    }
    const float text_w = x + w - pad - (button ? label_w + 10.0f * k : 0.0f) - text_x;
    line(page, list, ink.fonts.semibold, gone ? "Invalid Invite" : v.state == State::loading ? "Looking it up…" : v.name, text_x, top + 6.0f * k, 16.0f * k, 20.0f * k, text_w,
         gone ? kDnd : kText);
    if (gone)
        line(page, list, ink.fonts.regular, "Ask for a new one.", text_x, top + 28.0f * k, 14.0f * k, 16.0f * k, text_w, kDim);
    else if (v.members > 0)
    {
        float at = text_x;
        for (const bool online : {true, false})
        {
            const std::string text = compact(online ? v.online : v.members) + (online ? " Online" : v.members == 1 ? " Member" : " Members");
            if (at + 12.0f * k > text_x + text_w)
                break;
            list->circle(at + 4.0f * k, top + 36.0f * k, 4.0f * k, online ? Color::rgb(0x23a55a) : Color::rgb(0x80848e));
            at += 12.0f * k + line(page, list, ink.fonts.semibold, text, at + 12.0f * k, top + 28.0f * k, 14.0f * k, 16.0f * k, text_x + text_w - at - 12.0f * k, kDim) + 8.0f * k;
        }
    }
    if (refused)
        line(page, list, ink.fonts.regular, v.why, x + pad, top + icon + 10.0f * k, 13.0f * k, 18.0f * k, w - 2.0f * pad, kDnd);
    return {w, h};
}

} // namespace screens
