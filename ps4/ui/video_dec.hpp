// SPDX-License-Identifier: GPL-3.0-or-later
// The console's H.264 decoder (libSceVideodec2).
#pragma once

#include "h264_sps.hpp"
#include "nv12.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace ps4
{

class VideoDecoder
{
  public:
    enum class Result
    {
        picture,
        later,  // the picture comes with the next one
        failed, // from here on a key picture is needed
    };

    VideoDecoder() = default;
    VideoDecoder(const VideoDecoder &) = delete;
    VideoDecoder &operator=(const VideoDecoder &) = delete;
    ~VideoDecoder() { close(); }

    // For the stream with this header. False when the console cannot decode it (the log says why).
    // largest: the most bytes a picture has, when it is known.
    bool open(const Sps &sps, std::size_t largest = 0);
    void close();
    bool is_open() const { return decoder_ != nullptr; }
    // A whole picture (Annex B), and when it is shown. out stays valid until the next call; it can be an earlier one.
    Result decode(const std::uint8_t *au, std::size_t size, Picture &out, std::int64_t time = 0);
    // At the end: the pictures still inside, one a call, then `later`.
    Result flush(Picture &out);
    // The next one is a key picture from elsewhere.
    void restart();

    // The console wants a sign after each frame of a program that uses the video card.
    static void frame_done();

  private:
    struct Block
    {
        void *at = nullptr;
        std::int64_t physical = 0;
        std::size_t size = 0;
    };
    static constexpr int kInputs = 3, kOutputs = 4; // as many of them as the pictures in progress need
    bool start(bool roomy);
    bool allocate(Block &block, std::size_t size, std::size_t align, int kind, const char *what);

    Sps sps_;
    void *decoder_ = nullptr, *queue_ = nullptr;
    Block compute_, cpu_, gpu_, shared_, inputs_[kInputs], outputs_[kOutputs];
    int input_ = 0, output_ = 0, in_use_ = 1; // in_use_: pictures in progress
    std::size_t largest_ = 0;
    bool roomy_ = false, worked_ = false; // opened with more than the header asks for; it has given a picture
    Result take(const void *output, const void *target, Picture &out);
    int logged_ = 0;
};

} // namespace ps4
