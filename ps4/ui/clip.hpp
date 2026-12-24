// SPDX-License-Identifier: GPL-3.0-or-later
// A video from a message: comes from the core into a file, and plays while the rest still comes.
// The sound sets the pace; the pictures follow it.
#pragma once

#include "audio/stream_ring.hpp"
#include "film.hpp"
#include "h264_sps.hpp"
#include "mp4.hpp"
#include "video_dec.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct OpusDecoder;

namespace ps4
{

class Clip
{
  public:
    // file: where the clip is kept while it is open.
    Clip(VideoDecoder &decoder, hui::audio::StreamRing &ring, std::string file);
    ~Clip();

    // On the player's thread, until stopped() or something is wrong: then why. fd: the clip's bytes,
    // size: how many (0: not known). show takes the picture and gives back another one's memory.
    std::string play(int fd, std::uint64_t size, const std::function<bool()> &stopped, const std::function<void(Film &)> &show);

    struct Now
    {
        double at = 0.0, length = 0.0; // seconds
        float loaded = 0.0f;           // 0..1
        bool paused = false, waiting = false, ended = false;
    };
    // From the interface's thread.
    Now now() const;
    void toggle() { ++toggles_; }
    void seek(double by) { seek_by_ += static_cast<std::int64_t>(by * 1e6); }
    void hold(bool hidden) { hidden_ = hidden; } // the app is not on the screen
    void reset();

  private:
    struct Frame
    {
        Film film;
        std::int64_t time = 0;
    };
    class Resampler
    {
      public:
        void open(int rate);
        void reset();
        void add(const float *stereo, std::size_t frames, std::vector<float> &out);

      private:
        static constexpr int kPhases = 256;
        int taps_ = 0;
        double step_ = 1.0, at_ = 0.0;
        std::vector<float> table_, kept_;
    };

    bool read(std::uint64_t at, void *to, std::size_t size) const;
    bool here(const Mp4::Sample &s) const { return s.at + s.size <= have_; }
    std::string begin();
    void go_to(std::int64_t time);
    void rewind_sound();
    void silence(std::size_t frames, std::int64_t from);
    std::size_t to_hear() const { return std::min(ring_.available(), written_); } // what was thrown away can still be in the ring
    void feed_sound();
    std::string feed_pictures(const std::function<void(Film &)> &show);
    void add_picture(const Picture &p);
    std::int64_t clock();
    void close();

    VideoDecoder &decoder_;
    hui::audio::StreamRing &ring_;
    const std::string path_;

    // Of the player's thread.
    int file_ = -1;
    std::uint64_t have_ = 0, tried_ = 0;
    bool whole_ = false, open_ = false;
    Mp4 mp4_;
    Sps sps_;
    std::vector<std::int64_t> earliest_; // of the pictures from this one on, in the order of decoding
    std::size_t picture_ = 0, sound_ = 0;
    std::vector<std::int64_t> inside_; // given to the decoder, not back yet
    std::vector<Frame> ready_;         // by time
    std::vector<Film> spare_;
    std::vector<std::uint8_t> raw_, au_;
    bool flushed_ = false, need_key_ = true, catching_ = true, shown_any_ = false;
    std::int64_t from_ = 0; // after a jump: what is earlier is not shown
    void *aac_ = nullptr;
    OpusDecoder *opus_ = nullptr;
    Resampler resampler_;
    std::vector<float> pcm_;
    std::int64_t sound_end_ = 0; // the time in the clip where what is in the ring ends
    std::size_t written_ = 0;
    std::int64_t clock_ = 0, clock_at_ = 0;
    bool stopped_clock_ = true;
    int decoded_ = 0, lost_ = 0, late_ = 0;
    std::int64_t decode_us_ = 0;

    // Shared.
    std::atomic<std::int64_t> at_{0}, length_{0}, seek_by_{0};
    std::atomic<std::uint64_t> loaded_{0}, size_{0};
    std::atomic<int> toggles_{0};
    std::atomic<bool> paused_{false}, waiting_{true}, ended_{false}, hidden_{false};
};

} // namespace ps4
