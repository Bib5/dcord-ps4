// SPDX-License-Identifier: GPL-3.0-or-later
// A stream's picture, from NV12 (as the decoder writes it) straight into the screen's pixels: scaled
// bilinearly and coloured in a single pass, sixteen pixels at a time. No RGBA copy in between.
#pragma once

#include "gfx/gl_batch.hpp"
#include "nv12.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__x86_64__)
#include <tmmintrin.h>
#else
#include <arm_neon.h>
#endif

namespace ps4
{

namespace simd16
{
using u8x16 = std::uint8_t __attribute__((ext_vector_type(16)));
using i8x16 = std::int8_t __attribute__((ext_vector_type(16)));
using i16x8 = std::int16_t __attribute__((ext_vector_type(8)));
struct Pair
{
    i16x8 lo, hi;
};
inline u8x16 load(const std::uint8_t *from)
{
    u8x16 v;
    std::memcpy(&v, from, sizeof v);
    return v;
}
#if defined(__x86_64__)
// Pairs of neighbouring bytes, each with its weight: a0 * w0 + a1 * w1.
inline i16x8 weigh(u8x16 v, i8x16 w) { return (i16x8)_mm_maddubs_epi16((__m128i)v, (__m128i)w); }
inline u8x16 pick(u8x16 v, u8x16 at) { return (u8x16)_mm_shuffle_epi8((__m128i)v, (__m128i)at); }
inline Pair between(u8x16 a, u8x16 b, int f)
{
    const __m128i w = _mm_set1_epi16(static_cast<short>(f << 8 | (64 - f)));
    return {(i16x8)_mm_maddubs_epi16(_mm_unpacklo_epi8((__m128i)a, (__m128i)b), w), (i16x8)_mm_maddubs_epi16(_mm_unpackhi_epi8((__m128i)a, (__m128i)b), w)};
}
inline i16x8 times(i16x8 a, i16x8 b) { return (i16x8)_mm_mulhrs_epi16((__m128i)a, (__m128i)b); } // a * b / 32768
inline Pair raised(u8x16 v) { return {(i16x8)_mm_srli_epi16(_mm_unpacklo_epi8(_mm_setzero_si128(), (__m128i)v), 1), (i16x8)_mm_srli_epi16(_mm_unpackhi_epi8(_mm_setzero_si128(), (__m128i)v), 1)}; } // * 128
inline u8x16 middle(u8x16 a, u8x16 b) { return (u8x16)_mm_avg_epu8((__m128i)a, (__m128i)b); }
inline u8x16 bytes(Pair p) { return (u8x16)_mm_packus_epi16(_mm_srai_epi16((__m128i)p.lo, 6), _mm_srai_epi16((__m128i)p.hi, 6)); }
inline void put(std::uint32_t *to, u8x16 r, u8x16 g, u8x16 b)
{
    const __m128i white = _mm_set1_epi8(-1);
    const __m128i rg0 = _mm_unpacklo_epi8((__m128i)r, (__m128i)g), rg1 = _mm_unpackhi_epi8((__m128i)r, (__m128i)g);
    const __m128i ba0 = _mm_unpacklo_epi8((__m128i)b, white), ba1 = _mm_unpackhi_epi8((__m128i)b, white);
    auto *out = reinterpret_cast<__m128i *>(to);
    _mm_storeu_si128(out, _mm_unpacklo_epi16(rg0, ba0));
    _mm_storeu_si128(out + 1, _mm_unpackhi_epi16(rg0, ba0));
    _mm_storeu_si128(out + 2, _mm_unpacklo_epi16(rg1, ba1));
    _mm_storeu_si128(out + 3, _mm_unpackhi_epi16(rg1, ba1));
}
#else
inline i16x8 weigh(u8x16 v, i8x16 w)
{
    const uint8x16_t a = (uint8x16_t)v, b = (uint8x16_t)w;
    return (i16x8)vpaddq_u16(vmull_u8(vget_low_u8(a), vget_low_u8(b)), vmull_high_u8(a, b));
}
inline u8x16 pick(u8x16 v, u8x16 at) { return (u8x16)vqtbl1q_u8((uint8x16_t)v, (uint8x16_t)at); }
inline Pair between(u8x16 a, u8x16 b, int f)
{
    const uint8x16_t wa = vdupq_n_u8(static_cast<std::uint8_t>(64 - f)), wb = vdupq_n_u8(static_cast<std::uint8_t>(f));
    return {(i16x8)vmlal_u8(vmull_u8(vget_low_u8((uint8x16_t)a), vget_low_u8(wa)), vget_low_u8((uint8x16_t)b), vget_low_u8(wb)),
            (i16x8)vmlal_high_u8(vmull_high_u8((uint8x16_t)a, wa), (uint8x16_t)b, wb)};
}
inline i16x8 times(i16x8 a, i16x8 b) { return (i16x8)vqrdmulhq_s16((int16x8_t)a, (int16x8_t)b); }
inline Pair raised(u8x16 v) { return {(i16x8)vshll_n_u8(vget_low_u8((uint8x16_t)v), 7), (i16x8)vshll_high_n_u8((uint8x16_t)v, 7)}; }
inline u8x16 middle(u8x16 a, u8x16 b) { return (u8x16)vrhaddq_u8((uint8x16_t)a, (uint8x16_t)b); }
inline u8x16 bytes(Pair p) { return (u8x16)vqshrun_high_n_s16(vqshrun_n_s16((int16x8_t)p.lo, 6), (int16x8_t)p.hi, 6); }
inline void put(std::uint32_t *to, u8x16 r, u8x16 g, u8x16 b)
{
    const uint8x16x4_t four = {{(uint8x16_t)r, (uint8x16_t)g, (uint8x16_t)b, vdupq_n_u8(255)}};
    vst4q_u8(reinterpret_cast<std::uint8_t *>(to), four);
}
#endif
// (v - 128) * 256
inline Pair centred(u8x16 v)
{
    const u8x16 zero = 0;
    v ^= static_cast<std::uint8_t>(0x80);
    return {(i16x8)__builtin_shufflevector(zero, v, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23), (i16x8)__builtin_shufflevector(zero, v, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31)};
}
using u32x4 = std::uint32_t __attribute__((ext_vector_type(4)));
constexpr int kCell = 32; // pixels, and bytes of a row
// Copies a row, and adds it to the sum of each cell that it crosses: two pictures with the same sums are the same there.
// (One changed byte always changes the sum; for several to cancel each other out is a chance of one in 2^32, four times.)
inline void copy_and_add(std::uint8_t *to, const std::uint8_t *from, int n, u32x4 *sums)
{
    constexpr std::uint32_t kOdd = 0x9e3779b1u;
    const auto add = [&](const std::uint8_t *cell)
    {
        const u8x16 a = load(cell), b = load(cell + 16);
        *sums = (*sums * kOdd + (u32x4)a) * kOdd + (u32x4)b, ++sums;
    };
    int i = 0;
    for (; i + kCell <= n; i += kCell)
    {
        std::memcpy(to + i, from + i, kCell);
        add(from + i);
    }
    if (i == n)
        return;
    std::uint8_t rest[kCell] = {};
    std::memcpy(rest, from + i, static_cast<std::size_t>(n - i));
    std::memcpy(to + i, rest, static_cast<std::size_t>(n - i));
    add(rest);
}
inline Pair add(Pair a, i16x8 lo, i16x8 hi) { return {__builtin_elementwise_add_sat(a.lo, lo), __builtin_elementwise_add_sat(a.hi, hi)}; }
} // namespace simd16

// The picture, copied out of the decoder's memory (which it uses again).
struct Film
{
    std::vector<std::uint8_t> data;
    int width = 0, height = 0, pitch = 0;
    bool bt601 = false, full_range = false;
    std::vector<simd16::u32x4> sums; // of each cell, to tell where the next picture is another one
    int cells = 0;                   // in a row

