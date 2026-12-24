// SPDX-License-Identifier: GPL-3.0-or-later
// Blending colours four pixels at a time, with clang's vectors (SSE on the PS4, NEON on the Mac).
// All of them compute exactly dst + (src - dst) * a / 256, with a in 0..256.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace hui::gfx::simd
{

using u8x8 = std::uint8_t __attribute__((ext_vector_type(8)));
using u16x4 = std::uint16_t __attribute__((ext_vector_type(4)));
using u16x8 = std::uint16_t __attribute__((ext_vector_type(8)));
using u32x4 = std::uint32_t __attribute__((ext_vector_type(4)));
using i32x8 = std::int32_t __attribute__((ext_vector_type(8)));
using f32x8 = float __attribute__((ext_vector_type(8)));

// Two pixels, 16 bits per channel.
inline u16x8 load(const void *from)
{
    u8x8 v;
    std::memcpy(&v, from, sizeof v);
    return __builtin_convertvector(v, u16x8);
}
inline void store(void *to, u16x8 v)
{
    const u8x8 out = __builtin_convertvector(v, u8x8);
    std::memcpy(to, &out, sizeof out);
}
inline u16x8 twice(std::uint32_t color)
{
    const std::uint32_t two[2] = {color, color};
    return load(two);
}
inline constexpr u16x8 kOpaque = {0, 0, 0, 255, 0, 0, 0, 255};

// Four pixels at once: their bytes, widened in two halves, and back as the upper byte of each (x >> 8).
using u8x16 = std::uint8_t __attribute__((ext_vector_type(16)));
inline constexpr u8x16 kOpaque4 = {0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255};
struct Four
{
    u16x8 lo, hi;
};
inline Four load4(const void *from)
{
    u8x16 v;
    std::memcpy(&v, from, sizeof v);
    return {__builtin_convertvector(v.lo, u16x8), __builtin_convertvector(v.hi, u16x8)};
}
inline void store4(void *to, u16x8 lo, u16x8 hi)
{
    const u8x16 out = __builtin_shufflevector((u8x16)lo, (u8x16)hi, 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31) | kOpaque4;
    std::memcpy(to, &out, sizeof out);
}
// dst + (src - dst) * a / 256, rounded: dst * 256 + 128 + (src - dst) * a never leaves 16 bits.
inline u16x8 towards(u16x8 dst, u16x8 src, u16x8 a) { return (dst << 8) + static_cast<std::uint16_t>(128) + (src - dst) * a; }

inline std::uint32_t blend(std::uint32_t dst, std::uint32_t src, std::uint32_t a)
{
    const std::uint32_t rb = dst & 0x00ff00ffu, g = dst & 0x0000ff00u;
    const std::uint32_t srb = src & 0x00ff00ffu, sg = src & 0x0000ff00u;
    const std::uint32_t orb = ((rb * (256 - a) + srb * a + 0x00800080u) >> 8) & 0x00ff00ffu;
    const std::uint32_t og = ((g * (256 - a) + sg * a + 0x00008000u) >> 8) & 0x0000ff00u;
    return 0xff000000u | orb | og;
}

// One colour, the same coverage.
inline void blend_span(std::uint32_t *dst, int count, std::uint32_t color, std::uint32_t a)
{
    color |= 0xff000000u;
    if (a >= 256)
    {
        using u32x16 = std::uint32_t __attribute__((ext_vector_type(16)));
        const u32x16 sixteen = color;
        for (; count >= 16; count -= 16, dst += 16)
            std::memcpy(dst, &sixteen, sizeof sixteen);
        for (; count >= 4; count -= 4, dst += 4)
            std::memcpy(dst, &sixteen, 16);
        for (; count > 0; --count)
            *dst++ = color;
        return;
    }
    if (a == 0)
        return;
    // 256 - a fits in a byte, so the bytes are multiplied as they are.
    const u8x8 keep = static_cast<std::uint8_t>(256 - a);
    const u16x8 add = twice(color) * static_cast<std::uint16_t>(a) + static_cast<std::uint16_t>(128);
    const auto step = [&](std::uint32_t *to)
    {
        u8x16 d;
        std::memcpy(&d, to, sizeof d);
        store4(to, __builtin_convertvector(d.lo, u16x8) * __builtin_convertvector(keep, u16x8) + add, __builtin_convertvector(d.hi, u16x8) * __builtin_convertvector(keep, u16x8) + add);
    };
    for (; count >= 8; count -= 8, dst += 8)
        step(dst), step(dst + 4);
    if (count >= 4)
        step(dst), count -= 4, dst += 4;
    for (; count > 0; --count, ++dst)
        *dst = blend(*dst, color, a);
}

// The same for four pixels, whose coverages are the 16-bit parts of one number.
inline Four spread4(std::uint64_t coverages)
{
    using u64x2 = std::uint64_t __attribute__((ext_vector_type(2)));
    const u16x8 v = (u16x8)(u64x2){coverages, coverages};
    return {__builtin_shufflevector(v, v, 0, 0, 0, 0, 1, 1, 1, 1), __builtin_shufflevector(v, v, 2, 2, 2, 2, 3, 3, 3, 3)};
}

// One colour, with each pixel's coverage.
inline void blend_mask(std::uint32_t *dst, int count, std::uint32_t color, const std::uint16_t *a)
{
    color |= 0xff000000u;
    const u16x8 src = twice(color);
    const u32x4 four = {color, color, color, color};
    constexpr std::uint64_t kFull = 0x0100010001000100u;
    for (; count >= 4; count -= 4, dst += 4, a += 4)
    {
        std::uint64_t all;
        std::memcpy(&all, a, sizeof all);
        if (all == 0)
            continue;
        if (all == kFull)
        {
            std::memcpy(dst, &four, sizeof four);
            continue;
        }
        const Four d = load4(dst), at = spread4(all);
        store4(dst, towards(d.lo, src, at.lo), towards(d.hi, src, at.hi));
    }
    for (; count > 0; --count, ++dst, ++a)
        if (*a != 0)
            *dst = blend(*dst, color, *a);
}

// The same, all of it fainter: all of 256, below 256.
inline void blend_mask(std::uint32_t *dst, int count, std::uint32_t color, const std::uint16_t *a, std::uint32_t all)
{
    if (all >= 256)
        return blend_mask(dst, count, color, a);
    color |= 0xff000000u;
    const u16x8 src = twice(color);
    for (; count >= 4; count -= 4, dst += 4, a += 4)
    {
        u16x4 cover;
        std::memcpy(&cover, a, sizeof cover);
        cover = (cover * static_cast<std::uint16_t>(all) + static_cast<std::uint16_t>(128)) >> 8;
        std::uint64_t four;
        std::memcpy(&four, &cover, sizeof four);
        if (four == 0)
            continue;
        const Four d = load4(dst), at = spread4(four);
        store4(dst, towards(d.lo, src, at.lo), towards(d.hi, src, at.hi));
    }
    for (; count > 0; --count, ++dst, ++a)
        if (const std::uint32_t cover = (*a * all + 128u) >> 8; cover != 0)
            *dst = blend(*dst, color, cover);
}

// The same with black, as shadows are: a third fewer steps.
inline void darken(std::uint32_t *dst, int count, const std::uint16_t *a, std::uint32_t all)
{
    for (; count >= 4; count -= 4, dst += 4, a += 4)
    {
        u16x4 cover;
        std::memcpy(&cover, a, sizeof cover);
        cover = static_cast<std::uint16_t>(256) - ((cover * static_cast<std::uint16_t>(all) + static_cast<std::uint16_t>(128)) >> 8);
        std::uint64_t four;
        std::memcpy(&four, &cover, sizeof four);
        const Four d = load4(dst), keep = spread4(four);
        store4(dst, d.lo * keep.lo + static_cast<std::uint16_t>(128), d.hi * keep.hi + static_cast<std::uint16_t>(128));
    }
    for (; count > 0; --count, ++dst, ++a)
        *dst = blend(*dst, 0xff000000u, (*a * all + 128u) >> 8);
}

// Different colours and coverages.
inline void blend_colors(std::uint32_t *dst, int count, const std::uint32_t *src, const std::uint16_t *a)
{
    for (; count >= 4; count -= 4, dst += 4, src += 4, a += 4)
    {
        std::uint64_t all;
        std::memcpy(&all, a, sizeof all);
        if (all == 0)
            continue;
        const Four d = load4(dst), s = load4(src), at = spread4(all);
        store4(dst, towards(d.lo, s.lo, at.lo), towards(d.hi, s.hi, at.hi));
    }
    for (; count > 0; --count, ++dst, ++src, ++a)
        *dst = blend(*dst, *src, *a);
}

// Between two neighbouring pixels of src, for each column: at[i] is the first, weights[i] = {256-f x4, f x4}.
inline void stretch(std::uint32_t *out, int count, const std::uint32_t *src, const int *at, const u16x8 *weights)
{
    int i = 0;
    for (; i + 2 <= count; i += 2)
    {
        const u16x8 p = load(src + at[i]) * weights[i], q = load(src + at[i + 1]) * weights[i + 1];
        u16x8 sum;
        sum.lo = p.lo + p.hi;
        sum.hi = q.lo + q.hi;
        store(out + i, sum >> 8);
    }
    if (i < count)
    {
        const u16x8 p = load(src + at[i]) * weights[i];
        const auto one = __builtin_convertvector((p.lo + p.hi) >> 8, std::uint8_t __attribute__((ext_vector_type(4))));
        std::memcpy(out + i, &one, 4);
    }
}

// Between two rows: a + (b - a) * f / 256.
inline void mix_rows(std::uint32_t *out, int count, const std::uint32_t *a, const std::uint32_t *b, std::uint32_t f)
{
    const u16x8 wb = static_cast<std::uint16_t>(f), wa = static_cast<std::uint16_t>(256 - f);
    int i = 0;
    for (; i + 2 <= count; i += 2)
        store(out + i, (load(a + i) * wa + load(b + i) * wb) >> 8);
    if (i < count)
    {
        std::uint32_t last[4] = {a[i], 0, b[i], 0}, mixed[2];
        store(mixed, (load(last) * wa + load(last + 2) * wb) >> 8);
        out[i] = mixed[0];
    }
}

} // namespace hui::gfx::simd
