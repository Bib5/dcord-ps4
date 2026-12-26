// ps5-discord - Motion: one small set of movements that every screen shares.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The screens draw themselves from scratch each frame and remember nothing of it, so what moves is
// remembered here, by name: ask for a value every frame, and it glides to where it should be. What a
// frame did not ask for is forgotten, and starts anew the next time.
//
//   focus    one outline that glides, stretching towards where it goes; a press dents it
//   Lift     a card that rises while it has the focus
//   Enter    the parts of a screen that has just opened arrive one after another
//   Pop      a dialog that opens over the screen
//   to()     any number, place or colour: a switch, a bar, a chip, a face that moves over
//   bump()   something that hops when its number changes
//   shown()  a picture that has just arrived fades in
//
// With Settings, Animations off (tween::kMotion) all of it is at its end from the first frame. What
// is still on its way says so (tween::busy): the app draws 60 frames a second only while that lasts.

#pragma once

#include "core/tween.hpp"
#include "gfx/draw_list.hpp"

#include <cmath>
#include <cstdint>
#include <string_view>

namespace screens::motion
{

using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;

// The name of something that moves: what it is, and which one.
using Key = std::uint64_t;
constexpr Key key(std::string_view what, std::string_view which = {}, Key more = 0)
{
    Key h = 1469598103934665603ull ^ more * 0x9e3779b97f4a7c15ull;
    for (const std::string_view part : {what, std::string_view("\0", 1), which})
        for (const char c : part)
            h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    return h;
}
constexpr Key key(std::string_view what, int which)
{
    return key(what, {}, static_cast<Key>(which) + 1);
}

// How fast a spring answers (rad/s): it is there after about 5 / omega seconds.
inline constexpr float kSoft = 13.0f, kUsual = 20.0f, kQuick = 30.0f;

void pass(float dt); // time went by (update)
void begin();        // a frame starts (draw)
void forget();       // another account: nothing carries over

// Where `target` is on its way to be. The first time it is there already, or comes from `from`.
float to(Key k, float target, float omega = kUsual, float from = NAN);
Rect to(Key k, const Rect &target, float omega = kUsual);
Color to(Key k, Color target, float omega = kUsual);
// 1 when `value` has just changed, then down to 0.
float bump(Key k, double value, float rate = 7.0f);
// 0..1 over `seconds` since this was first drawn; remembered after it leaves the screen too.
float shown(Key k, float seconds = 0.2f);
// 0..1 over `seconds` since this came up; starts anew when it had been away for a frame.
float since(Key k, float seconds);

// How far a text that is `length` too long for its place has moved: to its end and back, with a rest at both. It is
// how the rest is read, so it goes with the animations off too, at 30 frames a second and none while it rests.
float sweep(Key k, float length);

// ---- the focus
// The outline around the focused element: where it is drawn now, on its way to r. The calls of a
// frame are told apart by their order, so the outline of a menu does not come from the one under it.
struct Outline
{
    Rect at;
    float radius = 0.0f, strength = 1.0f;
};
// What the element scrolls with, so that the outline stays on it while the list moves under it.
struct Scrolled
{
    Key by = 0; // which list; 0: none
    float x = 0.0f, y = 0.0f;
};
Outline outline(const Rect &r, float radius, float strength, const Scrolled &scroll = {});
void refocus();   // another page: it closes around its element there, rather than crossing the screen
void press();     // a button was pressed on it
float pressing(); // 1 right after, then down to 0

// ---- how a screen opens
enum class Way
{
    none,
    forward, // deeper: from the right
    back,    // out again: from the left
    rise,    // over what was there: from below
    still,   // in place: a fade
};
void open(Way way);
Way way();
float opened(); // seconds since

// Everything drawn while one of these is in scope moves together.
class Moved
{
  public:
    ~Moved();
    Moved(const Moved &) = delete;
    Moved &operator=(const Moved &) = delete;

  protected:
    explicit Moved(DrawList &list) : list_(list) {}
    void set(float opacity, float scale, float ox, float oy, float dx, float dy);
    DrawList &list_;
    bool set_ = false;
};

// The whole screen, right after open().
class Screen : public Moved
{
  public:
    explicit Screen(DrawList &list);
};
// Part number `order` of what the screen shows: each a moment after the one before. since: seconds
// since this part of the screen changed (a tab), when that is not the screen's own opening.
class Enter : public Moved
{
  public:
    Enter(DrawList &list, int order, float since = -1.0f, float dx = 0.0f, float dy = 22.0f);
};
inline constexpr float kRise = 6.0f; // pixels, whole ones: what is in the card is moved, not drawn again in another size
class Lift : public Moved
{
  public:
    Lift(DrawList &list, Key k, const Rect &r, float radius, bool focused);
};
// Where the outline of a card that has risen goes.
Rect lifted(const Rect &r);
// A dialog with its dimmed ground (scrim: how dark, 0 for none).
class Pop : public Moved
{
  public:
    Pop(DrawList &list, Key k, const Rect &card, float scrim = 0.0f);
};
// A sheet that slides in from (dx, dy) away; it fades in too, unless it starts beyond the screen's edge.
class Slide : public Moved
{
  public:
    Slide(DrawList &list, Key k, float dx, float dy, float omega = 22.0f, bool fades = true);
};

} // namespace screens::motion