    const std::uint8_t *y(int row) const { return data.data() + static_cast<std::ptrdiff_t>(row) * pitch; }
    const std::uint8_t *uv(int row) const { return y(height + row); }

    // turn: degrees clockwise, for what a phone recorded upright.
    void take(const Picture &p, bool matrix601, bool full, int turn = 0)
    {
        if (turn == 90 || turn == 180 || turn == 270)
            return turned(p, matrix601, full, turn);
        width = p.width, height = p.height, bt601 = matrix601, full_range = full;
        pitch = (width + 31) / 16 * 16; // 16 bytes are read at a time, also at the end of a row
        data.resize(static_cast<std::size_t>(pitch) * static_cast<std::size_t>(height + (height + 1) / 2) + 16);
        copy(p.y, p.uv, p.pitch);
    }
    // After its bytes were changed in place: only the sums.
    void add_up() { copy(data.data(), data.data() + static_cast<std::ptrdiff_t>(height) * pitch, pitch); }

  private:
    void copy(const std::uint8_t *light, const std::uint8_t *colours, int from_pitch)
    {
        using namespace simd16;
        cells = (width + 1 + kCell - 1) / kCell;
        sums.assign(static_cast<std::size_t>(cells * ((height + kCell - 1) / kCell)), u32x4(0u));
        const auto row = [&](int at, int from_row, const std::uint8_t *from, int n)
        { copy_and_add(data.data() + static_cast<std::ptrdiff_t>(at) * pitch, from, n, sums.data() + static_cast<std::ptrdiff_t>(from_row / kCell) * cells); };
        for (int y = 0; y < height; ++y)
            row(y, y, light + static_cast<std::ptrdiff_t>(y) * from_pitch, width);
        for (int y = 0; y < (height + 1) / 2; ++y)
            row(height + y, 2 * y, colours + static_cast<std::ptrdiff_t>(y) * from_pitch, (width + 1) / 2 * 2);
    }
    void turned(const Picture &p, bool matrix601, bool full, int turn)
    {
        const bool side = turn != 180;
        const int w = p.width / 2 * 2, h = p.height / 2 * 2; // whole pairs, the colours turn with them
        width = side ? h : w, height = side ? w : h, bt601 = matrix601, full_range = full;
        pitch = (width + 31) / 16 * 16;
        data.resize(static_cast<std::size_t>(pitch) * static_cast<std::size_t>(height + height / 2) + 16);
        turn_plane<std::uint8_t>(p.y, p.pitch, w, h, data.data(), pitch, turn);
        turn_plane<std::uint16_t>(p.uv, p.pitch, w / 2, h / 2, data.data() + static_cast<std::ptrdiff_t>(height) * pitch, pitch, turn);
        add_up();
    }
    // In squares, so that both sides stay in the processor's fast memory.
    template <typename Pixel>
    static void turn_plane(const std::uint8_t *from, int from_pitch, int w, int h, std::uint8_t *to, int to_pitch, int turn)
    {
        constexpr int kSquare = 32;
        for (int by = 0; by < h; by += kSquare)
            for (int bx = 0; bx < w; bx += kSquare)
                for (int y = by; y < std::min(by + kSquare, h); ++y)
                {
                    const std::uint8_t *in = from + static_cast<std::ptrdiff_t>(y) * from_pitch + bx * static_cast<int>(sizeof(Pixel));
                    for (int x = bx; x < std::min(bx + kSquare, w); ++x, in += sizeof(Pixel))
                    {
                        const int tx = turn == 90 ? h - 1 - y : turn == 180 ? w - 1 - x : y, ty = turn == 90 ? x : turn == 180 ? h - 1 - y : w - 1 - x;
                        std::memcpy(to + static_cast<std::ptrdiff_t>(ty) * to_pitch + tx * static_cast<int>(sizeof(Pixel)), in, sizeof(Pixel));
                    }
                }
    }
};

// Where a picture of w x h fits on the screen; the interface draws it in the same place (VoiceRoom::draw_stream,
// Chat::draw_clip). One that nearly fills the screen keeps its own pixels: then there is nothing to scale.
inline hui::gfx::Box film_place(int w, int h, int screen_w = 1920, int screen_h = 1080)
{
    float k = std::min(static_cast<float>(screen_w) / static_cast<float>(w), static_cast<float>(screen_h) / static_cast<float>(h));
    if (k > 1.0f && k < 1.02f)
        k = 1.0f;
    const auto even = [](float v) { return 2 * static_cast<int>(std::lround(v * 0.5f)); };
    const int width = even(static_cast<float>(w) * k), height = even(static_cast<float>(h) * k);
    const int x = (screen_w - width) / 4 * 2, y = (screen_h - height) / 4 * 2;
    return {x, y, x + width, y + height};
}

class FilmPainter
{
  public:
    static constexpr int kMost = 1920;

