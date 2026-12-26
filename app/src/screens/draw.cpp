// ps5-discord - Drawing pieces every screen shares.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/draw.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <cstdint>
#include <vector>
#include <unordered_map>
#include <cctype>
#include <cstdio>

#include "discord/emoji.hpp"
#include "screens/style.hpp"

namespace screens
{

namespace
{

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;

// Flat stand-ins while (or if) Discord has no picture: deep, distinct hues.
const Color kArtFallback[] = {
    Color::rgb(0x8a3f54), Color::rgb(0x283c8a), Color::rgb(0x3d5a5c), Color::rgb(0x8a4a6e),
    Color::rgb(0x23463a), Color::rgb(0x1f2f66), Color::rgb(0x4d2f7a), Color::rgb(0x7a3d6a),
    Color::rgb(0x5a4a2a), Color::rgb(0x2f5a73), Color::rgb(0x6a3a3a), Color::rgb(0x3a5a3a),
};

Color fallback(discord::ArtIndex art)
{
    constexpr int n = sizeof kArtFallback / sizeof kArtFallback[0];
    return kArtFallback[((art % n) + n) % n];
}


} // namespace

void chevron(DrawList &list, float x, float cy, Color c)
{
    list.line(x - 6.0f, cy - 10.0f, x + 4.0f, cy, 3.0f, c);
    list.line(x + 4.0f, cy, x - 6.0f, cy + 10.0f, 3.0f, c);
}

void focus_outline(DrawList &list, const Rect &r, float radius, float strength, const motion::Scrolled &scroll)
{
    if (strength <= 0.01f)
        return;
    const motion::Outline o = motion::outline(r, radius, strength, scroll);
    // Outline only: the focused card keeps its own colours. A wider, faint
    // ring outside it gives the soft edge a glow would, without tinting the card.
    list.bordered_rect(o.at.inset(-5.0f), o.radius + 5.0f, Color::rgb(0, 0.0f), 6.0f,
                       kCoral.with_alpha((0.22f + 0.3f * motion::pressing()) * o.strength));
    list.bordered_rect(o.at, o.radius, Color::rgb(0, 0.0f), kFocusWidth, kCoral.with_alpha(o.strength));
}

std::string fit_url(const std::string &url, float w, float h)
{
    const auto whole = [](float v) { return std::to_string(std::clamp(static_cast<int>(std::ceil(v - 0.01f)), 1, 1920)); };
    return url.empty() ? url : url + "#fit=" + whole(w) + "x" + whole(h);
}

hui::app::ArtSet::Remote picture_of(const Ink &ink, const std::string &url, bool moves, float w, float h)
{
    if (url.empty() || !ink.art.remote)
        return {};
    // Discord marks the animated ones in their name: ".../a_<hash>.webp?size=128".
    if (moves && play_gifs && url.find("/a_") != std::string::npos && url.find(".webp?size=") != std::string::npos)
        if (const hui::app::ArtSet::Remote film = ink.art.remote(url + "&animated=true"); film.texture != 0)
            return film;
    return ink.art.remote(fit_url(url, w, h));
}

void art_circle(DrawList &list, const Ink &ink, discord::ArtIndex art, const std::string &letter, float cx,
                float cy, float radius, const std::string &url, bool moves, float steady)
{
    const Rect r{cx - radius, cy - radius, radius * 2, radius * 2};
    const float ask = (steady > 0.0f ? steady : radius) * 2.0f;
    if (!url.empty() && ink.art.remote)
        if (const std::uint32_t tex = picture_of(ink, url, moves, ask, ask).texture)
        {
            const float in = motion::shown(motion::key("picture", {}, tex));
            if (in < 1.0f) // it has just come: over what stood for it
                art_circle(list, ink, art, letter, cx, cy, radius);
            list.image(tex, r, gfx::kFullUv, Color::rgb(0xffffff, in), radius);
            return;
        }
    list.rounded_rect(r, radius, fallback(art));
    const float size = radius * 1.05f;
    ui::text(list, ink.fonts.semibold, letter, cx, cy + size * 0.36f, size, kText, gfx::Align::center);
}

// The first letter, whole: "É" is two bytes.
std::string initial(const std::string &name)
{
    if (name.empty())
        return "?";
    const unsigned char c = static_cast<unsigned char>(name[0]);
    if (c < 0x80)
        return std::string(1, static_cast<char>(std::toupper(c)));
    return name.substr(0, c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4);
}

void avatar(DrawList &list, const Ink &ink, const discord::User &user, float cx, float cy, float radius,
            bool show_status, float steady)
{
    const bool in_voice = !user.voice_room.empty();
    if (in_voice)
        list.ring(cx, cy, radius + 5.0f, 4.0f, kOnline);
    // The large faces move: a profile, a call, the header of a chat. In lists they would only distract.
    art_circle(list, ink, user.art, initial(user.name), cx, cy, radius, user.avatar_url, radius >= 50.0f, steady);
    if (!show_status)
        return;

    // Badge at 45 degrees on the lower right, cut out of the avatar by a ring of ground.
    const float br = std::max(9.0f, radius * 0.26f);
    const float bx = cx + radius * 0.72f;
    const float by = cy + radius * 0.72f;
    if (user.speaking)
    {
        list.circle(bx, by, br + 4.0f, kGround);
        list.circle(bx, by, br, kCoral);
        speaking_bars(list, bx, by, br * 1.0f, kCountInk);
        return;
    }
    Color dot = kFaint;
    switch (user.presence)
    {
    case discord::Presence::online:
        dot = kOnline;
        break;
    case discord::Presence::idle:
        dot = kIdle;
        break;
    case discord::Presence::dnd:
        dot = kDnd;
        break;
    case discord::Presence::offline:
        break;
    }
    const float r = br * 0.62f;
    list.circle(bx, by, r + 4.0f, kGround);
    list.circle(bx, by, r, dot);
    if (user.presence == discord::Presence::idle) // a moon bite tells idle apart without colour
        list.circle(bx - r * 0.45f, by - r * 0.45f, r * 0.62f, kGround);
}

void scene(DrawList &list, const Ink &ink, discord::ArtIndex art, const Rect &r, float radius, const std::string &url)
{
    hui::app::ArtSet::Remote real;
    if (!url.empty() && ink.art.remote)
    {
        // A server's picture comes in the size of a card; its own page has room for a larger one.
        const std::size_t small = r.w > 700.0f ? url.rfind("?size=600") : std::string::npos;
        real = ink.art.remote(fit_url(small == std::string::npos ? url : url.substr(0, small) + "?size=1024", r.w, r.h));
    }
    const float in = real.texture ? motion::shown(motion::key("picture", {}, real.texture), 0.28f) : 0.0f;
    if (in < 1.0f)
        list.gradient_rect(r, radius, fallback(art), fallback(art + 3));
    if (real.texture)
    {
        // Crop the picture to the card's aspect, centred.
        const float aspect = r.w / r.h;
        const float art_aspect = real.h > 0 ? static_cast<float>(real.w) / static_cast<float>(real.h) : aspect;
        Rect uv = gfx::kFullUv;
        if (aspect > art_aspect)
        {
            uv.h = art_aspect / aspect;
            uv.y = (1.0f - uv.h) * 0.5f;
        }
        else
        {
            uv.w = aspect / art_aspect;
            uv.x = (1.0f - uv.w) * 0.5f;
        }
        list.image(real.texture, r, uv, Color::rgb(0xffffff, in), radius);
    }
}

// The left side is darkened for the text, and the bottom for the avatars. A picture from the network comes
// with that already in it (Client, "&room"), so that it is only copied when the card moves.
void room_scene(DrawList &list, const Ink &ink, discord::ArtIndex art, const Rect &r, float radius, const std::string &url)
{
    const hui::app::ArtSet::Remote real = !url.empty() && ink.art.remote ? ink.art.remote(fit_url(url, r.w, r.h) + "&room") : hui::app::ArtSet::Remote{};
    const float in = real.texture ? motion::shown(motion::key("picture", {}, real.texture), 0.28f) : 0.0f;
    if (in < 1.0f)
    {
        scene(list, ink, art, r, radius);
        const Color dark = Color::rgb(discord::kRoomShade), none = dark.with_alpha(0.0f);
        list.gradient_rect_h({r.x, r.y, r.w * discord::kRoomLeft, r.h}, radius, dark.with_alpha(discord::kRoomLeftDark), none);
        list.gradient_rect({r.x, r.y + r.h * 0.5f, r.w, r.h * 0.5f}, radius, none, dark.with_alpha(discord::kRoomLowDark));
    }
    if (real.texture)
        list.image(real.texture, r, gfx::kFullUv, Color::rgb(0xffffff, in), radius);
}

void speaking_bars(DrawList &list, float cx, float cy, float height, Color color)
{
    const float heights[] = {0.45f, 0.85f, 1.0f, 0.65f};
    const float w = height * 0.13f;
    const float gap = height * 0.12f;
    const float total = 4 * w + 3 * gap;
    float x = cx - total * 0.5f;
    for (float h : heights)
    {
        const float bh = height * h;
        list.rounded_rect({x, cy - bh * 0.5f, w, bh}, w * 0.5f, color);
        x += w + gap;
    }
}

void speaking_ring(DrawList &list, motion::Key who, bool speaking, float cx, float cy, float r, float width)
{
    // In steps that the eye does not tell apart: people begin and stop all the time, and each step is a frame to draw.
    const float on = std::round(6.0f * motion::to(who, speaking ? 1.0f : 0.0f, speaking ? 34.0f : 24.0f)) / 6.0f;
    if (on > 0.0f)
        list.ring(cx, cy, r - (1.0f - on) * width * 1.4f, width, kCoral.with_alpha(on));
}

float count_badge_width(const Ink &ink, int count, float height)
{
    return std::max(height, ink.fonts.semibold.measure(count_text(count), height * 0.62f) + height * 0.6f);
}

void empty_note(DrawList &list, const Ink &ink, const Rect &r, const std::string &title, const std::string &body)
{
    list.rounded_rect(r, kCardRadius, kRaised);
    const float top = r.cy() - 14.0f;
    hui::ui::text(list, ink.fonts.semibold, title, r.x + 48.0f, top, 34.0f, kText);
    hui::ui::text(list, ink.fonts.regular, body, r.x + 48.0f, top + 46.0f, kBodySize, kDim);
}

float count_badge(DrawList &list, const Ink &ink, int count, float right, float cy, float height, motion::Key hop)
{
    const std::string text = count_text(count);
    const float size = height * 0.62f;
    const float w = count_badge_width(ink, count, height);
    const float up = hop ? motion::bump(hop, count) : 0.0f;
    list.push_transform(1.0f + 0.28f * up, right - w * 0.5f, cy, 0.0f, 0.0f);
    list.rounded_rect({right - w, cy - height * 0.5f, w, height}, height * 0.5f, kCoral);
    hui::ui::text(list, ink.fonts.semibold, text, right - w * 0.5f, cy + size * 0.36f, size, kCountInk,
                  hui::gfx::Align::center);
    list.pop_transform();
    return w;
}

std::string ago(std::int64_t now_ms, std::int64_t then_ms)
{
    if (then_ms <= 0) // never: a DM nobody has written in
        return {};
    const std::int64_t minutes = std::max<std::int64_t>(0, (now_ms - then_ms) / 60000);
    char out[24];
    if (minutes < 1)
        return "now";
    if (minutes < 60)
        std::snprintf(out, sizeof out, "%lldm ago", static_cast<long long>(minutes));
    else if (minutes < 24 * 60)
        std::snprintf(out, sizeof out, "%lldh ago", static_cast<long long>(minutes / 60));
    else
        std::snprintf(out, sizeof out, "%lldd ago", static_cast<long long>(minutes / (24 * 60)));
    return out;
}

std::string status_line(const discord::User &u)
{
    if (!u.voice_room.empty())
        return "In voice";
    if (!u.activity.empty())
        return u.activity;
    switch (u.presence)
    {
    case discord::Presence::idle:
        return "Away";
    case discord::Presence::dnd:
        return "Do not disturb";
    case discord::Presence::offline:
        return "Offline";
    default:
        return "Online";
    }
}

// Cuts text to max_width with an ellipsis.
std::string fit(const hui::ui::FontRef &font, const std::string &text, float size, float max_width)
{
    // Called for every row every frame: remembered, and found by halving rather
    // than trimming a letter at a time (that measured long mentions hundreds of times).
    static std::unordered_map<std::string, std::string> memo;
    std::string key = std::to_string(reinterpret_cast<std::uintptr_t>(font.font)) + '|' +
                      std::to_string(static_cast<int>(size * 4)) + '|' + std::to_string(static_cast<int>(max_width)) +
                      '|' + text;
    if (const auto found = memo.find(key); found != memo.end())
        return found->second;
    if (memo.size() > 4096) // shortcut: dropped wholesale; an LRU if it churns
        memo.clear();
    std::string out;
    if (font.measure(text, size) <= max_width)
        out = text;
    else
    {
        std::vector<std::size_t> cuts; // ends of whole UTF-8 letters
        for (std::size_t i = 1; i <= text.size(); ++i)
            if (i == text.size() || (static_cast<unsigned char>(text[i]) & 0xc0) != 0x80)
                cuts.push_back(i);
        std::size_t lo = 0, hi = cuts.size(); // letters kept: lo fits, hi does not
        while (hi - lo > 1)
        {
            const std::size_t mid = (lo + hi) / 2;
            if (font.measure(text.substr(0, cuts[mid - 1]) + "…", size) <= max_width)
                lo = mid;
            else
                hi = mid;
        }
        out = (lo == 0 ? std::string() : text.substr(0, cuts[lo - 1])) + "…";
    }
    return memo.emplace(std::move(key), std::move(out)).first->second;
}

void row_label(DrawList &list, const Ink &ink, float baseline, const std::string &text, const std::string &count,
           bool count_hot)
{
    float x = style::kMargin;
    x += ui::text(list, ink.fonts.semibold, text, x, baseline, kLabelSize, kDim);
    if (count.empty())
        return;
    x += ui::text(list, ink.fonts.semibold, " · ", x, baseline, kLabelSize, kFaint);
    ui::text(list, ink.fonts.semibold, count, x, baseline, kLabelSize, count_hot ? kCoral : kDim);
}


void mic_off(DrawList &list, float cx, float cy, float s, Color c)
{
    mic(list, cx, cy, s, c);
    list.line(cx - s * 0.42f, cy - s * 0.5f, cx + s * 0.42f, cy + s * 0.42f, s * 0.08f, c);
}

float moving_text(DrawList &list, const hui::ui::FontRef &font, const std::string &text, float x, float baseline, float size, Color c,
                  float room, motion::Key k)
{
    const float full = font.measure(text, size);
    if (full <= room)
    {
        hui::ui::text(list, font, text, x, baseline, size, c);
        return full;
    }
    const Rect place{x, baseline - size * 1.2f, room, size * 1.7f};
    const float over = std::ceil(full - room), at = motion::sweep(k, over), fade = 18.0f;
    list.push_clip(place);
    hui::ui::text(list, font, text, x - at, baseline, size, c);
    list.pop_clip();
    if (at > 0.0f) // it goes on there
        list.gradient_rect_h({place.x, place.y, fade, place.h}, 0.0f, kRaised, kRaised.with_alpha(0.0f));
    if (at < over)
        list.gradient_rect_h({place.x + room - fade, place.y, fade, place.h}, 0.0f, kRaised.with_alpha(0.0f), kRaised);
    return room;
}

namespace
{
// The call's words, with the room's name apart: it alone can be long.
struct CallWords
{
    std::string before, name, after;
    float around = 0.0f, room = 0.0f; // width of the words around the name, and of the name's place
    float width() const { return around + room; }
};
CallWords call_words(const Ink &ink, const discord::Voice &voice, const std::string &more, float most)
{
    CallWords w;
    const std::string all = voice_status(voice);
    const std::size_t at = voice.room_name.empty() ? std::string::npos : all.find(voice.room_name);
    if (at == std::string::npos)
        w.before = all;
    else
        w.before = all.substr(0, at), w.name = voice.room_name, w.after = all.substr(at + w.name.size());
    w.after += more;
    w.around = ink.fonts.regular.measure(w.before, 24.0f) + ink.fonts.regular.measure(w.after, 24.0f);
    w.room = std::min(std::ceil(ink.fonts.regular.measure(w.name, 24.0f)), std::max(80.0f, most - w.around));
    return w;
}
void draw_words(DrawList &list, const Ink &ink, const CallWords &w, float x, float baseline)
{
    x += hui::ui::text(list, ink.fonts.regular, w.before, x, baseline, 24.0f, kText);
    if (!w.name.empty())
        moving_text(list, ink.fonts.regular, w.name, x, baseline, 24.0f, kText, w.room, motion::key("call-name", w.name));
    hui::ui::text(list, ink.fonts.regular, w.after, x + w.room, baseline, 24.0f, kText);
}
} // namespace

// "Joining Raid Night…", "In Raid Night · 12", "Voice lost": what the voice pill and dock say.
std::string voice_status(const discord::Voice &voice)
{
    const std::string room = voice.room_name.empty() ? std::string("voice") : voice.room_name;
    switch (voice.state)
    {
    case discord::VoiceState::joining:
        return "Joining " + room + "…";
    case discord::VoiceState::connecting:
        return "Connecting…";
    case discord::VoiceState::securing:
        return "Securing…";
    case discord::VoiceState::connected:
        if (voice.guild_id.empty()) // a DM call
            return "Call with " + room;
        return "In " + room + " · " + std::to_string(voice.member_count);
    case discord::VoiceState::error:
        return "Voice lost";
    case discord::VoiceState::idle:
        break;
    }
    return {};
}

// The state's dot: coral while live, red when it failed, dim while it is still coming up.
Color voice_dot(const discord::Voice &voice)
{
    if (voice.state == discord::VoiceState::error)
        return kDnd;
    return voice.state == discord::VoiceState::connected ? kCoral : kDim;
}

float voice_pill(DrawList &list, const Ink &ink, const discord::Voice &voice, float y, float h, float left)
{
    if (!voice.active())
        return 0.0f;
    const float right = 1920.0f - style::kMargin;
    const bool muted = (voice.muted || voice.system_mute) && voice.state == discord::VoiceState::connected;
    const float beside = muted ? 120.0f : 84.0f; // the dot and the microphone
    const CallWords words = call_words(ink, voice, muted ? " · muted" : "", std::min(560.0f, right - left - beside));
    const float w = words.width() + beside;
    const Rect pill{right - w, y, w, h};
    list.rounded_rect(pill, pill.h * 0.5f, kRaised);
    list.circle(pill.x + 36.0f, pill.cy(), 9.0f, voice_dot(voice));
    draw_words(list, ink, words, pill.x + 60.0f, pill.cy() + 9.0f);
    if (muted)
        mic_off(list, right - 38.0f, pill.cy(), 30.0f, kDim);
    return w;
}

void headphones(DrawList &list, float cx, float cy, Color c)
{
    list.line(cx - 14.0f, cy + 2.0f, cx - 14.0f, cy - 6.0f, 4.0f, c);
    list.line(cx - 14.0f, cy - 6.0f, cx - 6.0f, cy - 15.0f, 4.0f, c);
    list.line(cx - 6.0f, cy - 15.0f, cx + 6.0f, cy - 15.0f, 4.0f, c);
    list.line(cx + 6.0f, cy - 15.0f, cx + 14.0f, cy - 6.0f, 4.0f, c);
    list.line(cx + 14.0f, cy - 6.0f, cx + 14.0f, cy + 2.0f, 4.0f, c);
    list.rounded_rect({cx - 19.0f, cy, 10.0f, 17.0f}, 4.0f, c);
    list.rounded_rect({cx + 9.0f, cy, 10.0f, 17.0f}, 4.0f, c);
}

float overlay_pill(DrawList &list, const Ink &ink, const discord::Snapshot &s, float right, float y, float h)
{
    if (!s.prefs.overlay || s.overlay_state != "stopped")
        return 0.0f;
    const char *text = "Overlay not loaded";
    const float w = ink.fonts.regular.measure(text, 22.0f) + 64.0f;
    const Rect pill{right - w, y, w, h};
    list.rounded_rect(pill, h * 0.5f, kRaised);
    // Two layers, as Settings' Overlay icon, dim: off.
    const float cx = pill.x + 32.0f, cy = pill.cy();
    list.rounded_rect({cx - 11.0f, cy - 3.0f, 18.0f, 14.0f}, 4.0f, kDim);
    list.rounded_rect({cx - 5.0f, cy - 11.0f, 18.0f, 14.0f}, 4.0f, kRaised);
    list.rounded_rect({cx - 3.0f, cy - 9.0f, 14.0f, 10.0f}, 3.0f, kDim);
    hui::ui::text(list, ink.fonts.regular, text, pill.x + 52.0f, cy + 8.0f, 22.0f, kDim);
    return w;
}

void headset_badge(DrawList &list, const Ink &ink, const discord::Bluetooth &bt, float right, float y, float h,
                   float open, float t)
{
    bool paired = false;
    for (const discord::Bluetooth::Device &d : bt.devices)
        paired = paired || d.paired;
    if (!paired)
        return;
    const char *text = "Connecting headset…";
    const float full = h + 30.0f + ink.fonts.regular.measure(text, 24.0f);
    const float w = h + (full - h) * open;
    const Rect pill{right - w, y, w, h};
    const float cx = pill.x + h * 0.5f, cy = pill.cy();
    const bool connected = !bt.name.empty();
    list.rounded_rect(pill, h * 0.5f, kRaised);
    headphones(list, cx, cy - 1.0f, connected ? kText : kFaint);
    if (connected)
        list.circle(cx + 16.0f, cy + 16.0f, 7.0f, kOnline);
    if (bt.state == "connecting") // a spinner around the icon
        list.arc(cx, cy, h * 0.5f - 6.0f, 3.5f, t * 4.2f, 1.6f, kCoral);
    const float fade = std::clamp((open - 0.6f) / 0.4f, 0.0f, 1.0f); // the text once there is room
    if (fade > 0.0f)
    {
        list.push_opacity(fade);
        hui::ui::text(list, ink.fonts.regular, text, pill.x + h + 6.0f, cy + 9.0f, 24.0f, kText);
        list.pop_opacity();
    }
}

float voice_dock(DrawList &list, const Ink &ink, const discord::Snapshot &s, float y, float h, float right)
{
    const discord::Voice &voice = s.voice;
    if (!voice.active())
        return right;
    const CallWords words = call_words(ink, voice, "", 330.0f);
    const bool muted = (voice.muted || voice.system_mute) && voice.state == discord::VoiceState::connected;
    const auto seats = s.seats.find(voice.channel_id);
    const std::size_t people = seats == s.seats.end() ? 0 : seats->second.size();
    // Faces: up to four, overlapping; a "+N" chip for the rest.
    constexpr std::size_t kFaces = 4;
    constexpr float kFaceR = 20.0f, kFaceStep = 28.0f;
    const std::size_t shown = std::min(people, kFaces);
    const float faces_w = shown == 0 ? 0.0f : kFaceStep * static_cast<float>(shown - 1) + kFaceR * 2.0f + 16.0f;
    const float more_w = people > shown ? 64.0f : 0.0f;
    const float tw = words.width();
    const float icons_w = muted ? 44.0f : 0.0f;
    const float w = 60.0f + tw + faces_w + more_w + icons_w + 24.0f;
    const Rect dock{right - w, y, w, h};
    list.rounded_rect(dock, dock.h * 0.5f, kRaised);
    list.circle(dock.x + 36.0f, dock.cy(), 9.0f, voice_dot(voice));
    draw_words(list, ink, words, dock.x + 60.0f, dock.cy() + 9.0f);
    float x = dock.x + 60.0f + tw + 24.0f;
    if (seats != s.seats.end())
        for (std::size_t i = 0; i < shown; ++i)
        {
            const discord::User *u = discord::find_user(s, seats->second[i].user_id);
            if (!u)
                continue;
            const float cx = x + kFaceR;
            list.circle(cx, dock.cy(), kFaceR + 3.0f, kRaised);
            discord::User face = *u;
            face.voice_room.clear();
            avatar(list, ink, face, cx, dock.cy(), kFaceR, false);
            speaking_ring(list, motion::key("dock-ring", u->id), seats->second[i].speaking, cx, dock.cy(), kFaceR + 3.0f, 3.0f);
            x += kFaceStep;
        }
    if (more_w > 0.0f)
        hui::ui::text(list, ink.fonts.semibold, "+" + std::to_string(people - shown), x + 14.0f, dock.cy() + 8.0f,
                      21.0f, kDim);
    if (muted)
        mic_off(list, right - 38.0f, dock.cy(), 30.0f, kDim);
    return dock.x;
}

std::string compact(int n)
{
    char out[16];
    if (n >= 1000000)
        std::snprintf(out, sizeof out, "%.1fM", n / 1e6);
    else if (n >= 10000)
        std::snprintf(out, sizeof out, "%.1fK", n / 1e3);
    else
        std::snprintf(out, sizeof out, "%d", n);
    return out;
}

hui::ui::GlyphStyle hint_glyphs()
{
    hui::ui::GlyphStyle g = hui::ui::GlyphStyle::dark();
    g.body = Color::rgb(0x16181d, 0.9f);
    g.tinted_rims = true;
    return g;
}

std::string count_text(int count)
{
    return count > 99 ? std::string("99+") : std::to_string(count);
}

// A curve of the circle round (cx, cy) from angle a0 to a1 (radians, anticlockwise on screen).
static void curve(DrawList &list, float cx, float cy, float r, float a0, float a1, float thickness, Color c)
{
    // One shape: made of pieces, a see-through colour would show where they meet.
    constexpr float kAround = 6.2831853f;
    list.arc(cx, cy, r + thickness * 0.5f, thickness, std::fmod(kAround * 1.25f - a1, kAround), a1 - a0, c);
}

// Headphones: a band over the top and a cup each side; slashed when off.
void headphones(DrawList &list, float cx, float cy, float s, Color c, bool slash)
{
    curve(list, cx, cy + s * 0.05f, s * 0.42f, 0.0f, 3.14159f, s * 0.08f, c);
    list.rounded_rect({cx - s * 0.48f, cy + s * 0.02f, s * 0.18f, s * 0.36f}, s * 0.08f, c);
    list.rounded_rect({cx + s * 0.30f, cy + s * 0.02f, s * 0.18f, s * 0.36f}, s * 0.08f, c);
    if (slash)
        list.line(cx - s * 0.42f, cy - s * 0.5f, cx + s * 0.42f, cy + s * 0.42f, s * 0.08f, c);
}

// A microphone, the same shape mic_off slashes.
void mic(DrawList &list, float cx, float cy, float s, Color c)
{
    list.rounded_rect({cx - s * 0.18f, cy - s * 0.5f, s * 0.36f, s * 0.62f}, s * 0.18f, c);
    list.arc(cx, cy - s * 0.05f, s * 0.34f, s * 0.07f, 1.5708f, 3.14159f, c); // arc angles start at 12 o'clock: the U under the capsule
    list.line(cx, cy + s * 0.3f, cx, cy + s * 0.48f, s * 0.07f, c);
}

void speaker(DrawList &list, float cx, float cy, float s, Color c)
{
    const float t = s * 0.10f;
    list.rounded_rect({cx - s * 0.45f, cy - s * 0.14f, s * 0.18f, s * 0.28f}, t, c);
    list.line(cx - s * 0.28f, cy - s * 0.14f, cx, cy - s * 0.36f, t, c);
    list.line(cx, cy - s * 0.36f, cx, cy + s * 0.36f, t, c);
    list.line(cx, cy + s * 0.36f, cx - s * 0.28f, cy + s * 0.14f, t, c);
    curve(list, cx, cy, s * 0.24f, -0.8f, 0.8f, t, c);
    curve(list, cx, cy, s * 0.44f, -0.8f, 0.8f, t, c);
}

void broadcast(DrawList &list, float cx, float cy, float s, Color c)
{
    const float t = s * 0.10f;
    list.circle(cx, cy, s * 0.10f, c);
    for (float r : {s * 0.28f, s * 0.47f})
    {
        curve(list, cx, cy, r, -0.8f, 0.8f, t, c);
        curve(list, cx, cy, r, 3.14159f - 0.8f, 3.14159f + 0.8f, t, c);
    }
}

void shield(DrawList &list, float cx, float cy, float s, Color c)
{
    // Sloping shoulders and tapered sides meet at a pointed base.
    const float points[][2] = {{0, -0.46f}, {0.36f, -0.30f}, {0.30f, 0.12f},
                               {0.18f, 0.32f}, {0, 0.47f}, {-0.18f, 0.32f},
                               {-0.30f, 0.12f}, {-0.36f, -0.30f}, {0, -0.46f}};
    const float t = s * 0.10f;
    for (int i = 1; i < 9; ++i)
        list.line(cx + points[i - 1][0] * s, cy + points[i - 1][1] * s,
                  cx + points[i][0] * s, cy + points[i][1] * s, t, c);
    list.line(cx - s * 0.14f, cy, cx - s * 0.03f, cy + s * 0.11f, t, c);
    list.line(cx - s * 0.03f, cy + s * 0.11f, cx + s * 0.16f, cy - s * 0.12f, t, c);
}

// The handset: an arch with its two ends turned down.
void hang_up(DrawList &list, float cx, float cy, float s, Color c)
{
    curve(list, cx, cy + s * 0.12f, s * 0.42f, 0.0f, 3.14159f, s * 0.16f, c);
    list.rounded_rect({cx - s * 0.56f, cy + s * 0.04f, s * 0.22f, s * 0.2f}, s * 0.08f, c);
    list.rounded_rect({cx + s * 0.34f, cy + s * 0.04f, s * 0.22f, s * 0.2f}, s * 0.08f, c);
}

void mic_meter(DrawList &list, float x, float cy, float w, float level, bool muted)
{
    constexpr float kH = 10.0f;
    list.rounded_rect({x, cy - kH * 0.5f, w, kH}, kH * 0.5f, kRaisedHigh);
    if (!muted && level > 0.0f)
        list.rounded_rect({x, cy - kH * 0.5f, std::max(kH, w * std::sqrt(std::min(1.0f, level))), kH}, kH * 0.5f,
                          kOnline);
}

void emoji_picture(DrawList &list, const Ink &ink, const std::string &text, const std::string &id, const Rect &r, bool moves)
{
    const int at = id.empty() ? discord::emoji_index(text) : -1;
    if (at >= 0 && ink.art.emoji_cell)
    {
        if (const std::uint32_t cell = ink.art.emoji_cell(at); cell != 0)
            list.image(cell, r, gfx::kFullUv, Color::rgb(0xffffff), 0.0f);
        return;
    }
    if (at >= 0 && ink.art.emoji && ink.art.emoji_w > 0)
    {
        const float cw = static_cast<float>(discord::kEmojiCell) / ink.art.emoji_w;
        const float ch = static_cast<float>(discord::kEmojiCell) / ink.art.emoji_h;
        const Rect uv{(at % discord::kEmojiColumns) * cw, (at / discord::kEmojiColumns) * ch, cw, ch};
        list.image(ink.art.emoji, r, uv, Color::rgb(0xffffff), 0.0f);
        return;
    }
    const std::string url = !id.empty() ? "https://cdn.discordapp.com/emojis/" + id + (moves && play_gifs ? ".webp?size=48&animated=true" : ".webp?size=48")
                      : at >= 0 && ink.art.emoji_pending ? std::string()
                                                         : discord::twemoji_url(text);
    const hui::app::ArtSet::Remote pic = ink.art.remote && !url.empty() ? ink.art.remote(url) : hui::app::ArtSet::Remote{};
    if (!pic.texture)
    {
        list.rounded_rect(r, 6.0f, style::kRaisedHigh); // loading
        return;
    }
    const float aspect = pic.h > 0 ? static_cast<float>(pic.w) / pic.h : 1.0f;
    const float iw = aspect >= 1.0f ? r.w : r.w * aspect, ih = aspect >= 1.0f ? r.h / aspect : r.h;
    list.image(pic.texture, {r.x + (r.w - iw) * 0.5f, r.y + (r.h - ih) * 0.5f, iw, ih}, gfx::kFullUv,
               Color::rgb(0xffffff), 4.0f);
}

float draw_marked(DrawList &list, const Ink &ink, const hui::ui::FontRef &font, const std::string &line, float x,
                  float baseline, float size, Color color, const std::vector<discord::Emoji> &emojis,
                  std::size_t &next)
{
    // Text runs between the marks; each emoji is its picture in the slot the mark takes.
    namespace ui = hui::ui;
    const float slot = font.measure(discord::kEmojiMark, size);
    const float pic = slot * 0.96f; // in its slot, so emoji side by side do not touch
    float cx = x;
    std::size_t from = 0;
    while (true)
    {
        const std::size_t at = line.find(discord::kEmojiMark, from);
        const std::string run = line.substr(from, at == std::string::npos ? std::string::npos : at - from);
        if (!run.empty())
            cx += ui::text(list, font, run, cx, baseline, size, color);
        if (at == std::string::npos)
            break;
        const Rect box{cx + (slot - pic) * 0.5f, baseline - size * 0.82f - (pic - size) * 0.5f, pic, pic};
        if (next < emojis.size())
            emoji_picture(list, ink, emojis[next].name, emojis[next].id, box, emojis[next].animated);
        ++next;
        cx += slot;
        from = at + 3;
    }
    return cx - x;
}

void sticker_picture(DrawList &list, const Ink &ink, const discord::Sticker &sticker, const Rect &r)
{
    namespace ui = hui::ui;
    const hui::app::ArtSet::Remote pic =
        ink.art.remote ? ink.art.remote(discord::sticker_url(sticker)) : hui::app::ArtSet::Remote{};
    if (!pic.texture || pic.w <= 0 || pic.h <= 0)
    {
        list.rounded_rect(r, 18.0f, style::kRaisedHigh);
        ui::paragraph(list, ink.fonts.semibold, sticker.name, r.cx(), r.cy() + 8.0f, 22.0f, r.w - 28.0f, 28.0f,
                      style::kDim, 2, hui::gfx::Align::center);
        return;
    }
    // The frame for now, from the sheet (one frame for a still).
    const int rows = (pic.frames + pic.columns - 1) / pic.columns;
    int frame = 0;
    if (pic.frames > 1 && pic.fps > 0.0f)
    {
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        frame = static_cast<int>(t * pic.fps) % pic.frames;
    }
    const float cw = 1.0f / static_cast<float>(pic.columns), ch = 1.0f / static_cast<float>(rows);
    const Rect uv{(frame % pic.columns) * cw, (frame / pic.columns) * ch, cw, ch};
    const float fw = static_cast<float>(pic.w) / pic.columns, fh = static_cast<float>(pic.h) / rows;
    const float scale = std::min(r.w / fw, r.h / fh);
    list.image(pic.texture, {r.cx() - fw * scale * 0.5f, r.cy() - fh * scale * 0.5f, fw * scale, fh * scale}, uv,
               Color::rgb(0xffffff), 0.0f);
}

void confirm_card(DrawList &list, const Ink &ink, const std::string &title, const std::string &text,
                  const char *yes, const char *no, const char *west)
{
    namespace ui = hui::ui;
    const bool notice = no == nullptr;
    const Rect card = notice ? Rect{400.0f, 230.0f, 1120.0f, 620.0f} : Rect{560.0f, 340.0f, 800.0f, 400.0f};
    const motion::Pop in(list, motion::key("card", title), card, 0.78f);
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, style::kRaised);
    const float title_size = notice ? 44.0f : 50.0f;
    ui::text(list, ink.fonts.display, fit(ink.fonts.display, title, title_size, card.w - 112.0f),
             card.x + 56.0f, card.y + 92.0f, title_size, style::kText);
    ui::paragraph(list, ink.fonts.regular, text, card.x + 58.0f, card.y + 150.0f, 26.0f, card.w - 116.0f, 36.0f,
                  style::kDim, notice ? 10 : 4, hui::gfx::Align::left);
    const ui::Hint hints[] = {{ui::Button::cross, yes}, {ui::Button::circle, no}, {ui::Button::square, west}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 44.0f;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, notice ? 1 : west ? 3 : 2, card.x + card.w - 48.0f, true, layout);
}

