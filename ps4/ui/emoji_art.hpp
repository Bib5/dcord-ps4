// SPDX-License-Identifier: GPL-3.0-or-later
// The emoji, decoded only when they show up (emoji_pack.cpp makes the file). All at once they would
// take 17.7 MB and need a 4.7 MB picture decoded at every start.
#pragma once

#include "app/concept.hpp"
#include "discord/emoji.hpp"
#include "gfx/gl_batch.hpp"

#include <webp/decode.h>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ps4
{

class EmojiArt
{
  public:
    explicit EmojiArt(hui::gfx::GlBatch &batch, int per_frame = 40) : batch_(batch), per_frame_(per_frame) {}

    ~EmojiArt()
    {
        if (fd_ >= 0)
            ::close(fd_);
    }

    bool load(const std::string &path)
    {
        fd_ = ::open(path.c_str(), O_RDONLY);
        std::vector<std::uint32_t> ends(discord::kEmojiCount + 1);
        if (fd_ >= 0 && ::read(fd_, ends.data(), kHead) == static_cast<ssize_t>(kHead) && ::lseek(fd_, 0, SEEK_END) == static_cast<off_t>(kHead + ends.back()) &&
            std::is_sorted(ends.begin(), ends.end()))
            ends_ = std::move(ends);
        return !ends_.empty();
    }

    // The texture of an emoji; 0 if its turn has not come: update() says that one more frame is needed.
    std::uint32_t get(int at)
    {
        const auto [cell, fresh] = cells_.try_emplace(at);
        cell->second.used = turn_;
        if (cell->second.texture != 0 || ends_.empty())
            return cell->second.texture;
        if (made_ >= per_frame_)
            return missing_ = true, 0;
        ++made_;
        constexpr int kSide = discord::kEmojiCell;
        std::vector<std::uint32_t> pixels(kSide * kSide + 1, 0);
        const std::uint32_t from = ends_[static_cast<std::size_t>(at)], size = ends_[static_cast<std::size_t>(at) + 1] - from;
        std::vector<std::uint8_t> packed(size);
        if (::lseek(fd_, static_cast<off_t>(kHead + from), SEEK_SET) >= 0 && ::read(fd_, packed.data(), size) == static_cast<ssize_t>(size) &&
            WebPDecodeRGBAInto(packed.data(), size, reinterpret_cast<std::uint8_t *>(pixels.data()), kSide * kSide * 4, kSide * 4) != nullptr)
            cell->second.texture = batch_.adopt_texture(kSide, kSide, std::move(pixels));
        return cell->second.texture;
    }

    // Between frames. True if the last one was left without some emoji.
    bool update()
    {
        made_ = 0;
        ++turn_;
        for (auto it = cells_.begin(); cells_.size() > kKept && it != cells_.end();) // those on the screen stay
            if (turn_ - it->second.used > 2)
            {
                if (it->second.texture != 0)
                    batch_.destroy_texture(it->second.texture);
                it = cells_.erase(it);
            }
            else
                ++it;
        return std::exchange(missing_, false);
    }

  private:
    static constexpr std::size_t kHead = (discord::kEmojiCount + 1) * 4;
    static constexpr std::size_t kKept = 256; // 2,4 MB
    struct Cell
    {
        std::uint32_t texture = 0;
        unsigned used = 0;
    };

    hui::gfx::GlBatch &batch_;
    const int per_frame_;
    int fd_ = -1;
    std::vector<std::uint32_t> ends_; // the start of the file: where each one ends
    std::unordered_map<int, Cell> cells_;
    unsigned turn_ = 0;
    int made_ = 0;
    bool missing_ = false;
};

} // namespace ps4