    // The size on the screen, even. The tables are made again only when something changes.
    void prepare(const Film &film, int width, int height)
    {
        if (film.width == from_w_ && film.height == from_h_ && width == w_ && height == h_)
            return;
        from_w_ = film.width, from_h_ = film.height, w_ = width, h_ = height;
        cuts(light_, 1);
        cuts(colour_, 2);
    }

    int width() const { return w_; }
    int height() const { return h_; }

    // The pixels [x0, x1) x [y0, y1) of the scaled picture; x0 and y0 are even. row(y) says where row y
    // of the whole picture would begin.
    template <typename Row>
    void paint(const Film &film, int x0, int y0, int x1, int y1, const Row &row) const
    {
        using namespace simd16;
        const double down = static_cast<double>(from_h_) / h_;
        Lines light, colour;
        const Mix m = mix(film.bt601, film.full_range);
        std::uint32_t spare[kMost + 16];
        const auto line = [&](Lines &lines, int index, const std::vector<Cut> &cuts, const std::uint8_t *from) { return this->line(lines, index, cuts, from, x0, x1); };
        for (int y = y0; y < y1; y += 2)
        {
            // The colours sit between two rows of light, and horizontally on the even pixel.
            const At c = at(((y + 1) * down - 1.0) * 0.5, (from_h_ + 1) / 2);
            const std::uint8_t *c0 = line(colour, c.index, colour_, film.uv(c.index)), *c1 = line(colour, c.next, colour_, film.uv(c.next));
            const At a = at((y + 0.5) * down - 0.5, from_h_), b = at((y + 1.5) * down - 0.5, from_h_);
            const std::uint8_t *a0 = line(light, a.index, light_, film.y(a.index)), *a1 = line(light, a.next, light_, film.y(a.next));
            const std::uint8_t *b0 = line(light, b.index, light_, film.y(b.index)), *b1 = line(light, b.next, light_, film.y(b.next));
            std::uint32_t *const first = row(y), *const second = y + 1 < y1 ? row(y + 1) : spare;
            if (a.f == 0 && b.f == 0 && c.f == 0) // each row of the screen is one of the film's
                two_rows<false>(x0, x1, {c0, c1, c.f}, {a0, a1, a.f}, {b0, b1, b.f}, m, first, second);
            else
                two_rows<true>(x0, x1, {c0, c1, c.f}, {a0, a1, a.f}, {b0, b1, b.f}, m, first, second);
        }
    }

