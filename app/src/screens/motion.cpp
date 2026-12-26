// ps5-discord - Motion: one small set of movements that every screen shares.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/motion.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace screens::motion
{

namespace
{
namespace tween = hui::tween;
using tween::Spring;

struct Item
{
    Spring spring;
    double value = 0.0;
    float pulse = 0.0f, age = 0.0f, real = 0.0f; // age: in steps of a frame; real: what the clock says
    unsigned seen = 0;
};
std::unordered_map<Key, Item> items;
std::unordered_map<Key, float> pictures; // shown(): seconds, for as long as the app runs

unsigned frame = 1;
float passed = 0.0f, dt = 0.0f, whole = 0.0f; // since the last frame drawn; of this one, and before it was cut

struct Ring
{
    Spring left, right, top, bottom, radius, strength;
    Scrolled scroll;
};
std::vector<Ring> rings;
std::size_t ring = 0; // the next one of this frame
float dent = 0.0f;

Way opening = Way::none;
float open_for = 10.0f;

// The item, moved on by this frame's time once; *fresh: it was not there in the last one.
Item &item(Key k, bool *fresh)
{
    Item &i = items[k];
    *fresh = i.seen + 1 < frame;
    if (*fresh)
        i = Item{};
    else if (i.seen != frame)
        i.age += dt, i.real += whole;
    return i;
}

// An edge of the outline: the one in front hurries, the one behind follows. Over a long way the
// two stay closer, or the outline would cover half the screen.
void edges(Spring &low, Spring &high, float to_low, float to_high)
{
    low.target = to_low, high.target = to_high;
    const float way = (to_low + to_high - low.value - high.value) * 0.5f;
    const float behind = 19.0f + 9.0f * tween::clamp01((std::fabs(way) - 150.0f) / 600.0f);
    constexpr float kFront = 33.0f;
    low.update(dt, way > 0.5f ? behind : kFront);
    high.update(dt, way < -0.5f ? behind : kFront);
}
} // namespace

void pass(float seconds)
{
    passed += seconds;
    open_for += seconds;
}

void begin()
{
    ++frame;
    whole = passed;
    dt = std::min(passed, 0.05f); // after a long rest the first frame is one step, not a jump
    passed = 0.0f;
    rings.resize(ring); // those that the last frame did not draw are over
    ring = 0;
    dent = !tween::kMotion || dent < 0.01f ? 0.0f : dent * std::exp(-11.0f * dt);
    if (dent > 0.0f)
        tween::busy = true;
    if (items.size() > 600)
        std::erase_if(items, [](const auto &i) { return i.second.seen + 1 < frame; });
}

void forget()
{
    items.clear();
    pictures.clear();
}

float to(Key k, float target, float omega, float from)
{
    bool fresh;
    Item &i = item(k, &fresh);
    if (fresh)
        i.spring.snap(std::isnan(from) ? target : from);
    i.spring.target = target;
    if (i.seen != frame)
        i.spring.update(dt, omega);
    i.seen = frame;
    return i.spring.value;
}

Rect to(Key k, const Rect &t, float omega)
{
    return {to(k, t.x, omega), to(k + 1, t.y, omega), to(k + 2, t.w, omega), to(k + 3, t.h, omega)};
}

Color to(Key k, Color t, float omega)
{
    return {to(k, t.r, omega), to(k + 1, t.g, omega), to(k + 2, t.b, omega), to(k + 3, t.a, omega)};
}

float bump(Key k, double value, float rate)
{
    bool fresh;
    Item &i = item(k, &fresh);
    if (!fresh && i.seen != frame)
        i.pulse = i.pulse < 0.01f ? 0.0f : i.pulse * std::exp(-rate * dt);
    if (!fresh && value != i.value && tween::kMotion)
        i.pulse = 1.0f;
    if (i.pulse > 0.0f)
        tween::busy = true;
    i.value = value;
    i.seen = frame;
    return i.pulse;
}

float since(Key k, float seconds)
{
    bool fresh;
    Item &i = item(k, &fresh);
    i.seen = frame;
    if (!tween::kMotion || i.age >= seconds)
        return 1.0f;
    tween::busy = true;
    return i.age / seconds;
}

float shown(Key k, float seconds)
{
    if (!tween::kMotion)
        return 1.0f;
    const auto [at, first] = pictures.try_emplace(k, 0.0f);
    if (first || at->second >= seconds)
        return first ? (tween::busy = true, 0.0f) : 1.0f;
    at->second += dt;
    tween::busy = true;
    return tween::clamp01(at->second / seconds);
}

float sweep(Key k, float length)
{
    bool fresh;
    Item &i = item(k, &fresh);
    i.seen = frame;
    if (length <= 0.0f)
        return 0.0f;
    constexpr float kRest = 2.0f, kSpeed = 60.0f, kStep = 1.0f / 30.0f;
    const float go = length / kSpeed, half = kRest + go;
    const float round = std::fmod(i.real, 2.0f * half), t = round < half ? round : round - half;
    const float at = std::round(std::max(0.0f, t - kRest) * kSpeed);
    tween::wake_in(t < kRest ? kRest - t : kStep);
    return std::min(round < half ? at : length - at, length);
}

// ---- the focus

void refocus()
{
    rings.clear();
}

void press()
{
    dent = tween::kMotion ? 1.0f : 0.0f;
}

float pressing()
{
    return dent;
}

Outline outline(const Rect &r, float radius, float strength, const Scrolled &scroll)
{
    const float x0 = r.x + scroll.x, y0 = r.y + scroll.y; // a place in the list, wherever it scrolls to
    const bool fresh = ring >= rings.size();
    if (fresh)
        rings.emplace_back();
    Ring &g = rings[ring++];
    if (!fresh && g.scroll.by != scroll.by) // from one list into another: the same place on the screen
    {
        const float dx = scroll.x - g.scroll.x, dy = scroll.y - g.scroll.y;
        g.left.value += dx, g.right.value += dx, g.top.value += dy, g.bottom.value += dy;
    }
    g.scroll = scroll;
    if (fresh)
    {
        // It comes up a little larger and closes around the element.
        constexpr float kWide = 14.0f;
        g.left.snap(x0 - kWide), g.right.snap(x0 + r.w + kWide);
        g.top.snap(y0 - kWide), g.bottom.snap(y0 + r.h + kWide);
        g.radius.snap(radius);
        g.strength.snap(0.0f);
    }
    edges(g.left, g.right, x0, x0 + r.w);
    edges(g.top, g.bottom, y0, y0 + r.h);
    g.radius.target = radius;
    g.radius.update(dt, 26.0f);
    g.strength.target = strength;
    g.strength.update(dt, 24.0f);
    const float in = 3.5f * dent;
    Outline o;
    o.at = Rect{g.left.value - scroll.x, g.top.value - scroll.y, std::max(8.0f, g.right.value - g.left.value),
                std::max(8.0f, g.bottom.value - g.top.value)}
               .inset(in);
    o.radius = std::max(0.0f, std::min({g.radius.value, o.at.w * 0.5f, o.at.h * 0.5f}));
    o.strength = g.strength.value;
    return o;
}

// ---- how a screen opens

void open(Way w)
{
    opening = w;
    open_for = 0.0f;
}
Way way()
{
    return opening;
}
float opened()
{
    return open_for;
}

void Moved::set(float opacity, float scale, float ox, float oy, float dx, float dy)
{
    list_.push_opacity(tween::clamp01(opacity));
    list_.push_transform(scale, ox, oy, dx, dy);
    set_ = true;
}
Moved::~Moved()
{
    if (!set_)
        return;
    list_.pop_transform();
    list_.pop_opacity();
}

Screen::Screen(DrawList &list) : Moved(list)
{
    constexpr float kSeconds = 0.42f;
    if (!tween::kMotion || opening == Way::none || open_for >= kSeconds)
        return;
    tween::busy = true;
    const float t = open_for / kSeconds, in = tween::cubic_out(t); // not faster: the screen that leaves covers the start
    const float far = opening == Way::forward ? 86.0f : opening == Way::back ? -86.0f : 0.0f;
    const float up = opening == Way::rise ? 70.0f : 0.0f;
    set(tween::smoothstep(open_for / 0.16f), opening == Way::rise ? 0.97f + 0.03f * in : 1.0f, 960.0f, 540.0f, far * (1.0f - in),
        up * (1.0f - in));
}

Enter::Enter(DrawList &list, int order, float since, float dx, float dy) : Moved(list)
{
    constexpr float kStep = 0.018f, kSeconds = 0.32f;
    const float t = (since < 0.0f ? (opening == Way::none ? 10.0f : open_for) : since) - static_cast<float>(std::min(order, 14)) * kStep;
    if (!tween::kMotion || t >= kSeconds)
        return;
    tween::busy = true;
    const float in = tween::cubic_out(t / kSeconds);
    set(tween::smoothstep(t / 0.2f), 1.0f, 0.0f, 0.0f, dx * (1.0f - in), dy * (1.0f - in));
}

Lift::Lift(DrawList &list, Key k, const Rect &r, float radius, bool focused) : Moved(list)
{
    // By two pixels: each step is the whole card and its shadow drawn again, and in a tenth of a second nobody counts them.
    const float up = 2.0f * std::round(0.5f * kRise * to(k, focused ? 1.0f : 0.0f, focused ? 22.0f : 16.0f) * (1.0f - 0.45f * (focused ? dent : 0.0f)));
    if (up <= 0.0f)
        return;
    set(1.0f, 1.0f, 0.0f, 0.0f, 0.0f, -up);
    list.shadow({r.x + 6.0f, r.y + 14.0f, r.w - 12.0f, r.h - 6.0f}, radius, 30.0f, Color::rgb(0, 0.42f * up / kRise));
}

Rect lifted(const Rect &r)
{
    return {r.x, r.y - kRise, r.w, r.h};
}

Pop::Pop(DrawList &list, Key k, const Rect &card, float scrim) : Moved(list)
{
    const float t = since(k, 0.3f);
    if (scrim > 0.0f)
        list.rounded_rect({0, 0, 1920, 1080}, 0.0f, Color::rgb(0x0d0e12, scrim * tween::cubic_out(t / 0.6f)));
    if (t >= 1.0f)
        return;
    set(tween::cubic_out(t / 0.45f), 0.92f + 0.08f * tween::back_out(t), card.cx(), card.cy(), 0.0f, 16.0f * (1.0f - tween::quint_out(t)));
}

Slide::Slide(DrawList &list, Key k, float dx, float dy, float omega, bool fades) : Moved(list)
{
    const float left = to(k, 0.0f, omega, 1.0f);
    if (left > 0.001f)
        set(fades ? 1.0f - left * left : 1.0f, 1.0f, 0.0f, 0.0f, dx * left, dy * left);
}

} // namespace screens::motion
