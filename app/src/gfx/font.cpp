// ps5-homebrew-ui - Baked SDF font: loading, measuring and glyph layout.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gfx/font.hpp"

#include "gfx/shaper.hpp"

#include <algorithm>
#include <cstring>

namespace hui::gfx
{

namespace ff = font_format;

std::uint32_t next_codepoint(std::string_view text, std::size_t *index)
{
    const auto byte = [&](std::size_t at) { return static_cast<unsigned char>(text[at]); };
    const std::size_t i = *index;
    const unsigned char lead = byte(i);
    int length = 1;
    std::uint32_t value = lead;
    if (lead >= 0xf0 && lead < 0xf8)
    {
        length = 4;
        value = lead & 0x07u;
    }
    else if (lead >= 0xe0)
    {
        length = 3;
        value = lead & 0x0fu;
    }
    else if (lead >= 0xc0)
    {
        length = 2;
        value = lead & 0x1fu;
    }
    else if (lead >= 0x80)
    {
        *index = i + 1;
        return 0xfffd;
    }
    if (i + static_cast<std::size_t>(length) > text.size())
    {
        *index = text.size();
        return 0xfffd;
    }
    for (int k = 1; k < length; ++k)
    {
        const unsigned char continuation = byte(i + static_cast<std::size_t>(k));
        if ((continuation & 0xc0u) != 0x80u)
        {
            *index = i + 1;
            return 0xfffd;
        }
        value = (value << 6) | (continuation & 0x3fu);
    }
    *index = i + static_cast<std::size_t>(length);
    return value;
}

void next_cluster(std::string_view text, std::size_t *index)
{
    std::uint32_t previous = next_codepoint(text, index);
    while (*index < text.size())
    {
        std::size_t probe = *index;
        const std::uint32_t next = next_codepoint(text, &probe);
        if (!Shaper::joins(previous, next))
            break;
        *index = probe;
        previous = next;
    }
}

bool Font::load(std::string_view data)
{
    error_.clear();
    if (data.size() < sizeof(ff::Header))
    {
        error_ = "font too small";
        return false;
    }
    std::memcpy(&header_, data.data(), sizeof(header_));
    if (header_.magic != ff::kMagic || header_.version != ff::kVersion ||
        header_.pixel_size <= 0.0f)
    {
        error_ = "not a huifont v1";
        return false;
    }
    const std::size_t glyph_bytes =
        static_cast<std::size_t>(header_.glyph_count) * sizeof(ff::Glyph);
    const std::size_t kern_bytes = static_cast<std::size_t>(header_.kern_count) * sizeof(ff::Kern);
    const std::size_t atlas_bytes = static_cast<std::size_t>(header_.atlas_width) *
                                    static_cast<std::size_t>(header_.atlas_height);
    if (data.size() != sizeof(ff::Header) + glyph_bytes + kern_bytes + atlas_bytes)
    {
        error_ = "font size mismatch";
        return false;
    }
    const char *cursor = data.data() + sizeof(ff::Header);
    // A font may have no glyphs or (monospaced faces) no kerning pairs.
    glyphs_.resize(header_.glyph_count);
    if (glyph_bytes != 0)
        std::memcpy(glyphs_.data(), cursor, glyph_bytes);
    cursor += glyph_bytes;
    kerns_.resize(header_.kern_count);
    if (kern_bytes != 0)
        std::memcpy(kerns_.data(), cursor, kern_bytes);
    cursor += kern_bytes;
    atlas_.assign(reinterpret_cast<const std::uint8_t *>(cursor),
                  reinterpret_cast<const std::uint8_t *>(cursor) + atlas_bytes);
    for (const ff::Glyph &glyph : glyphs_)
    {
        if (glyph.x + glyph.w > header_.atlas_width || glyph.y + glyph.h > header_.atlas_height)
        {
            error_ = "glyph outside atlas";
            return false;
        }
    }
    ascii_.fill(-1);
    ascii_kerns_.assign(kerns_.empty() ? 0 : kAscii * kAscii, 0.0f);
    for (std::size_t i = glyphs_.size(); i-- > 0;)
        if (glyphs_[i].codepoint < kAscii)
            ascii_[glyphs_[i].codepoint] = static_cast<std::int32_t>(i);
    for (std::size_t i = kerns_.size(); i-- > 0;)
        if (kerns_[i].first < kAscii && kerns_[i].second < kAscii)
            ascii_kerns_[kerns_[i].first * kAscii + kerns_[i].second] = kerns_[i].amount;
    return true;
}

const ff::Glyph *Font::find(std::uint32_t codepoint) const
{
    if (codepoint < kAscii && !glyphs_.empty())
        return ascii_[codepoint] < 0 ? nullptr : &glyphs_[static_cast<std::size_t>(ascii_[codepoint])];
    const auto it =
        std::lower_bound(glyphs_.begin(), glyphs_.end(), codepoint,
                         [](const ff::Glyph &g, std::uint32_t c) { return g.codepoint < c; });
    return it != glyphs_.end() && it->codepoint == codepoint ? &*it : nullptr;
}

float Font::kern(std::uint32_t first, std::uint32_t second) const
{
    if (first < kAscii && second < kAscii)
        return ascii_kerns_.empty() ? 0.0f : ascii_kerns_[first * kAscii + second];
    const auto it = std::lower_bound(
        kerns_.begin(), kerns_.end(), std::make_pair(first, second),
        [](const ff::Kern &k, const std::pair<std::uint32_t, std::uint32_t> &key)
        { return k.first != key.first ? k.first < key.first : k.second < key.second; });
    return it != kerns_.end() && it->first == first && it->second == second ? it->amount : 0.0f;
}

std::string Font::fit(std::string_view text, float size, float max_width, float tracking) const
{
    if (measure(text, size, tracking) <= max_width)
        return std::string(text);
    constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
    const std::string_view mark = has_glyph(0x2026) ? kEllipsis : std::string_view("...");
    std::string best;
    for (std::size_t index = 0; index < text.size();)
    {
        const std::size_t start = index;
        next_cluster(text, &index);
        std::string candidate(text.substr(0, start));
        while (!candidate.empty() && candidate.back() == ' ')
            candidate.pop_back();
        candidate.append(mark);
        if (measure(candidate, size, tracking) > max_width)
            break;
        best = std::move(candidate);
    }
    return best;
}

bool Font::has_glyph(std::uint32_t codepoint) const
{
    return has_baked(codepoint) || (shaper_ != nullptr && shaper_->face_for(codepoint) >= 0);
}

bool Font::has_baked(std::uint32_t codepoint) const
{
    if (find(codepoint) != nullptr)
        return true;
    for (const Fallback &fallback : fallbacks_)
    {
        if (fallback.face->find(codepoint) != nullptr)
            return true;
    }
    return false;
}

// Joiners, direction marks, variation selectors and the blank letters that empty names are made of.
static bool invisible(std::uint32_t c)
{
    return c == 0xad || c == 0x34f || c == 0x61c || c == 0x115f || c == 0x1160 || (c >= 0x17b4 && c <= 0x17b5) || (c >= 0x180b && c <= 0x180f) ||
           (c >= 0x200b && c <= 0x200f) || (c >= 0x2028 && c <= 0x202e) || (c >= 0x2060 && c <= 0x206f) || c == 0x3164 || (c >= 0xfe00 && c <= 0xfe0f) ||
           c == 0xfeff || c == 0xffa0 || (c >= 0xe0000 && c <= 0xe0fff);
}

Font::Resolved Font::resolve(std::uint32_t *codepoint) const
{
    if (const ff::Glyph *glyph = find(*codepoint))
        return {this, glyph, 0};
    for (const Fallback &fallback : fallbacks_)
    {
        if (const ff::Glyph *glyph = fallback.face->find(*codepoint))
            return {fallback.face, glyph, fallback.texture};
    }
    if (invisible(*codepoint))
        return {};
    *codepoint = '?';
    return {this, find('?'), 0};
}

float Font::walk(std::string_view text, float x, float y, float size, float tracking,
                 std::vector<GlyphQuad> *quads, bool *baked) const
{
    float pen = x;
    std::uint32_t previous = 0;
    const Font *previous_face = nullptr;
    int glyphs = 0;
    for (std::size_t index = 0; index < text.size();)
    {
        const std::size_t start = index;
        const unsigned char byte = static_cast<unsigned char>(text[index]);
        const ff::Glyph *const plain = byte < kAscii ? find(byte) : nullptr; // nearly every letter
        std::uint32_t codepoint = plain != nullptr ? (++index, byte) : next_codepoint(text, &index);
        if (baked != nullptr && plain == nullptr && !has_baked(codepoint))
            *baked = false;
        // A run the baked faces lack goes to the shaper whole: its letters
        // join and reorder, so they are laid out together.
        const int shaped = plain == nullptr && shaper_ != nullptr && !has_baked(codepoint) ? shaper_->face_for(codepoint, own_face_) : -1;
        if (shaped >= 0)
        {
            for (std::size_t probe = index; probe < text.size();)
            {
                const std::uint32_t next = next_codepoint(text, &probe);
                if (has_baked(next) || !shaper_->covers(shaped, next))
                    break;
                index = probe;
            }
            if (glyphs++ > 0)
                pen += tracking;
            pen += shaper_->shape(shaped, text.substr(start, index - start), pen, y, size, quads);
            previous = 0;
            previous_face = nullptr;
            continue;
        }
        const Resolved resolved = plain != nullptr ? Resolved{this, plain, 0} : resolve(&codepoint);
        const ff::Glyph *glyph = resolved.glyph;
        if (glyph == nullptr)
            continue;
        if (glyphs++ > 0)
            pen += tracking;
        const ff::Header &face = resolved.face->header_;
        const float scale = size / face.pixel_size;
        // Each face has metrics of its own; pairs are kerned within one face.
        if (previous != 0 && previous_face == resolved.face)
            pen += resolved.face->kern(previous, codepoint) * scale;
        if (quads != nullptr && glyph->w > 0 && glyph->h > 0)
        {
            const float inverse_w = 1.0f / static_cast<float>(face.atlas_width);
            const float inverse_h = 1.0f / static_cast<float>(face.atlas_height);
            GlyphQuad quad;
            quad.x0 = pen + glyph->offset_x * scale;
            quad.y0 = y + glyph->offset_y * scale;
            quad.x1 = quad.x0 + static_cast<float>(glyph->w) * scale;
            quad.y1 = quad.y0 + static_cast<float>(glyph->h) * scale;
            quad.u0 = static_cast<float>(glyph->x) * inverse_w;
            quad.v0 = static_cast<float>(glyph->y) * inverse_h;
            quad.u1 = static_cast<float>(glyph->x + glyph->w) * inverse_w;
            quad.v1 = static_cast<float>(glyph->y + glyph->h) * inverse_h;
            quad.texture = resolved.texture;
            quad.range = resolved.face->sdf_range(size);
            quads->push_back(quad);
        }
        pen += glyph->advance * scale;
        previous = codepoint;
        previous_face = resolved.face;
    }
    return pen - x;
}

float Font::measure(std::string_view text, float size, float tracking) const
{
    return walk(text, 0.0f, 0.0f, size, tracking, nullptr);
}

float Font::layout(std::string_view text, float x, float y, float size, Align align,
                   std::vector<GlyphQuad> &quads, float tracking) const
{
    return line(text, x, y, size, tracking, align, quads);
}

float Font::line(std::string_view text, float x, float y, float size, float tracking, Align align,
                 std::vector<GlyphQuad> &quads) const
{
    const auto from = [&](float width) { return align == Align::center ? x - width * 0.5f : align == Align::right ? x - width : x; };
    std::uint32_t how[2];
    std::memcpy(how, &size, 4), std::memcpy(how + 1, &tracking, 4);
    const std::uint64_t key = (std::hash<std::string_view>{}(text) ^ (static_cast<std::uint64_t>(how[0]) << 32 | how[1])) * 0x9e3779b97f4a7c15u;
    auto at = lines_.find(key);
    if (at == lines_.end())
    {
        Line fresh;
        bool baked = true;
        fresh.width = walk(text, 0.0f, 0.0f, size, tracking, &fresh.quads, &baked);
        if (!baked) // some are drawn when they are first wanted, into an atlas that is emptied now and then
        {
            walk(text, from(fresh.width), y, size, tracking, &quads);
            return fresh.width;
        }
        if (lines_quads_ > 1u << 13) // a third of a MB
            lines_.clear(), lines_quads_ = 0;
        lines_quads_ += fresh.quads.size();
        at = lines_.emplace(key, std::move(fresh)).first;
    }
    const float pen = from(at->second.width);
    for (GlyphQuad q : at->second.quads)
    {
        q.x0 += pen, q.x1 += pen, q.y0 += y, q.y1 += y;
        quads.push_back(q);
    }
    return at->second.width;
}

std::vector<std::string> Font::wrap(std::string_view text, float size, float max_width) const
{
    if (shaper_ != nullptr && shaper_->brought() != wrapped_with_)
        wrapped_.clear(), wrapped_with_ = shaper_->brought();
    std::string key = std::to_string(static_cast<int>(size * 4)) + '|' + std::to_string(static_cast<int>(max_width)) +
                      '|' + std::string(text);
    if (const auto found = wrapped_.find(key); found != wrapped_.end())
        return found->second;
    if (wrapped_.size() > 2048) // shortcut: dropped wholesale; an LRU if it churns
        wrapped_.clear();
    return wrapped_.emplace(std::move(key), wrap_uncached(text, size, max_width)).first->second;
}

std::vector<std::string> Font::wrap_uncached(std::string_view text, float size, float max_width) const
{
    std::vector<std::string> lines;
    std::string line;
    std::size_t index = 0;
    while (index <= text.size())
    {
        const std::size_t newline = text.find('\n', index);
        const std::string_view paragraph = text.substr(
            index, newline == std::string_view::npos ? std::string_view::npos : newline - index);
        std::size_t word_start = 0;
        line.clear();
        while (word_start <= paragraph.size())
        {
            std::size_t word_end = paragraph.find(' ', word_start);
            if (word_end == std::string_view::npos)
                word_end = paragraph.size();
            const std::string_view word = paragraph.substr(word_start, word_end - word_start);
            std::string candidate =
                line.empty() ? std::string(word) : line + " " + std::string(word);
            if (measure(candidate, size) <= max_width)
            {
                line = std::move(candidate);
            }
            else
            {
                if (!line.empty())
                    lines.push_back(line);
                // The word starts a line of its own. One wider than the line
                // gives up as many code points as fit, line after line.
                std::size_t start = 0;
                while (measure(word.substr(start), size) > max_width)
                {
                    std::size_t end = start;
                    next_cluster(word, &end);
                    for (std::size_t next = end; next < word.size(); end = next)
                    {
                        next_cluster(word, &next);
                        if (measure(word.substr(start, next - start), size) > max_width)
                            break;
                    }
                    if (end >= word.size())
                        break;
                    lines.emplace_back(word.substr(start, end - start));
                    start = end;
                }
                line.assign(word.substr(start));
            }
            word_start = word_end + 1;
        }
        lines.push_back(line);
        if (newline == std::string_view::npos)
            break;
        index = newline + 1;
    }
    return lines;
}

} // namespace hui::gfx