  private:
    struct At
    {
        int index, next, f; // f in 1/64
    };
    static At at(double where, int count)
    {
        const double inside = std::clamp(where, 0.0, count - 1.0);
        const int i = static_cast<int>(inside);
        return {i, std::min(i + 1, count - 1), static_cast<int>((inside - i) * 64.0 + 0.5)};
    }
    // Eight output bytes: where to read them, which two are blended and how much of each.
    struct Cut
    {
        int from;
        simd16::u8x16 pick;
        simd16::i8x16 weight;
    };
    struct Lines // the last four rows, scaled horizontally
    {
        int index[4] = {-1, -1, -1, -1};
        alignas(16) std::uint8_t data[4][kMost + 16];
    };
    struct Mix
    {
        simd16::i16x8 br, g, scale, gain, bias; // gain: scale and all, from a brightness * 128 to one * 64
    };
    struct Rows // two of them, and how much of the second in 1/64
    {
        const std::uint8_t *here, *next;
        int f;
    };
    // Sixteen pixels of two rows, which have their colours in common.
    template <bool kBlended>
    [[gnu::always_inline]] static void sixteen(std::ptrdiff_t x, const Rows &c, const Rows &a, const Rows &b, const Mix &m, std::uint32_t *to0, std::uint32_t *to1)
    {
        using namespace simd16;
        Pair k;
        if constexpr (kBlended)
        {
            k = between(load(c.here + x), load(c.next + x), c.f);
            k.lo = (k.lo - static_cast<std::int16_t>(8192)) << 2, k.hi = (k.hi - static_cast<std::int16_t>(8192)) << 2;
        }
        else
            k = centred(load(c.here + x));
        const i16x8 br0 = times(k.lo, m.br), br1 = times(k.hi, m.br), gg0 = times(k.lo, m.g), gg1 = times(k.hi, m.g);
        const i16x8 blue0 = __builtin_shufflevector(br0, br0, 0, 0, 2, 2, 4, 4, 6, 6), blue1 = __builtin_shufflevector(br1, br1, 0, 0, 2, 2, 4, 4, 6, 6);
        const i16x8 red0 = __builtin_shufflevector(br0, br0, 1, 1, 3, 3, 5, 5, 7, 7), red1 = __builtin_shufflevector(br1, br1, 1, 1, 3, 3, 5, 5, 7, 7);
        const i16x8 green0 = gg0 + __builtin_shufflevector(gg0, gg0, 1, 0, 3, 2, 5, 4, 7, 6), green1 = gg1 + __builtin_shufflevector(gg1, gg1, 1, 0, 3, 2, 5, 4, 7, 6);
        const auto one = [&](const Rows &r, std::uint32_t *to) __attribute__((always_inline))
        {
            Pair l;
            if constexpr (kBlended)
            {
                l = between(load(r.here + x), load(r.next + x), r.f);
                l.lo = l.lo + times(l.lo, m.scale) - m.bias, l.hi = l.hi + times(l.hi, m.scale) - m.bias;
            }
            else
            {
                l = raised(load(r.here + x));
                l.lo = times(l.lo, m.gain) - m.bias, l.hi = times(l.hi, m.gain) - m.bias;
            }
            put(to, bytes(add(l, red0, red1)), bytes(add(l, green0, green1)), bytes(add(l, blue0, blue1)));
        };
        one(a, to0);
        one(b, to1);
    }
    template <bool kBlended>
    static void two_rows(int x0, int x1, const Rows &colours, const Rows &upper, const Rows &lower, const Mix &how, std::uint32_t *first, std::uint32_t *second)
    {
        // Of our own, so that the compiler sees that the pixels we write do not change them.
        const Rows c = colours, a = upper, b = lower;
        const Mix m = how;
        const std::ptrdiff_t whole = x0 + (x1 - x0) / 16 * 16;
        for (std::ptrdiff_t x = x0; x < whole; x += 16)
            sixteen<kBlended>(x, c, a, b, m, first + x, second + x);
        if (whole < x1)
        {
            std::uint32_t last0[16], last1[16];
            sixteen<kBlended>(whole, c, a, b, m, last0, last1);
            std::memcpy(first + whole, last0, static_cast<std::size_t>(x1 - whole) * 4);
            std::memcpy(second + whole, last1, static_cast<std::size_t>(x1 - whole) * 4);
        }
    }
    static Mix mix(bool bt601, bool full)
    {
        const double y = full ? 1.0 : 255.0 / 219.0, c = full ? 1.0 : 255.0 / 224.0;
        const double kr = bt601 ? 0.299 : 0.2126, kb = bt601 ? 0.114 : 0.0722, kg = 1.0 - kr - kb;
        const auto q = [](double v) { return static_cast<std::int16_t>(std::lrint(v * 8192.0)); }; // the colours are already * 4
        const std::int16_t bu = q(2.0 * (1.0 - kb) * c), rv = q(2.0 * (1.0 - kr) * c);
        const std::int16_t gu = q(-2.0 * (1.0 - kb) * kb / kg * c), gv = q(-2.0 * (1.0 - kr) * kr / kg * c);
        return {{bu, rv, bu, rv, bu, rv, bu, rv},
                {gu, gv, gu, gv, gu, gv, gu, gv},
                static_cast<std::int16_t>(std::lrint((y - 1.0) * 32768.0)),
                static_cast<std::int16_t>(std::lrint(y * 16384.0)),
                static_cast<std::int16_t>(std::lrint(full ? 0.0 : 16.0 * 64.0 * y) - 32)}; // 32: the rounding
    }
    void cuts(std::vector<Cut> &out, int step) const
    {
        const double across = static_cast<double>(from_w_) / w_;
        out.clear();
        for (int x = 0; x < (w_ + 15) / 16 * 16; x += 8)
        {
            Cut cut{};
            int first[8], second[8], f[8];
            for (int i = 0; i < 8; ++i)
            {
                const int pixel = (x + i) / step; // the column of light, or the pair of colours
                const At where = step == 1 ? at((pixel + 0.5) * across - 0.5, from_w_) : at(((2 * pixel + 1) * across - 0.5) * 0.5, (from_w_ + 1) / 2);
                first[i] = where.index * step + (x + i) % step, second[i] = where.next * step + (x + i) % step, f[i] = where.f;
            }
            cut.from = first[0] / step * step;
            for (int i = 0; i < 8; ++i)
            {
                cut.pick[2 * i] = static_cast<std::uint8_t>(first[i] - cut.from), cut.pick[2 * i + 1] = static_cast<std::uint8_t>(second[i] - cut.from);
                cut.weight[2 * i] = static_cast<std::int8_t>(64 - f[i]), cut.weight[2 * i + 1] = static_cast<std::int8_t>(f[i]);
            }
            out.push_back(cut);
        }
    }
    const std::uint8_t *line(Lines &lines, int index, const std::vector<Cut> &cuts, const std::uint8_t *from, int x0, int x1) const
    {
        using namespace simd16;
        if (from_w_ == w_ && &cuts == &light_)
            return from;
        const int slot = index % 4;
        std::uint8_t *const to = lines.data[slot];
        if (lines.index[slot] == index)
            return to;
        lines.index[slot] = index;
        if (from_w_ == w_) // each pair's place is a quarter of the way to the next one
        {
            for (int x = x0; x < x1; x += 16)
            {
                const u8x16 here = load(from + x), v = middle(here, middle(here, load(from + x + 2)));
                std::memcpy(to + x, &v, sizeof v);
            }
            if (x1 == w_)
                std::memcpy(to + w_ - 2, from + w_ - 2, 2);
            return to;
        }
        const i16x8 half = 32;
        std::uint8_t *out = to + x0 / 16 * 16;
        const Cut *const end = cuts.data() + std::min(cuts.size(), static_cast<std::size_t>((x1 + 30) / 16 * 2));
        for (const Cut *c = cuts.data() + x0 / 16 * 2; c < end; c += 2, out += 16)
        {
            const u8x16 v = bytes({weigh(pick(load(from + c[0].from), c[0].pick), c[0].weight) + half, weigh(pick(load(from + c[1].from), c[1].pick), c[1].weight) + half});
            std::memcpy(out, &v, sizeof v);
        }
        return to;
    }

