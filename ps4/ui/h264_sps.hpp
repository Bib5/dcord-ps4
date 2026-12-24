// SPDX-License-Identifier: GPL-3.0-or-later
// The header of an H.264 stream (SPS; H.264 7.3.2.1.1 and E.1.1): how large the picture is, what is
// visible of it and how the colours are written. It comes from someone else, so nothing in it is trusted.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ps4
{

struct Sps
{
    int coded_width = 0, coded_height = 0;
    int left = 0, top = 0, width = 0, height = 0; // what is visible of the coded picture
    int references = 0;                           // how many earlier pictures have to be kept
    int level = 42;                               // how much work it can be, ten times the number of the standard
    bool full_range = false, bt601 = false;

    bool operator==(const Sps &) const = default;
};

namespace detail
{
class Bits
{
  public:
    explicit Bits(const std::vector<std::uint8_t> &bytes) : bytes_(bytes) {}
    std::uint32_t get(int n)
    {
        std::uint32_t v = 0;
        for (; n > 0; --n, ++at_)
        {
            if (at_ / 8 >= bytes_.size())
                return bad = true, 0;
            v = v << 1 | (bytes_[at_ / 8] >> (7 - at_ % 8) & 1u);
        }
        return v;
    }
    std::uint32_t ue()
    {
        int zeros = 0;
        while (get(1) == 0)
            if (bad || ++zeros > 31)
                return bad = true, 0;
        return (1u << zeros) - 1 + get(zeros);
    }
    std::int32_t se()
    {
        const std::uint32_t v = ue();
        return (v & 1) != 0 ? static_cast<std::int32_t>(v / 2 + 1) : -static_cast<std::int32_t>(v / 2);
    }
    bool bad = false;

  private:
    const std::vector<std::uint8_t> &bytes_;
    std::size_t at_ = 0;
};
} // namespace detail

// The first SPS in this picture (Annex B). False when there is none, or it cannot be used.
inline bool read_sps(const std::uint8_t *au, std::size_t size, Sps &out)
{
    std::size_t at = 0;
    while (at + 4 < size && !(au[at] == 0 && au[at + 1] == 0 && au[at + 2] == 1 && (au[at + 3] & 31) == 7))
        ++at;
    if (at + 4 >= size)
        return false;
    std::vector<std::uint8_t> bytes; // without the 3 bytes added so that it does not look like a start code
    for (std::size_t i = at + 4, zeros = 0; i < size && bytes.size() < 512; ++i)
    {
        if (zeros >= 2 && au[i] == 1)
            break;
        if (zeros >= 2 && au[i] == 3)
        {
            zeros = 0;
            continue;
        }
        bytes.push_back(au[i]);
        zeros = au[i] == 0 ? zeros + 1 : 0;
    }
    detail::Bits b(bytes);
    const std::uint32_t profile = b.get(8);
    b.get(8);
    const std::uint32_t level = b.get(8);
    b.ue();
    std::uint32_t chroma = 1;
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44)
    {
        chroma = b.ue();
        if (chroma != 1 || b.ue() != 0 || b.ue() != 0) // the decoder knows only 4:2:0 at 8 bits
            return false;
        b.get(1);
        if (b.get(1) != 0)
            for (int i = 0; i < 8; ++i)
                if (b.get(1) != 0)
                    for (int j = 0, last = 8, next = 8; j < (i < 6 ? 16 : 64) && next != 0 && !b.bad; ++j)
                    {
                        next = static_cast<int>((static_cast<std::int64_t>(last) + b.se() + 256) & 255);
                        last = next != 0 ? next : last;
                    }
    }
    b.ue();
    const std::uint32_t order = b.ue();
    if (order == 0)
        b.ue();
    else if (order == 1)
    {
        b.get(1), b.se(), b.se();
        for (std::uint32_t i = 0, n = b.ue(); i < n && !b.bad; ++i)
            b.se();
    }
    const std::uint32_t references = b.ue();
    b.get(1);
    const std::uint32_t across = b.ue(), down = b.ue(); // in blocks of 16, minus one
    const bool whole = b.get(1) != 0;                   // whole pictures, not fields
    if (b.bad || across > 511 || down > 511 || references > 16)
        return false;
    Sps s;
    s.references = static_cast<int>(references), s.level = static_cast<int>(level);
    s.coded_width = static_cast<int>(across + 1) * 16;
    s.coded_height = static_cast<int>(down + 1) * (whole ? 16 : 32);
    if (!whole)
        b.get(1);
    b.get(1);
    std::uint32_t crop[4] = {};
    if (b.get(1) != 0)
        for (std::uint32_t &c : crop)
            c = std::min(b.ue(), 8192u) * 2;
    if (!whole)
        crop[2] *= 2, crop[3] *= 2;
    s.left = static_cast<int>(crop[0]), s.top = static_cast<int>(crop[2]);
    s.width = s.coded_width - s.left - static_cast<int>(crop[1]);
    s.height = s.coded_height - s.top - static_cast<int>(crop[3]);
    s.bt601 = s.height < 720; // as long as the stream does not say otherwise
    if (b.bad || s.width < 16 || s.height < 16)
        return false;
    if (b.get(1) != 0) // VUI
    {
        if (b.get(1) != 0 && b.get(8) == 255)
            b.get(32);
        if (b.get(1) != 0)
            b.get(1);
        if (b.get(1) != 0)
        {
            b.get(3);
            const bool full = b.get(1) != 0;
            std::uint32_t matrix = 2;
            if (b.get(1) != 0)
                b.get(16), matrix = b.get(8);
            if (!b.bad)
            {
                s.full_range = full;
                if (matrix != 2)
                    s.bt601 = matrix == 4 || matrix == 5 || matrix == 6;
            }
        }
    }
    out = s;
    return true;
}

} // namespace ps4