void spinner(DrawList &list, float cx, float cy, float r, float t)
{
    list.ring(cx, cy, r, 7.0f, style::kRaisedHigh);
    if (!hui::tween::kMotion)
    {
        list.arc(cx, cy, r, 7.0f, t * 4.2f, 1.6f, style::kCoral);
        return;
    }
    // The arc stretches and pulls itself in while it goes round.
    hui::tween::busy = true;
    const float turn = t / 1.35f, whole = std::floor(turn), part = turn - whole;
    const float head = hui::tween::cubic_in_out(part / 0.62f), tail = hui::tween::cubic_in_out((part - 0.38f) / 0.62f);
    constexpr float kAround = 6.2831853f, kShort = 0.5f, kLong = 4.0f;
    list.arc(cx, cy, r, 7.0f, std::fmod(whole * kLong + tail * kLong + t * 1.9f, kAround), kShort + (head - tail) * kLong, style::kCoral);
}

void busy_card(DrawList &list, const Ink &ink, const std::string &title, const std::string &note, const char *back,
               float t)
{
    namespace ui = hui::ui;
    const Rect card{560.0f, 380.0f, 800.0f, 320.0f};
    const motion::Pop in(list, motion::key("busy card", note.empty() ? "wait" : "failed"), card, 0.78f);
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, style::kRaised);
    if (note.empty())
    {
        spinner(list, card.cx(), card.y + 110.0f, 40.0f, t);
        ui::text(list, ink.fonts.display, fit(ink.fonts.display, title, 44.0f, card.w - 112.0f), card.cx(),
                 card.y + 222.0f, 44.0f, style::kText, hui::gfx::Align::center);
    }
    else
    {
        ui::text(list, ink.fonts.display, fit(ink.fonts.display, title, 50.0f, card.w - 112.0f), card.x + 56.0f,
                 card.y + 92.0f, 50.0f, style::kText);
        ui::paragraph(list, ink.fonts.regular, note, card.x + 58.0f, card.y + 150.0f, 26.0f, card.w - 116.0f, 36.0f,
                      style::kDim, 3, hui::gfx::Align::left);
    }
    if (!back)
        return;
    const ui::Hint hints[] = {{ui::Button::circle, back}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 44.0f;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, 1, card.x + card.w - 48.0f, true, layout);
}

} // namespace screens