    int from_w_ = 0, from_h_ = 0, w_ = 0, h_ = 0;
    std::vector<Cut> light_, colour_;
};

// A film as a picture of the interface.
class ShownFilm final : public hui::gfx::LivePicture
{
  public:
    Film film;
    // For a screen of this size, with nobody drawing.
    void fit(int screen_w, int screen_h)
    {
        screen_w_ = screen_w, screen_h_ = screen_h;
        if (film.width <= 0 || film.height <= 0)
            return;
        place_ = film_place(film.width, film.height, screen_w_, screen_h_);
        painter_.prepare(film, place_.x1 - place_.x0, place_.y1 - place_.y0);
    }
    // After film is another picture, with nobody drawing. before: the one shown until now. Where they are the
    // same (a desktop, a menu, a game's frame), what is on the screen stays.
    void prepare(const Film &before)
    {
        fit(screen_w_, screen_h_);
        ++count_;
        const bool alike = before.width == film.width && before.height == film.height && before.pitch == film.pitch && before.bt601 == film.bt601 && before.full_range == film.full_range;
        cells_ = film.cells;
        changed_.resize(film.sums.size(), 0);
        for (std::size_t i = 0; i < film.sums.size(); ++i)
            if (!alike || std::memcmp(&film.sums[i], &before.sums[i], sizeof film.sums[i]) != 0)
                changed_[i] = count_;
    }
    std::uint64_t version(const hui::gfx::Box &b) const override
    {
        const hui::gfx::Box &at = place_;
        if (at.x1 <= at.x0 || at.y1 <= at.y0 || cells_ == 0)
            return 0;
        // The cells it is made from, with a pixel more on each side: neighbours are blended. At its own size only the
        // colours are, with those to the right.
        const auto cell = [](int place, int from, int to, int size) { return std::clamp((static_cast<int>(static_cast<std::int64_t>(place - from) * size / (to - from))), 0, size - 1) / simd16::kCell; };
        const int near = at.x1 - at.x0 == film.width && at.y1 - at.y0 == film.height && (at.x0 | at.y0) % 2 == 0 ? 0 : 4;
        const int rows = static_cast<int>(changed_.size()) / cells_;
        std::uint32_t last = 0;
        for (int cy = cell(b.y0 - near, at.y0, at.y1, film.height); cy <= std::min(cell(b.y1 - 1 + near, at.y0, at.y1, film.height), rows - 1); ++cy)
            for (int cx = cell(b.x0 - near, at.x0, at.x1, film.width); cx <= cell(b.x1 + 4, at.x0, at.x1, film.width); ++cx)
                last = std::max(last, changed_[static_cast<std::size_t>(cy * cells_ + cx)]);
        return last;
    }
    // The interface gives it a place that can be a little larger than its own: black there.
    void paint(const hui::gfx::Surface &out, const hui::gfx::Box &b) const override
    {
        const hui::gfx::Box &at = place_, in = intersect(b, at);
        if (in.x0 != b.x0 || in.y0 != b.y0 || in.x1 != b.x1 || in.y1 != b.y1)
            for (int y = b.y0; y < b.y1; ++y)
                std::fill_n(out.pixels + static_cast<std::ptrdiff_t>(y) * out.stride + b.x0, b.x1 - b.x0, 0xff000000u);
        if (in.empty())
            return;
        // Whole pairs, the colours have half the pixels: from an even place, so that a pair is always inside the piece.
        const int x = in.x0 - in.x0 % 2, y = in.y0 - in.y0 % 2, left = at.x0 - at.x0 % 2, top = at.y0 - at.y0 % 2;
        const int right = std::min(in.x1 - left, painter_.width()), bottom = std::min(in.y1 - top, painter_.height());
        if (x - left < right && y - top < bottom)
            painter_.paint(film, x - left, y - top, right, bottom, [&](int row) { return out.pixels + static_cast<std::ptrdiff_t>(top + row) * out.stride + left; });
    }

  private:
    int screen_w_ = 1920, screen_h_ = 1080;
    hui::gfx::Box place_{}; // on that screen
    FilmPainter painter_;
    std::vector<std::uint32_t> changed_; // for each cell of the film: which picture changed it last
    std::uint32_t count_ = 0;
    int cells_ = 0;
};

} // namespace ps4
