// SPDX-License-Identifier: GPL-3.0-or-later
// Someone's stream, on the screen: a thread takes it from the core (watch.h), decodes it and leaves it
// ready to draw; the sound goes to the mixer.
#pragma once

#include "audio/stream_ring.hpp"
#include "clip.hpp"
#include "discord/stream_view.hpp"
#include "gfx/gl_batch.hpp"
#include "film.hpp"
#include "video_dec.hpp"

#include <pthread.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct OpusDecoder;

namespace ps4
{

class Stream final : public discord::StreamView
{
  public:
    // open: a request to the core; returns the connection, with the answer's header already read, or -1.
    using Open = std::function<int(const std::string &path)>;
    // clip: the same, for a clip by its address. folder: where a clip is kept while it is open.
    Stream(Open open, Open clip, hui::gfx::GlBatch &batch, const std::string &folder);
    ~Stream() override;

    void watch(const std::string &user_id) override;
    void play(const std::string &url, std::uint64_t bytes) override;
    void toggle() override { clip_.toggle(); }
    void seek(double seconds) override { clip_.seek(seconds); }
    Now now() const override;

    // From the interface's thread, between frames: takes the last picture. True if it is another one.
    bool update();
    // The picture that the interface draws in now().texture, and the size of the screen it is for.
    const Film &film() const { return front_.film; }
    void fit(int width, int height) { front_.fit(width, height); }
    // With the app in the background we do not keep the stream; on return it starts again by itself.
    void set_visible(bool visible);
    void set_deaf(bool deaf) { deaf_ = deaf; }
    hui::audio::StreamRing &playback() { return ring_; }

  private:
    void run();
    bool follow(int fd, unsigned request); // true if we learned how it ended
    bool read_all(int fd, void *to, std::size_t size, unsigned request);
    bool picture(const std::vector<std::uint8_t> &au, bool key, unsigned request);
    void sound(const std::vector<std::uint8_t> &packet);
    void finish(unsigned request, State state, const std::string &why);

    const Open open_, open_clip_;
    hui::gfx::GlBatch &batch_;
    hui::audio::StreamRing ring_{1u << 15};
    std::atomic<bool> deaf_{false};
    pthread_t thread_{};
    bool started_ = false;

    mutable std::mutex lock_;
    std::condition_variable wake_;
    std::string wanted_;
    bool clip_wanted_ = false; // wanted_ is a clip's address, not a user
    std::uint64_t clip_bytes_ = 0;
    Now now_;                          // the texture belongs to the interface's thread
    Film ready_; // the last picture, not taken yet
    std::atomic<bool> news_{false}; // for update(): there may be something for it
    bool fresh_ = false, visible_ = true;
    std::atomic<unsigned> request_{0}; // goes up at every change; what belongs to another one stops
    std::atomic<bool> closing_{false};

    ShownFilm front_; // of the interface's thread

    // Of the thread.
    VideoDecoder decoder_;
    Clip clip_;
    Sps sps_;
    OpusDecoder *opus_ = nullptr;
    Film back_;
    std::vector<float> pcm_;
    bool need_key_ = true;
    int too_big_ = 0;            // how many times we asked for a smaller one
    std::int64_t too_big_us_ = 0; // and when
    struct
    {
        std::int64_t since = 0, decode = 0, worst = 0, convert = 0;
        int pictures = 0, failed = 0, sounds = 0;
    } spent_;
};

} // namespace ps4
