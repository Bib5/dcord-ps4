// ps5-discord - Drawing pieces every screen shares: avatars, scenes, chips,
// badges, the focus outline and relative times.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app/concept.hpp"
#include "discord/model.hpp"
#include "gfx/draw_list.hpp"
#include "screens/motion.hpp"
#include "ui/fonts.hpp"
#include "ui/glyphs.hpp"

namespace screens
{

using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;

void chevron(DrawList &list, float x, float cy, Color c);

// What the drawing pieces need from the app.
struct Ink
{
    const hui::ui::Fonts &fonts;
    const hui::app::ArtSet &art;
};

// The coral outline around the focused element; strength 0..1 fades it. It glides there from where
// it was (motion.hpp); scroll: the list it is in, if that one scrolls.
void focus_outline(DrawList &list, const Rect &r, float radius, float strength, const motion::Scrolled &scroll = {});

// The same among things drawn one after another: kept until all of them are there, as on its way from
// one to the next it would pass under those that come later.
struct LateOutline
{
    Rect r{};
    float radius = 0.0f, strength = 0.0f;
    motion::Scrolled scroll{};
    void draw(DrawList &list) const
    {
        if (strength > 0.0f)
            focus_outline(list, r, radius, strength, scroll);
    }
};

// A round avatar: the user's art (placeholder scene) with their initial, a
// green ring while they are in voice, and a status badge at the lower right
// (speaking bars, playing, idle, online dot).
// steady: the radius to ask the network for the picture at, when radius itself moves. A picture is cut to
// the size it is drawn at, so a radius that grows would ask for a new picture at every step of the way, and
// until each one came the initial would show in its place.
void avatar(DrawList &list, const Ink &ink, const discord::User &user, float cx, float cy, float radius,
            bool show_status = true, float steady = 0.0f);

// Settings, Appearance: GIFs, and animated avatars and banners. Off: only their first picture.
inline bool play_gifs = true;
// An avatar, icon or banner by its address; moves: the animated one, when it has one, once it is here.
// w, h: where it is shown, which it fills.
hui::app::ArtSet::Remote picture_of(const Ink &ink, const std::string &url, bool moves, float w, float h);
// The address of the picture cut and made small for a place of this size: it is kept only as large as it is
// drawn, and drawn without scaling it every time.
std::string fit_url(const std::string &url, float w, float h);

// The letter that stands for a name without a picture.
std::string initial(const std::string &name);

// The same circle for something that is not a user (a server icon).
// url: the real picture (avatar, server icon) when it has loaded; art and letter until then.
void art_circle(DrawList &list, const Ink &ink, discord::ArtIndex art, const std::string &letter, float cx,
                float cy, float radius, const std::string &url = {}, bool moves = false, float steady = 0.0f);

// A wide placeholder scene filling r (rooms, server banners).
// url: a real picture (server banner, attached image) shown once loaded, cropped to fill.
void scene(DrawList &list, const Ink &ink, discord::ArtIndex art, const Rect &r, float radius,
           const std::string &url = {});
// The same for a live room: darker where its name and its people go.
void room_scene(DrawList &list, const Ink &ink, discord::ArtIndex art, const Rect &r, float radius, const std::string &url);

// Three or more rounded bars: someone is talking.
void speaking_bars(DrawList &list, float cx, float cy, float height, Color color);
// The ring around someone who talks, r from their centre: it opens and closes with their voice.
void speaking_ring(DrawList &list, motion::Key who, bool speaking, float cx, float cy, float r, float width);

// A coral count pill ("7", "99+") whose right edge is at right; returns its width.
// With a name (hop) it hops when the number changes.
float count_badge(DrawList &list, const Ink &ink, int count, float right, float cy, float height = 34.0f, motion::Key hop = 0);
// The width count_badge will take, for laying out around it.
float count_badge_width(const Ink &ink, int count, float height = 34.0f);
// A raised card saying why a row or page is empty.
void empty_note(DrawList &list, const Ink &ink, const Rect &r, const std::string &title, const std::string &body);

// "now", "4m ago", "2h ago", "3d ago".
std::string ago(std::int64_t now_ms, std::int64_t then_ms);

// Cuts text to max_width with an ellipsis, on whole UTF-8 letters.
std::string fit(const hui::ui::FontRef &font, const std::string &text, float size, float max_width);

// "In voice", the activity, "Away", "Do not disturb" or "Online".
std::string status_line(const discord::User &user);

// A row heading at the left margin: "Friends online · 48"; count_hot paints the count coral.
void row_label(DrawList &list, const Ink &ink, float baseline, const std::string &text, const std::string &count,
               bool count_hot = false);

// Our own mic as a bar: the level of the last grain (square root, so quiet speech shows).
// Empty while muted.
void mic_meter(DrawList &list, float x, float cy, float w, float level, bool muted);

// A crossed-out microphone centred on (cx, cy), s across.
void mic_off(DrawList &list, float cx, float cy, float s, Color c);
// The call's controls in line: a microphone (mic_off slashes the same shape), headphones
// (slashed when deafened) and the hang-up handset; s is the icon's size, centred on (cx, cy).
void mic(DrawList &list, float cx, float cy, float s, Color c);
void speaker(DrawList &list, float cx, float cy, float s, Color c);
void broadcast(DrawList &list, float cx, float cy, float s, Color c);
void shield(DrawList &list, float cx, float cy, float s, Color c);
void headphones(DrawList &list, float cx, float cy, float s, Color c, bool slash);
void hang_up(DrawList &list, float cx, float cy, float s, Color c);

// Text on kRaised in no more than `room`: a longer one moves through it (motion::sweep). Returns the width it takes.
float moving_text(DrawList &list, const hui::ui::FontRef &font, const std::string &text, float x, float baseline, float size, Color c,
                  float room, motion::Key k);
// "In Raid Night · 12", "Call with Theo", "Connecting…": the call in a few words.
std::string voice_status(const discord::Voice &voice);
// The pill at the top right of every screen while in voice: room, count, muted. It starts right of `left`; the name of
// the room, which can be long, moves through what is left for it.
// Returns its width, 0 when not in voice.
float voice_pill(DrawList &list, const Ink &ink, const discord::Voice &voice, float y, float h, float left);
// The paired Bluetooth headset, its right edge at right: a round badge (lit with a green dot
// when connected, grey when not) that widens into "Connecting headset…" (open 0..1).
void headset_badge(DrawList &list, const Ink &ink, const discord::Bluetooth &bt, float right, float y, float h,
                   float open, float t);
// Headphones, about 40 px across.
void headphones(DrawList &list, float cx, float cy, Color c);
// The same on a chat or server page: the room's faces too. Nothing while idle.
float voice_dock(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, float y, float h, float right); // its left edge

// 213515 -> "213.5K": member counts of big servers.
std::string compact(int n);

// Controller glyphs for hint rows: each face button ringed in its own colour.
hui::ui::GlyphStyle hint_glyphs();

// An emoji in r: a server's (id) from Discord, a Unicode one (text) from the baked
// atlas or else Twemoji over the network; a quiet square while it loads.
void emoji_picture(DrawList &list, const Ink &ink, const std::string &text, const std::string &id, const Rect &r, bool moves = false);

// A line holding kEmojiMark slots, each drawn as the next of emojis (from next on);
// returns the width.
float draw_marked(DrawList &list, const Ink &ink, const hui::ui::FontRef &font, const std::string &line, float x,
                  float baseline, float size, Color color, const std::vector<discord::Emoji> &emojis,
                  std::size_t &next);

// A sticker in r, playing when it is animated; its name on a quiet card while it loads
// (or where it cannot be shown).
void sticker_picture(DrawList &list, const Ink &ink, const discord::Sticker &sticker, const Rect &r);

// A yes-or-no question over a dimmed screen: Cross does it (yes is its label), Circle cancels.
// NULL no makes a taller notice with one Cross action; the caller blocks Back input.
// west: a third choice, on Square.
void confirm_card(DrawList &list, const Ink &ink, const std::string &title, const std::string &text,
                  const char *yes, const char *no = "Cancel", const char *west = nullptr);
// Home's top right, left of the headset badge: the in-game overlay is on in Settings but
// not loaded (it loads once per home screen start). Returns its width, 0 when not shown.
float overlay_pill(DrawList &list, const Ink &ink, const discord::Snapshot &s, float right, float y, float h);

// A coral arc going round a quiet ring: something is under way (t: seconds, for the turn).
void spinner(DrawList &list, float cx, float cy, float r, float t);
// A card over a dimmed screen while something finishes: a spinner and title ("Joining Raid
// Night"); with a note instead, it failed and says why. back labels Circle (null: no hint).
void busy_card(DrawList &list, const Ink &ink, const std::string &title, const std::string &note, const char *back,
               float t);

// Up to 99, then "99+".
std::string count_text(int count);

} // namespace screens
