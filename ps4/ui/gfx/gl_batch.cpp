// SPDX-License-Identifier: GPL-3.0-or-later
// dcord's shapes drawn on the CPU, one piece of the screen at a time. The formulas are those of the
// shaders in app/src/gfx/gl_batch.cpp. Only the edges are computed per pixel: the inside of a shape has
// a single colour on each row, and letters are drawn once and then copied.
#include "gfx/gl_batch.hpp"

#include "gfx/simd.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

// Letters sit at quarters of a pixel, as in browsers: the same mask serves everywhere.
#ifndef HUI_GLYPH_STEPS
#define HUI_GLYPH_STEPS 4
#endif

namespace hui::gfx
{

namespace
{

struct Vec2
{
    float x, y;
};
struct Tone
{
    float r, g, b, a;
};

float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
float length(float x, float y) { return std::sqrt(x * x + y * y); }
int to8(float v) { return static_cast<int>(clamp01(v) * 255.0f + 0.5f); }
std::uint32_t to256(float v) { return static_cast<std::uint32_t>(clamp01(v) * 256.0f + 0.5f); }

std::uint32_t pack(float r, float g, float b)
{
    return 0xff000000u | static_cast<std::uint32_t>(to8(b) << 16 | to8(g) << 8 | to8(r));
}
void put(std::uint32_t *dst, const Tone &t)
{
    if (const std::uint32_t alpha = to256(t.a); alpha > 0)
        *dst = simd::blend(*dst, pack(t.r, t.g, t.b), alpha);
}

float round_box(float x, float y, Vec2 b, float r)
{
    const float qx = std::fabs(x) - b.x + r, qy = std::fabs(y) - b.y + r;
    return length(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

float triangle_distance(Vec2 p, Vec2 a, Vec2 b, Vec2 c)
{
    const Vec2 v[3] = {a, b, c};
    const float ex0 = b.x - a.x, ey0 = b.y - a.y, ex2 = a.x - c.x, ey2 = a.y - c.y;
    const float s = ex0 * ey2 - ey0 * ex2 < 0.0f ? -1.0f : 1.0f;
    float dx = 1e30f, dy = 1e30f;
    for (int i = 0; i < 3; ++i)
    {
        const Vec2 e{v[(i + 1) % 3].x - v[i].x, v[(i + 1) % 3].y - v[i].y};
        const Vec2 w{p.x - v[i].x, p.y - v[i].y};
        const float t = clamp01((w.x * e.x + w.y * e.y) / std::max(e.x * e.x + e.y * e.y, 1e-9f));
        const float qx = w.x - e.x * t, qy = w.y - e.y * t;
        dx = std::min(dx, qx * qx + qy * qy);
        dy = std::min(dy, s * (w.x * e.y - w.y * e.x));
    }
    return -std::sqrt(dx) * (dy < 0.0f ? -1.0f : dy > 0.0f ? 1.0f : 0.0f);
}

float star_distance(Vec2 p, float r, float rf)
{
    constexpr float kx = 0.809016994375f, ky = -0.587785252292f;
    p.x = std::fabs(p.x);
    float d = 2.0f * std::max(kx * p.x + ky * p.y, 0.0f);
    p = {p.x - d * kx, p.y - d * ky};
    d = 2.0f * std::max(-kx * p.x + ky * p.y, 0.0f);
    p = {p.x + d * kx, p.y - d * ky};
    p.x = std::fabs(p.x);
    p.y -= r;
    const float bx = rf * -ky, by = rf * kx - 1.0f;
    const float h = std::clamp((p.x * bx + p.y * by) / (bx * bx + by * by), 0.0f, r);
    const float side = p.y * bx - p.x * by;
    return length(p.x - bx * h, p.y - by * h) * (side < 0.0f ? -1.0f : side > 0.0f ? 1.0f : 0.0f);
}

// Bilinear, with stretched edges (GL_LINEAR, CLAMP_TO_EDGE): between a and a + 1, f of 256.
void axis(float u, int size, int *a, std::uint32_t *f)
{
    const float t = std::clamp(u * static_cast<float>(size) - 0.5f, 0.0f, static_cast<float>(size - 1));
    *a = static_cast<int>(t);
    *f = static_cast<std::uint32_t>((t - static_cast<float>(*a)) * 256.0f);
}

int kind_of(const Instance &s) { return static_cast<int>(s.params[3] + 0.5f); }

std::uint32_t *row_of(const Surface &out, int y) { return out.pixels + static_cast<std::ptrdiff_t>(y) * out.stride; }

// A shape, with everything about it computed only once.
class Painter
{
  public:
    Painter(const Item &item, const Viewport &v) : item_(item), s_(*item.shape), v_(v)
    {
        const Instance &s = s_;
        shape_ = kind_of(s);
        px_ = 1.0f / v.scale;
        half_ = {s.rect[2] * 0.5f, s.rect[3] * 0.5f};
        centre_ = {s.rect[0] + half_.x, s.rect[1] + half_.y};
        const bool exact = shape_ == 1 || shape_ == 3;
        pad_ = exact ? 0.0f : s.params[2] + px_;
        turned_ = (shape_ == 0 || shape_ == 2 || shape_ == 5) && s.extra[0] != 0.0f;
        cos_ = turned_ ? std::cos(s.extra[0]) : 1.0f;
        sin_ = turned_ ? std::sin(s.extra[0]) : 0.0f;
        radius_ = std::min(s.params[0], std::min(half_.x, half_.y));
        line_ = s.params[1];
        soft_ = std::max(s.params[2], 1e-4f);
        sideways_ = shape_ == 0 && s.extra[1] > 0.5f;
        if (shape_ == 7)
        {
            const float half_sweep = 0.5f * s.extra[0], mid = s.params[0] + half_sweep;
            arc_mid_ = {std::sin(mid), std::cos(mid)};
            arc_end_ = {std::sin(half_sweep), std::cos(half_sweep)};
        }
        if (item.corners != nullptr && item.corners->at[0] != nullptr && anchors(at_))
            tables_ = item.corners;
    }

    // Which tables a shape's corners have (gfx::Corner), and where they go. false: none.
    struct Anchors
    {
        int kind;                      // 0: filled, 1: an outline, 2: a shadow
        float radius, other;           // in pixels; the outline's width, or how soft the shadow is
        float first[4];                // from the centres to the first pixel to the left, to the right, above and below
        int left, right, above, below; // those pixels
        float inset() const { return std::max(other + (kind == 2 ? 0.0f : 1.5f) - radius, 0.0f); } // how much further inside than its centre the corner begins
    };
    bool anchors(Anchors &a) const
    {
        if (turned_ || sideways_ || (shape_ != 0 && shape_ != 2 && (shape_ != 3 || s_.params[0] <= 0.0f)))
            return false;
        const auto fine = [](float v) { return std::round(v * 64.0f) * (1.0f / 64.0f); };
        a.kind = shape_ == 2 ? 2 : shape_ == 0 && line_ > 0.0f ? 1 : 0;
        a.radius = fine(radius_ * v_.scale), a.other = a.kind == 0 ? 0.0f : fine((a.kind == 2 ? soft_ : line_) * v_.scale);
        if (a.kind == 1 && (s_.color_top[3] > 0.0f || s_.color_bottom[3] > 0.0f || std::memcmp(s_.color_top, s_.border_color, 3 * sizeof(float)) != 0))
            return false;
        const float deep = a.radius + a.inset(), wide = half_.x * v_.scale, high = half_.y * v_.scale;
        if (deep > 160.0f || std::min(wide, high) < deep - 0.01f || (a.kind == 2 && a.other < 1.0f))
            return false;
        const float x = centre_.x * v_.scale + v_.offset_x, y = centre_.y * v_.scale + v_.offset_y;
        const float x0 = fine(x - wide + deep) - 0.5f, x1 = fine(x + wide - deep) - 0.5f, y0 = fine(y - high + deep) - 0.5f, y1 = fine(y + high - deep) - 0.5f;
        a.left = static_cast<int>(std::ceil(x0)) - 1, a.right = std::max(static_cast<int>(std::floor(x1)), a.left) + 1;
        a.above = static_cast<int>(std::ceil(y0)) - 1, a.below = std::max(static_cast<int>(std::floor(y1)), a.above) + 1;
        a.first[0] = x0 - static_cast<float>(a.left), a.first[1] = static_cast<float>(a.right) - x1;
        a.first[2] = y0 - static_cast<float>(a.above), a.first[3] = static_cast<float>(a.below) - y1;
        return true;
    }

    // The pixels whose centres fall inside the shape's rectangle.
    Box bounds() const
    {
        float w = half_.x + pad_, h = half_.y + pad_;
        if (turned_)
        {
            const float c = std::fabs(cos_), sn = std::fabs(sin_), tw = c * w + sn * h;
            h = sn * w + c * h;
            w = tw;
        }
        const auto pixel = [](float virt, float scale, float offset)
        { return static_cast<int>(std::ceil(std::clamp(virt * scale + offset - 0.5f, -1e6f, 1e6f))); };
        return {pixel(centre_.x - w, v_.scale, v_.offset_x), pixel(centre_.y - h, v_.scale, v_.offset_y),
                pixel(centre_.x + w, v_.scale, v_.offset_x), pixel(centre_.y + h, v_.scale, v_.offset_y)};
    }

    GlBatch::Effect effect(const Box &b) const
    {
        constexpr float kSolid = 1.0f - 0.5f / 256.0f;
        const float top = s_.color_top[3], bottom = s_.color_bottom[3];
        if (shape_ == 0 && !turned_)
        {
            if (line_ > 0.0f && top <= 0.0f && bottom <= 0.0f)
                return inside(b, line_ + px_) ? GlBatch::Effect::none : GlBatch::Effect::some;
            // Half a pixel inside its edge a pixel is covered whole: also those at the edges of the screen.
            if (top >= kSolid && bottom >= kSolid && inside(b, line_ > 0.0f ? line_ + px_ : 0.499f * px_))
                return GlBatch::Effect::hides;
        }
        if (shape_ == 3 && item_.texture->opaque && top >= kSolid && bottom >= kSolid &&
            (s_.params[0] <= 0.0f || inside(b, px_)))
            return GlBatch::Effect::hides;
        return GlBatch::Effect::some;
    }

    void paint(const Surface &out, const Box &b) const
    {
        if (shape_ == 1)
            glyph(out, b);
        else if (shape_ == 3)
            image(out, b);
        else if ((shape_ == 0 || shape_ == 2) && !turned_)
            effect(b) == GlBatch::Effect::hides ? solid(out, b) : tables_ != nullptr ? rows(out, b) : box(out, b);
        else
            for (int y = b.y0; y < b.y1; ++y)
            {
                float fill[4];
                fill_at(down(local_y(y)), fill);
                for (int x = b.x0; x < b.x1; ++x)
                    put(row_of(out, y) + x, tone(local_x(x), local_y(y), fill));
            }
    }

    // A black shadow. over: the card that throws it, drawn next.
    void shadow(const Surface &out, const Box &b, const Painter *over) const
    {
        const std::uint32_t strength = to256(s_.color_top[3]);
        const Box card = over != nullptr ? intersect(b, over->item_.box) : Box{};
        Reach s{};
        for (int y = b.y0; y < b.y1; ++y)
        {
            if (y == b.y0 || !straight(y) || !straight(y - 1))
                s = reach(y, b);
            if (s.lo >= s.hi)
                continue;
            std::uint32_t *const row = row_of(out, y);
            const auto part = [&](int from, int to)
            {
                const int a = std::min(s.a, to), c = std::max(s.b, from), b0 = std::max(s.a, from), b1 = std::min(s.b, to);
                if (from < a)
                    simd::darken(row + from, a - from, s.left + from, strength);
                if (b0 < b1)
                    simd::blend_span(row + b0, b1 - b0, 0xff000000u, (s.middle * strength + 128u) >> 8);
                if (c < to)
                    simd::darken(row + c, to - c, s.right + c, strength);
            };
            int hide = s.hi, show = s.hi; // [hide, show) is the card's
            if (!card.empty() && y >= card.y0 && y < card.y1)
                if (const Reach o = over->reach(y, card); o.middle == 256 && o.a < o.b)
                    hide = std::clamp(o.a, s.lo, s.hi), show = std::clamp(o.b, s.lo, s.hi);
            if (s.lo < hide)
                part(s.lo, hide);
            if (show < s.hi)
                part(show, s.hi);
        }
    }
    bool is_black_shadow() const { return shape_ == 2 && tables_ != nullptr && one_color() && std::max({s_.color_top[0], s_.color_top[1], s_.color_top[2]}) <= 0.0f; }
    // Between its edges it leaves nothing of what is under it.
    bool can_hide() const
    {
        return tables_ != nullptr && (shape_ == 0 ? line_ <= 0.0f : shape_ == 3 && item_.texture->opaque && item_.texture->live == nullptr) && std::min(s_.color_top[3], s_.color_bottom[3]) >= 1.0f;
    }

  private:
    float local_x(int x) const { return (static_cast<float>(x) + 0.5f - v_.offset_x) * px_ - centre_.x; }
    float local_y(int y) const { return (static_cast<float>(y) + 0.5f - v_.offset_y) * px_ - centre_.y; }

    void fill_at(float t, float out[4]) const
    {
        for (int i = 0; i < 4; ++i)
            out[i] = s_.color_top[i] + (s_.color_bottom[i] - s_.color_top[i]) * t;
    }
    float down(float ly) const { return clamp01((ly + half_.y) / std::max(2.0f * half_.y, 1e-3f)); }
    float across(float lx) const { return clamp01((lx + half_.x) / std::max(2.0f * half_.x, 1e-3f)); }

    // The whole piece is at least e away from the shape's edge: checking its farthest corner is enough.
    bool inside(const Box &b, float e) const
    {
        const float x = std::max(std::fabs(local_x(b.x0)), std::fabs(local_x(b.x1 - 1)));
        const float y = std::max(std::fabs(local_y(b.y0)), std::fabs(local_y(b.y1 - 1)));
        return round_box(x, y, half_, radius_) <= -e;
    }

    // One row of a rounded rectangle: outside [lo, hi) there is nothing, and on [a, b) the colour is the
    // same. full: there we are at least edge away from the edge. spill: how far the shape reaches outside.
    struct Span
    {
        int lo, a, b, hi;
        bool full;
    };
    Span span(float ly, float edge, float spill, int x0, int x1) const
    {
        const float qy = std::fabs(ly) - half_.y + radius_, corner = half_.x - radius_;
        float reach = half_.x + spill, same = corner + std::min(qy, 0.0f);
        bool full = false;
        if (qy > 0.0f)
        {
            const float outer = radius_ + spill, inner = radius_ - edge;
            if (qy >= outer)
                return {x1, x1, x1, x1, false};
            reach = corner + std::sqrt(outer * outer - qy * qy);
            if (inner >= qy)
            {
                same = corner + std::sqrt(inner * inner - qy * qy);
                full = true;
            }
        }
        else if (qy - radius_ <= -edge)
        {
            same = std::max(same, half_.x - edge);
            full = true;
        }
        const float centre = centre_.x * v_.scale + v_.offset_x - 0.5f;
        reach = (reach + 1e-3f) * v_.scale;
        same = (same - 1e-3f) * v_.scale;
        Span s;
        s.full = full;
        s.lo = std::max(x0, static_cast<int>(std::ceil(centre - reach)));
        s.hi = std::min(x1, static_cast<int>(std::floor(centre + reach)) + 1);
        if (s.lo >= s.hi)
            return {x1, x1, x1, x1, false};
        s.a = s.b = s.hi;
        if (same > 0.0f)
        {
            const int a = std::max(s.lo, static_cast<int>(std::ceil(centre - same)));
            const int b = std::min(s.hi, static_cast<int>(std::floor(centre + same)) + 1);
            if (a < b)
                s.a = a, s.b = b;
        }
        return s;
    }

    // A row from the tables: [lo, a) and [b, hi) have the coverage in left and right (counted by the screen's
    // columns), and between them it is the same.
    struct Reach
    {
        int lo, a, b, hi;
        const std::uint16_t *left, *right;
        std::uint32_t middle;
    };
    bool straight(int y) const { return y > at_.above && y < at_.below; }
    Reach reach(int y, const Box &b) const
    {
        const bool under = y >= at_.below;
        const Corner &l = *tables_->at[under ? 2 : 0], &r = *tables_->at[under ? 3 : 1];
        const int k = under ? y - at_.below : at_.above - y, left = at_.left + 1;
        if (k < 0) // the last row
            return reach(l, r, l.size, r.size, left, b);
        if (k >= std::min(l.size, r.size))
            return {b.x1, b.x1, b.x1, b.x1, nullptr, nullptr, 0};
        return reach(l, r, k, k, left, b);
    }
    Reach reach(const Corner &l, const Corner &r, int kl, int kr, int left, const Box &b) const
    {
        const Corner::Row &lr = l.rows[static_cast<std::size_t>(kl)], &rr = r.rows[static_cast<std::size_t>(kr)];
        Reach s;
        s.a = std::clamp(left - lr.same, b.x0, b.x1), s.b = std::clamp(at_.right + rr.same, s.a, b.x1);
        s.lo = std::min(s.a, std::max(b.x0, left - lr.any)), s.hi = std::max(s.b, std::min(b.x1, at_.right + rr.any));
        s.left = l.left(kl) + (l.size - left), s.right = r.right(kr) - at_.right, s.middle = lr.middle;
        return s;
    }

    // A row already computed: [a, b) has a single colour, the rest each pixel its own; or all of it has one, and
    // only the coverage changes. The arrays have room for the eight pixels that are written at once.
    struct Line
    {
        Span s;
        bool single;
        std::uint32_t color, alpha;
        std::uint32_t colors[kTileWidth + 8];
        std::uint16_t alphas[kTileWidth + 8], across[kTileWidth + 8]; // across: the coverage of a horizontal gradient
    };

    bool one_color() const { return std::memcmp(s_.color_top, s_.color_bottom, sizeof s_.color_top) == 0; }

    // It covers every pixel of b.
    void solid(const Surface &out, const Box &b) const
    {
        const bool flat = one_color();
        std::uint32_t color = pack(s_.color_top[0], s_.color_top[1], s_.color_top[2]);
        for (int y = b.y0; y < b.y1; ++y)
        {
            if (!flat)
            {
                float fill[4];
                fill_at(down(local_y(y)), fill);
                color = pack(fill[0], fill[1], fill[2]);
            }
            simd::blend_span(row_of(out, y) + b.x0, b.x1 - b.x0, color, 256);
        }
    }

    // How many rows from y on lie between the corners, where they are all alike.
    int alike(int y, int end, float edge) const
    {
        const float limit = half_.y - std::max(radius_, edge);
        int n = 0;
        while (y + n < end && std::fabs(local_y(y + n)) <= limit)
            ++n;
        return n;
    }

    // A shape with tables: of one colour, or of one for each row.
    void rows(const Surface &out, const Box &b) const
    {
        const bool flat = line_ > 0.0f || one_color();
        const float *const tint = line_ > 0.0f && shape_ == 0 ? s_.border_color : s_.color_top;
        std::uint32_t color = pack(tint[0], tint[1], tint[2]), strength = to256(tint[3]);
        Reach s{};
        for (int y = b.y0; y < b.y1; ++y)
        {
            if (y == b.y0 || !straight(y) || !straight(y - 1)) // else the one before
                s = reach(y, b);
            if (s.lo >= s.hi)
                continue;
            if (!flat)
            {
                float fill[4];
                fill_at(down(local_y(y)), fill);
                color = pack(fill[0], fill[1], fill[2]), strength = to256(fill[3]);
            }
            std::uint32_t *const row = row_of(out, y);
            if (s.lo < s.a)
                simd::blend_mask(row + s.lo, s.a - s.lo, color, s.left + s.lo, strength);
            if (s.a < s.b)
                simd::blend_span(row + s.a, s.b - s.a, color, (s.middle * strength + 128u) >> 8);
            if (s.b < s.hi)
                simd::blend_mask(row + s.b, s.hi - s.b, color, s.right + s.b, strength);
        }
    }

    void box(const Surface &out, const Box &b) const
    {
        const bool shadow = shape_ == 2, flat = sideways_ || one_color(); // with a gradient from top to bottom each row has its colour
        const float edge = shadow ? soft_ : line_ + px_, spill = shadow ? soft_ : 0.5f * px_;
        Line l;
        bool first = true;
        for (int y = b.y0, rows; y < b.y1; y += rows)
        {
            const float ly = local_y(y);
            rows = flat ? std::max(alike(y, b.y1, edge), 1) : 1;
            l.s = span(ly, edge, spill, b.x0, b.x1);
            if (l.s.lo >= l.s.hi)
                continue;
            compute(l, ly, b, first);
            first = false;
            Span s = l.s;
            const std::uint16_t *const alphas = l.alphas - b.x0;
            const std::uint32_t *const colors = l.colors - b.x0;
            if (l.single && s.a < s.b) // at the edge of whole pixels these are covered like the middle
            {
                while (s.a > s.lo && alphas[s.a - 1] == l.alpha)
                    --s.a;
                while (s.b < s.hi && alphas[s.b] == l.alpha)
                    ++s.b;
            }
            for (int i = 0; i < rows; ++i)
            {
                std::uint32_t *const row = row_of(out, y + i);
                if (s.a < s.b)
                    simd::blend_span(row + s.a, s.b - s.a, l.color, l.alpha);
                for (const auto &[from, to] : {std::pair{s.lo, s.a}, std::pair{s.b, s.hi}})
                    if (from < to && l.single)
                        simd::blend_mask(row + from, to - from, l.color, alphas + from);
                    else if (from < to)
                        simd::blend_colors(row + from, to - from, colors + from, alphas + from);
            }
        }
    }

    void compute(Line &l, float ly, const Box &b, bool first) const
    {
        if (sideways_) // the same colours on every row; only the coverage at the corners changes
        {
            for (int x = b.x0; x < b.x1 && first; ++x)
            {
                float c[4];
                fill_at(across(local_x(x)), c);
                l.colors[x - b.x0] = pack(c[0], c[1], c[2]);
                l.across[x - b.x0] = static_cast<std::uint16_t>(to256(c[3]));
            }
            if (!l.s.full)
                l.s.a = l.s.b = l.s.hi;
            std::memcpy(l.alphas, l.across, sizeof l.alphas);
        }
        float fill[4];
        fill_at(down(ly), fill);
        // An outline, or a shape without a border.
        l.single = !sideways_ && (shape_ != 0 || line_ <= 0.0f || (fill[0] == s_.border_color[0] && fill[1] == s_.border_color[1] && fill[2] == s_.border_color[2]));
        l.color = pack(fill[0], fill[1], fill[2]);
        if (l.s.a < l.s.b && !sideways_)
        {
            if (l.s.full) // far enough inside
                l.alpha = to256(fill[3]);
            else
            {
                const Tone t = tone(local_x(l.s.a), ly, fill);
                l.color = pack(t.r, t.g, t.b), l.alpha = to256(t.a);
            }
        }
        edges(l, l.s.lo, l.s.a, b.x0, ly, fill);
        edges(l, l.s.b, l.s.hi, b.x0, ly, fill);
        if (sideways_)
            l.s.a = l.s.b = l.s.hi;
    }

    static simd::f32x8 unit(simd::f32x8 v) { return __builtin_elementwise_min(__builtin_elementwise_max(v, simd::f32x8(0.0f)), simd::f32x8(1.0f)); }
    // How far eight pixels are from the edge of a rounded rectangle, as in round_box(); x is the first one's column.
    // qy: the row's part of it.
    simd::f32x8 distances(int x, float qy) const
    {
        using simd::f32x8;
        constexpr f32x8 kSteps = {0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f};
        const f32x8 zero = 0.0f;
        const float oy = std::max(qy, 0.0f);
        const f32x8 qx = __builtin_elementwise_abs((kSteps + (static_cast<float>(x) + 0.5f - v_.offset_x)) * px_ - centre_.x) - (half_.x - radius_);
        const f32x8 ox = __builtin_elementwise_max(qx, zero);
        return __builtin_elementwise_sqrt(ox * ox + oy * oy) + __builtin_elementwise_min(__builtin_elementwise_max(qx, f32x8(qy)), zero) - radius_;
    }
    static void put_alphas(std::uint16_t *to, simd::f32x8 cover)
    {
        const auto whole = __builtin_convertvector(__builtin_convertvector(unit(cover) * 256.0f + 0.5f, simd::i32x8), simd::u16x8);
        std::memcpy(to, &whole, sizeof whole);
    }

    // The edges of a row, eight pixels at a time: the same formulas as in tone(), for a rectangle and a shadow.
    void edges(Line &l, int from, int to, int x0, float ly, const float fill[4]) const
    {
        using simd::f32x8;
        const float qy = std::fabs(ly) - half_.y + radius_;
        for (int x = from; x < to; x += 8)
        {
            const int at = x - x0;
            const f32x8 d = distances(x, qy);
            if (shape_ == 2)
            {
                const f32x8 t = unit((d + soft_) / (2.0f * soft_));
                put_alphas(l.alphas + at, fill[3] * (1.0f - t * t * (3.0f - 2.0f * t)));
                continue;
            }
            const f32x8 cover = unit(0.5f - d * v_.scale);
            if (sideways_)
            {
                simd::u16x8 across;
                std::memcpy(&across, l.across + at, sizeof across);
                put_alphas(l.alphas + at, __builtin_convertvector(across, f32x8) * (1.0f / 256.0f) * cover);
                continue;
            }
            if (line_ <= 0.0f)
            {
                put_alphas(l.alphas + at, fill[3] * cover);
                continue;
            }
            const f32x8 inner = unit(0.5f - (d + line_) * v_.scale);
            put_alphas(l.alphas + at, (s_.border_color[3] + (fill[3] - s_.border_color[3]) * inner) * cover);
            if (l.single)
                continue;
            const auto channel = [&](int i) { return __builtin_convertvector(unit(s_.border_color[i] + (fill[i] - s_.border_color[i]) * inner) * 255.0f + 0.5f, simd::i32x8); };
            const simd::i32x8 colors = channel(0) | channel(1) << 8 | channel(2) << 16 | static_cast<int>(0xff000000u);
            std::memcpy(l.colors + at, &colors, sizeof colors);
        }
    }

    // A pixel's colour, with its coverage.
    Tone tone(float lx, float ly, const float row_fill[4]) const
    {
        float c[4] = {row_fill[0], row_fill[1], row_fill[2], row_fill[3]};
        const float vx = lx + centre_.x, vy = ly + centre_.y;
        if (turned_)
        {
            const float tx = cos_ * lx + sin_ * ly;
            ly = cos_ * ly - sin_ * lx;
            lx = tx;
            if (std::fabs(lx) > half_.x + pad_ || std::fabs(ly) > half_.y + pad_)
                return {};
            if (!sideways_)
                fill_at(down(ly), c);
        }
        if (sideways_)
            fill_at(across(lx), c);
        float d = 0.0f;
        switch (shape_)
        {
        case 0:
        case 8:
            if (shape_ == 0)
                d = round_box(lx, ly, half_, radius_);
            else
            {
                const float qx = std::fabs(lx) - half_.x, qy = std::fabs(ly) - half_.y;
                d = std::max(length(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f),
                             (qx + qy + radius_) * 0.70710678f);
            }
            if (line_ > 0.0f)
            {
                const float inner = clamp01(0.5f - (d + line_) * v_.scale);
                for (int i = 0; i < 4; ++i)
                    c[i] = s_.border_color[i] + (c[i] - s_.border_color[i]) * inner;
            }
            break;
        case 2:
        {
            const float t = clamp01((round_box(lx, ly, half_, radius_) + soft_) / (2.0f * soft_));
            return {c[0], c[1], c[2], c[3] * (1.0f - t * t * (3.0f - 2.0f * t))};
        }
        case 4:
        {
            const float bx = s_.extra[2] - s_.extra[0], by = s_.extra[3] - s_.extra[1];
            const float ax = vx - s_.extra[0], ay = vy - s_.extra[1];
            const float h = clamp01((ax * bx + ay * by) / std::max(bx * bx + by * by, 1e-6f));
            d = length(ax - bx * h, ay - by * h) - 0.5f * line_;
            break;
        }
        case 7:
        {
            const float rb = 0.5f * line_, ra = std::min(half_.x, half_.y) - rb;
            const float px = std::fabs(lx * arc_mid_.y + ly * arc_mid_.x), py = lx * arc_mid_.x - ly * arc_mid_.y;
            const float ring = std::fabs(length(px, py) - ra);
            if (s_.extra[1] > 0.5f)
                d = std::max(ring - rb, px * arc_end_.y - py * arc_end_.x);
            else
                d = (arc_end_.y * px > arc_end_.x * py ? length(px - arc_end_.x * ra, py - arc_end_.y * ra) : ring) - rb;
            break;
        }
        case 6:
            d = star_distance({lx, -ly}, std::min(half_.x, half_.y), 0.45f);
            break;
        default:
            d = triangle_distance({lx, ly}, {0.0f, -half_.y}, {-half_.x, half_.y}, {half_.x, half_.y});
        }
        if ((shape_ == 5 || shape_ == 6) && line_ > 0.0f)
            d = std::fabs(d + 0.5f * line_) - 0.5f * line_;
        return {c[0], c[1], c[2], c[3] * clamp01(0.5f - d * v_.scale)};
    }

    void glyph(const Surface &out, const Box &b) const
    {
        const Mask &m = *item_.mask;
        const int n = b.x1 - b.x0;
        std::uint16_t faded[kTileWidth];
        const bool flat = std::memcmp(s_.color_top, s_.color_bottom, sizeof s_.color_top) == 0; // nearly always
        float fill[4];
        fill_at(0.0f, fill);
        std::uint32_t color = pack(fill[0], fill[1], fill[2]);
        for (int y = b.y0; y < b.y1; ++y)
        {
            if (!flat)
                fill_at(down(local_y(y)), fill), color = pack(fill[0], fill[1], fill[2]);
            const std::uint16_t *a = m.alpha.data() + (y - item_.mask_y) * m.width + (b.x0 - item_.mask_x);
            if (const std::uint32_t all = to256(fill[3]); all < 256)
            {
                for (int i = 0; i < n; ++i)
                    faded[i] = static_cast<std::uint16_t>((a[i] * all + 128u) >> 8);
                a = faded;
            }
            simd::blend_mask(row_of(out, y) + b.x0, n, color, a);
        }
    }

    void image(const Surface &out, const Box &b) const
    {
        const Texture &t = *item_.texture;
        if (t.live != nullptr)
            return t.live->paint(out, b);
        const int n = b.x1 - b.x0;
        int at[kTileWidth];
        simd::u16x8 weights[kTileWidth];
        // One of its pixels for each of ours (pictures are kept in the size they are shown): only copied.
        // It lies on whole pixels; what is round about it keeps its own place, at most half a pixel away.
        const float wide_px = s_.rect[2] * v_.scale, high_px = s_.rect[3] * v_.scale;
        const auto all_of = [](float from, float to, float size, float shown) // but for a part of a pixel at the ends
        { return std::fabs(from) * size < 1.0f && std::fabs(1.0f - to) * size < 1.0f && std::fabs(shown - size) < 1.0f; };
        const bool same = all_of(s_.extra[0], s_.extra[2], static_cast<float>(t.width), wide_px) && all_of(s_.extra[1], s_.extra[3], static_cast<float>(t.height), high_px);
        const int same_x = b.x0 - static_cast<int>(std::lround(s_.rect[0] * v_.scale + v_.offset_x + (wide_px - static_cast<float>(t.width)) * 0.5f));
        const int same_y = -static_cast<int>(std::lround(s_.rect[1] * v_.scale + v_.offset_y + (high_px - static_cast<float>(t.height)) * 0.5f));
        const bool whole = same && same_x >= 0 && same_x + n <= t.width;
        if (whole && effect(b) == GlBatch::Effect::hides && b.y0 + same_y >= 0 && b.y1 + same_y <= t.height &&
            std::min({s_.color_top[0], s_.color_top[1], s_.color_top[2], s_.color_bottom[0], s_.color_bottom[1], s_.color_bottom[2]}) >= 0.999f)
        {
            for (int y = b.y0; y < b.y1; ++y)
                std::memcpy(row_of(out, y) + b.x0, t.rgba.data() + static_cast<std::ptrdiff_t>(y + same_y) * t.width + same_x, static_cast<std::size_t>(n) * 4);
            return;
        }
        const float du = (s_.extra[2] - s_.extra[0]) / s_.rect[2];
        for (int i = 0; i < n && !same; ++i)
        {
            std::uint32_t f;
            axis(s_.extra[0] + du * (local_x(b.x0 + i) + half_.x), t.width, &at[i], &f);
            const auto w0 = static_cast<std::uint16_t>(256 - f), w1 = static_cast<std::uint16_t>(f);
            weights[i] = {w0, w0, w0, w0, w1, w1, w1, w1};
        }
        // The picture's rows, already stretched horizontally: when scaling up, the same row serves many times.
        std::uint32_t wide[2][kTileWidth], own[kTileWidth];
        int have[2] = {-1, -1};
        const auto need = [&](int slot, int y)
        {
            if (have[slot] != y)
                simd::stretch(wide[slot], n, t.rgba.data() + static_cast<std::ptrdiff_t>(y) * t.width, at, weights);
            have[slot] = y;
        };
        const bool plain = one_color();
        Span s = {b.x0, b.x0, b.x1, b.x1, true}; // without rounded corners it is full everywhere
        std::uint16_t cover[kTileWidth + 8], alpha[kTileWidth + 8];
        const std::uint16_t *const covers = cover - b.x0;
        float tint[4];
        fill_at(0.0f, tint);
        std::uint32_t strength = to256(tint[3]);
        const std::uint16_t *sides[2] = {covers, covers};
        for (int y = b.y0, alike_until = b.y0; y < b.y1; ++y)
        {
            const float ly = local_y(y);
            if (!plain)
                fill_at(down(ly), tint), strength = to256(tint[3]);
            const std::uint16_t *left = covers, *right = covers; // of the pixels to blend, by the screen's columns
            if (tables_ != nullptr && (y >= alike_until || !plain))
            {
                const Reach r = reach(y, b);
                s = {r.lo, r.a, r.b, r.hi, true};
                if (t.opaque && strength == 256 && r.middle == 256)
                    left = r.left, right = r.right;
                else
                {
                    const auto part = [&](std::uint32_t c) { return static_cast<std::uint16_t>((c * strength + 128u) >> 8); };
                    for (int x = r.lo; x < r.a; ++x)
                        cover[x - b.x0] = part(r.left[x]);
                    std::fill(cover + (r.a - b.x0), cover + (r.b - b.x0), part(r.middle));
                    for (int x = r.b; x < r.hi; ++x)
                        cover[x - b.x0] = part(r.right[x]);
                    if (r.middle < 256)
                        s.a = s.b = s.hi;
                }
                alike_until = straight(y) ? std::min(at_.below, b.y1) : y + 1;
                sides[0] = left, sides[1] = right;
            }
            else if (tables_ != nullptr)
                left = sides[0], right = sides[1];
            else if (y >= alike_until || !plain)
            {
                if (s_.params[0] > 0.0f)
                    s = span(ly, px_, 0.5f * px_, b.x0, b.x1);
                if (!s.full)
                    s.a = s.b = s.hi;
                alike_until = s_.params[0] > 0.0f ? y + std::max(alike(y, b.y1, px_), 1) : b.y1;
                const float qy = std::fabs(ly) - half_.y + radius_;
                std::fill(cover + (s.a - b.x0), cover + (s.b - b.x0), static_cast<std::uint16_t>(strength));
                for (const auto &[from, to] : {std::pair{s.lo, s.a}, std::pair{s.b, s.hi}})
                    for (int x = from; x < to; x += 8)
                    {
                        std::uint16_t eight[8];
                        put_alphas(eight, tint[3] * unit(0.5f - distances(x, qy) * v_.scale));
                        std::memcpy(cover + (x - b.x0), eight, static_cast<std::size_t>(std::min(8, to - x)) * 2);
                    }
                while (s.a < s.b && s.a > s.lo && covers[s.a - 1] == strength)
                    --s.a;
                while (s.a < s.b && s.b < s.hi && covers[s.b] == strength)
                    ++s.b;
            }
            if (s.lo >= s.hi)
                continue;
            const std::uint32_t *line = own;
            int sy;
            std::uint32_t fy;
            if (same)
            {
                const std::uint32_t *const from = t.rgba.data() + static_cast<std::ptrdiff_t>(std::clamp(y + same_y, 0, t.height - 1)) * t.width;
                if (whole)
                    line = from + same_x;
                else
                    for (int i = 0; i < n; ++i)
                        own[i] = from[std::clamp(same_x + i, 0, t.width - 1)];
            }
            else
            {
            axis(s_.extra[1] + (s_.extra[3] - s_.extra[1]) * (ly + half_.y) / s_.rect[3], t.height, &sy, &fy);
            const int top = have[1] == sy ? 1 : 0;
            need(top, sy);
            if (fy != 0)
            {
                need(top ^ 1, sy + 1);
                simd::mix_rows(own, n, wide[top], wide[top ^ 1], fy);
            }
            else
                std::memcpy(own, wide[top], static_cast<std::size_t>(n) * 4);
            }
            if (tint[0] < 0.999f || tint[1] < 0.999f || tint[2] < 0.999f)
            {
                const std::uint32_t mul[3] = {static_cast<std::uint32_t>(to8(tint[0])), static_cast<std::uint32_t>(to8(tint[1])),
                                              static_cast<std::uint32_t>(to8(tint[2]))};
                for (int i = 0; i < n; ++i)
                {
                    const std::uint32_t c = line[i];
                    own[i] = (c & 0xff000000u) | ((c & 0xffu) * mul[0] / 255u) | ((c >> 8 & 0xffu) * mul[1] / 255u) << 8 |
                              ((c >> 16 & 0xffu) * mul[2] / 255u) << 16;
                }
                line = own;
            }
            std::uint32_t *row = row_of(out, y);
            const auto blended = [&](int from, int to, const std::uint16_t *how)
            {
                if (from < to)
                    simd::blend_colors(row + from, to - from, line + (from - b.x0), how + from);
            };
            if (!t.opaque)
            {
                for (int i = s.lo - b.x0; i < s.hi - b.x0; ++i)
                {
                    const std::uint32_t a = line[i] >> 24;
                    alpha[i] = static_cast<std::uint16_t>((cover[i] * (a + (a >> 7)) + 128u) >> 8);
                }
                blended(s.lo, s.hi, alpha - b.x0);
            }
            else if (strength < 256)
                blended(s.lo, s.hi, covers);
            else
            {
                std::memcpy(row + s.a, line + (s.a - b.x0), static_cast<std::size_t>(std::max(s.b - s.a, 0)) * 4);
                blended(s.lo, s.a, left);
                blended(s.b, s.hi, right);
            }
        }
    }

    const Item &item_;
    const Instance &s_;
    const Viewport &v_;
    int shape_ = 0;
    float px_ = 1.0f, pad_ = 0.0f, radius_ = 0.0f, line_ = 0.0f, soft_ = 0.0f, cos_ = 1.0f, sin_ = 0.0f;
    Vec2 half_{}, centre_{}, arc_mid_{}, arc_end_{};
    bool turned_ = false, sideways_ = false;
    Anchors at_{};
    const Corners *tables_ = nullptr;
};

// The table of one corner, whose first pixel is fx, fy away from its centre.
Corner corner_table(const Painter::Anchors &a, float fx, float fy)
{
    const auto cover = [&](float qx, float qy)
    {
        const float d = length(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - a.radius;
        if (a.kind == 2)
        {
            const float t = clamp01((d + a.other) / (2.0f * a.other));
            return static_cast<std::uint16_t>(to256(1.0f - t * t * (3.0f - 2.0f * t)));
        }
        return static_cast<std::uint16_t>(to256(clamp01(0.5f - d) * (a.kind == 1 ? 1.0f - clamp01(0.5f - (d + a.other)) : 1.0f)));
    };
    Corner c;
    const float inset = a.inset();
    c.size = std::max(1, static_cast<int>(std::ceil(a.radius + inset + (a.kind == 2 ? a.other : 0.5f) - std::min(fx, fy))));
    const auto n = static_cast<std::size_t>(c.size);
    c.rows.resize(n + 1), c.alpha.resize(2 * n * (n + 1));
    for (std::size_t y = 0; y <= n; ++y)
    {
        const float qy = y == n ? -1e6f : static_cast<float>(y) + fy - inset;
        Corner::Row &row = c.rows[y];
        row = {0, 0, cover(-1e6f, qy)};
        std::uint16_t *const left = c.alpha.data() + 2 * n * y, *const right = left + n;
        for (std::size_t x = 0; x < n; ++x)
        {
            right[x] = left[n - 1 - x] = cover(static_cast<float>(x) + fx - inset, qy);
            if (right[x] == row.middle && row.same == x)
                ++row.same;
            if (right[x] != 0)
                row.any = static_cast<std::uint16_t>(x + 1);
        }
    }
    return c;
}

// Where a letter falls: the first pixel and the remainder, in quarters of a pixel.
struct Place
{
    int x, y;              // the mask's first pixel
    int width, height;
    float left, top;       // the letter's edge relative to the first pixel
    float w, h;            // its size, in pixels
    float lean;            // how far the first row moves to the right (italic); it drops by kLean per row
};
Place place(const Instance &s, const Viewport &v)
{
    constexpr float kSteps = HUI_GLYPH_STEPS;
    const auto snap = [](float p) { return std::floor(std::clamp(p, -1e5f, 1e5f) * kSteps + 0.5f) / kSteps; };
    const float x = snap(s.rect[0] * v.scale + v.offset_x), y = snap(s.rect[1] * v.scale + v.offset_y);
    Place p;
    p.w = s.rect[2] * v.scale, p.h = s.rect[3] * v.scale;
    p.lean = s.params[1] * v.scale;
    const float foot = p.lean != 0.0f ? p.lean - DrawList::kLean * p.h : 0.0f;
    p.x = static_cast<int>(std::ceil(x + std::min(0.0f, foot) - 0.5f)), p.y = static_cast<int>(std::ceil(y - 0.5f));
    p.left = x - static_cast<float>(p.x), p.top = y - static_cast<float>(p.y);
    p.width = static_cast<int>(std::ceil(p.left + p.w + std::max(0.0f, p.lean) - 0.5f)), p.height = static_cast<int>(std::ceil(p.top + p.h - 0.5f));
    return p;
}

void mesh_triangle(const MeshVertex *m, const Viewport &v, const Surface &out, int cx0, int cy0, int cx1, int cy1)
{
    float x[3], y[3];
    for (int i = 0; i < 3; ++i)
        x[i] = m[i].x * v.scale + v.offset_x, y[i] = m[i].y * v.scale + v.offset_y;
    float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (area == 0.0f)
        return;
    const int x0 = std::max(cx0, static_cast<int>(std::floor(std::min({x[0], x[1], x[2]}))));
    const int x1 = std::min(cx1, static_cast<int>(std::ceil(std::max({x[0], x[1], x[2]}))));
    const int y0 = std::max(cy0, static_cast<int>(std::floor(std::min({y[0], y[1], y[2]}))));
    const int y1 = std::min(cy1, static_cast<int>(std::ceil(std::max({y[0], y[1], y[2]}))));
    // The common edge of two triangles belongs to only one of them.
    const auto owns = [area](float ex, float ey)
    { return area > 0.0f ? (ey < 0.0f || (ey == 0.0f && ex > 0.0f)) : (ey > 0.0f || (ey == 0.0f && ex < 0.0f)); };
    for (int py = y0; py < y1; ++py)
        for (int px = x0; px < x1; ++px)
        {
            const float fx = static_cast<float>(px) + 0.5f, fy = static_cast<float>(py) + 0.5f;
            float w[3];
            bool in = true;
            for (int i = 0; i < 3 && in; ++i)
            {
                const int a = (i + 1) % 3, b = (i + 2) % 3;
                const float ex = x[b] - x[a], ey = y[b] - y[a];
                w[i] = (ex * (fy - y[a]) - ey * (fx - x[a])) / area;
                in = w[i] > 0.0f || (w[i] == 0.0f && owns(ex, ey));
            }
            if (in)
                put(row_of(out, py) + px,
                    {w[0] * m[0].r + w[1] * m[1].r + w[2] * m[2].r, w[0] * m[0].g + w[1] * m[1].g + w[2] * m[2].g,
                     w[0] * m[0].b + w[1] * m[1].b + w[2] * m[2].b, w[0] * m[0].a + w[1] * m[1].a + w[2] * m[2].a});
        }
}

} // namespace

std::uint32_t GlBatch::create_font_texture(const Font &font)
{
    return create_font_texture(font.atlas_width(), font.atlas_height(), font.atlas().data());
}

std::uint32_t GlBatch::create_font_texture(int width, int height, const std::uint8_t *r8)
{
    Texture t;
    t.width = width;
    t.height = height;
    t.r8 = r8;
    if (font_count_ < kFontSlots)
    {
        fonts_[font_count_++] = std::move(t);
        return kFontHandleBase | font_count_;
    }
    textures_[next_] = std::make_unique<Texture>(std::move(t));
    return next_++;
}

void GlBatch::update_font_texture(std::uint32_t handle, int y, int rows, int width, const std::uint8_t *r8)
{
    Texture *t = find(handle);
    if (t == nullptr || t->r8 == nullptr || r8 != t->r8 + static_cast<std::ptrdiff_t>(y) * width || width != t->width || y < 0 || rows < 0 || y + rows > t->height)
        return;
    if (rows == t->height) // emptied and filled again: the same places hold other letters
    {
        ++t->version;
        masks_.clear();
        mask_pixels_ = 0;
    }
}

static bool is_opaque(const Texture &t)
{
    const std::size_t size = static_cast<std::size_t>(t.width) * static_cast<std::size_t>(t.height);
    std::uint32_t all = 0xff000000u;
    for (std::size_t i = 0; i < size && all == 0xff000000u;)
        for (const std::size_t end = std::min(i + 4096, size); i < end; ++i)
            all &= t.rgba[i];
    return all == 0xff000000u;
}

std::uint32_t GlBatch::create_texture(int width, int height, const std::uint8_t *rgba)
{
    const std::size_t size = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<std::uint32_t> pixels(size + 1, 0xff000000u);
    if (rgba != nullptr)
        std::memcpy(pixels.data(), rgba, size * 4);
    return adopt_texture(width, height, std::move(pixels));
}

std::uint32_t GlBatch::adopt_texture(int width, int height, std::vector<std::uint32_t> &&rgba)
{
    auto t = std::make_unique<Texture>();
    t->width = width;
    t->height = height;
    t->rgba = std::move(rgba);
    t->opaque = is_opaque(*t);
    textures_[next_] = std::move(t);
    return next_++;
}

bool GlBatch::replace_texture(std::uint32_t texture, int width, int height, const std::uint8_t *rgba)
{
    Texture *t = find(texture);
    if (t == nullptr || t->width != width || t->height != height || t->rgba.empty())
        return false;
    std::memcpy(t->rgba.data(), rgba, static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    t->opaque = is_opaque(*t);
    ++t->version; // what is drawn with it is drawn again
    return true;
}

void GlBatch::destroy_texture(std::uint32_t texture) { textures_.erase(texture); }

const Texture *GlBatch::lookup(std::uint32_t texture) const
{
    if (is_font_handle(texture))
    {
        const std::uint32_t slot = texture & 0xfu;
        return slot >= 1 && slot <= font_count_ ? &fonts_[slot - 1] : nullptr;
    }
    const auto found = textures_.find(texture);
    return found == textures_.end() ? nullptr : found->second.get();
}

Texture *GlBatch::find(std::uint32_t texture) { return const_cast<Texture *>(lookup(texture)); }

Box GlBatch::clip(const Run &run, const Viewport &viewport, const Surface &out)
{
    const Box all{0, 0, out.width, out.height};
    if (!run.clipped)
        return all;
    const auto low = [](float v) { return static_cast<int>(std::floor(std::clamp(v, -1e6f, 1e6f))); };
    const auto high = [](float v) { return static_cast<int>(std::ceil(std::clamp(v, -1e6f, 1e6f))); };
    if (run.clip.w <= 0.0f || run.clip.h <= 0.0f) // nothing in common: rounded outwards, it would be a line
        return {};
    return intersect(all, {low(run.clip.x * viewport.scale + viewport.offset_x), low(run.clip.y * viewport.scale + viewport.offset_y),
                           high((run.clip.x + run.clip.w) * viewport.scale + viewport.offset_x),
                           high((run.clip.y + run.clip.h) * viewport.scale + viewport.offset_y)});
}

Item GlBatch::prepare(const Run &run, const Instance &shape, const Viewport &viewport, const Box &clip) const
{
    Item item;
    item.shape = &shape;
    const int kind = kind_of(shape);
    if (clip.empty() || (shape.color_top[3] <= 0.0f && shape.color_bottom[3] <= 0.0f && shape.border_color[3] <= 0.0f))
        return item;
    if (kind == 1)
    {
        const auto slot = static_cast<std::uint32_t>(shape.params[2] + 0.5f);
        item.texture = lookup(slot >= 1 && slot <= kFontSlots ? kFontHandleBase | slot : run.texture);
        if (item.texture == nullptr || item.texture->r8 == nullptr)
            return item;
        const Place p = place(shape, viewport);
        item.mask_x = p.x, item.mask_y = p.y;
        item.box = intersect(clip, {p.x, p.y, p.x + p.width, p.y + p.height});
        return item;
    }
    if (kind == 3)
    {
        item.texture = lookup(run.texture);
        if (item.texture == nullptr || item.texture->rgba.empty())
            return item;
    }
    item.box = intersect(clip, Painter(item, viewport).bounds());
    return item;
}

Item GlBatch::prepare(const MeshVertex *m, const Viewport &v, const Box &clip)
{
    Item item;
    item.triangle = m;
    const auto low = [](float a, float b, float c) { return static_cast<int>(std::floor(std::clamp(std::min({a, b, c}), -1e6f, 1e6f))); };
    const auto high = [](float a, float b, float c) { return static_cast<int>(std::ceil(std::clamp(std::max({a, b, c}), -1e6f, 1e6f))); };
    const auto x = [&](int i) { return m[i].x * v.scale + v.offset_x; };
    const auto y = [&](int i) { return m[i].y * v.scale + v.offset_y; };
    item.box = intersect(clip, {low(x(0), x(1), x(2)), low(y(0), y(1), y(2)), high(x(0), x(1), x(2)), high(y(0), y(1), y(2))});
    return item;
}

bool GlBatch::mask(Item &item, const Viewport &viewport)
{
    const Instance &s = *item.shape;
    const Place p = place(s, viewport);
    struct
    {
        const Texture *texture;
        float uv[4], w, h, left, top, range, scale, lean, none;
    } key = {item.texture, {s.extra[0], s.extra[1], s.extra[2], s.extra[3]}, p.w, p.h, p.left, p.top, s.params[0], viewport.scale, p.lean, 0.0f};
    const auto [at, fresh] = masks_.try_emplace(mix_hash(1469598103934665603u, &key, sizeof key));
    item.mask = &at->second;
    if (fresh)
    {
        at->second.width = p.width, at->second.height = p.height;
        at->second.alpha.resize(static_cast<std::size_t>(p.width) * static_cast<std::size_t>(p.height));
        mask_pixels_ += at->second.alpha.size();
    }
    return fresh;
}

void GlBatch::rasterise(const Item &item, const Viewport &viewport)
{
    const Instance &s = *item.shape;
    const Texture &t = *item.texture;
    const Place p = place(s, viewport);
    Mask &m = const_cast<Mask &>(*item.mask); // only this thread has it until the step ends
    struct Column
    {
        int a, b;
        std::uint32_t f;
    };
    std::vector<Column> columns(static_cast<std::size_t>(m.width));
    const auto set_columns = [&](float shift)
    {
        for (int x = 0; x < m.width; ++x)
        {
            Column &c = columns[static_cast<std::size_t>(x)];
            // Outside the letter: its edge, where there is nothing.
            const float at = std::clamp((static_cast<float>(x) + 0.5f - p.left - shift) / p.w, 0.0f, 1.0f);
            axis(s.extra[0] + (s.extra[2] - s.extra[0]) * (p.lean != 0.0f ? at : (static_cast<float>(x) + 0.5f - p.left) / p.w), t.width, &c.a, &c.f);
            c.b = std::min(c.a + 1, t.width - 1);
        }
    };
    if (p.lean == 0.0f)
        set_columns(0.0f);
    const float gain = 2.0f * s.params[0] * viewport.scale;
    std::uint16_t *out = m.alpha.data();
    for (int y = 0; y < m.height; ++y)
    {
        int sy;
        std::uint32_t fy;
        axis(s.extra[1] + (s.extra[3] - s.extra[1]) * (static_cast<float>(y) + 0.5f - p.top) / p.h, t.height, &sy, &fy);
        if (p.lean != 0.0f)
            set_columns(p.lean - DrawList::kLean * (static_cast<float>(y) + 0.5f - p.top));
        const std::uint8_t *a = t.r8 + static_cast<std::ptrdiff_t>(sy) * t.width;
        const std::uint8_t *b = t.r8 + static_cast<std::ptrdiff_t>(std::min(sy + 1, t.height - 1)) * t.width;
        for (const Column &c : columns)
        {
            const std::uint32_t top = a[c.a] * (256 - c.f) + a[c.b] * c.f, bottom = b[c.a] * (256 - c.f) + b[c.b] * c.f;
            const float sdf = static_cast<float>(top * (256 - fy) + bottom * fy) * (1.0f / (255.0f * 65536.0f));
            *out++ = static_cast<std::uint16_t>(to256((sdf - 0.5f) * gain + 0.5f));
        }
    }
}

void GlBatch::corners(Item &item, const Viewport &viewport)
{
    static const Corners kNone;
    item.corners = &kNone;
    Painter::Anchors a;
    if (!Painter(item, viewport).anchors(a))
        return;
    const float key[8] = {static_cast<float>(a.kind), a.radius, a.other, a.first[0], a.first[1], a.first[2], a.first[3], 0.0f};
    const auto [at, fresh] = corners_.try_emplace(mix_hash(1469598103934665603u, key, sizeof key));
    Corners &c = at->second;
    if (fresh)
        c.seen = frame_;
    if (c.seen == frame_) // only from the second frame on: something that grows has other corners in each
        return;
    item.corners = &c;
    for (int i = 0; i < 4 && c.at[3] == nullptr; ++i)
    {
        const float fx = a.first[i & 1], fy = a.first[2 + (i >> 1)];
        for (int k = 0; k < i && c.at[i] == nullptr; ++k)
            if (a.first[k & 1] == fx && a.first[2 + (k >> 1)] == fy)
                c.at[i] = c.at[k];
        if (c.at[i] != nullptr)
            continue;
        c.own[i] = corner_table(a, fx, fy), c.at[i] = &c.own[i];
        corner_pixels_ += c.own[i].alpha.size();
    }
}

void GlBatch::trim_masks()
{
    ++frame_;
    if (corner_pixels_ > 1u << 18 || corners_.size() > 1000) // half a MB
        corners_.clear(), corner_pixels_ = 0;
    if (mask_pixels_ < 1u << 20) // 2 MB: a couple of thousand letters
        return;
    masks_.clear();
    mask_pixels_ = 0;
}

GlBatch::Effect GlBatch::effect(const Item &item, const Viewport &viewport, const Box &tile)
{
    if (item.shape == nullptr)
        return Effect::some;
    const int kind = kind_of(*item.shape);
    if (kind != 0 && kind != 3)
        return Effect::some;
    return Painter(item, viewport).effect(tile);
}

void GlBatch::paint(const Item &item, const Viewport &viewport, const Surface &out, const Box &tile, const Item *next)
{
    const Box b = intersect(item.box, tile);
    if (b.empty())
        return;
    if (item.triangle != nullptr)
        mesh_triangle(item.triangle, viewport, out, b.x0, b.y0, b.x1, b.y1);
    else if (const Painter shape(item, viewport); !shape.is_black_shadow())
        shape.paint(out, b);
    else if (next == nullptr || next->shape == nullptr)
        shape.shadow(out, b, nullptr);
    else
    {
        const Painter over(*next, viewport);
        shape.shadow(out, b, over.can_hide() ? &over : nullptr);
    }
}

std::uint64_t mix_hash(std::uint64_t h, const void *data, std::size_t size)
{
    const auto *p = static_cast<const unsigned char *>(data);
    for (std::uint64_t word; size >= 8; p += 8, size -= 8)
    {
        std::memcpy(&word, p, 8);
        h = (h ^ word) * 0x9e3779b97f4a7c15u;
        h ^= h >> 32;
    }
    for (; size > 0; ++p, --size)
        h = (h ^ *p) * 0x100000001b3u;
    return h;
}

} // namespace hui::gfx
