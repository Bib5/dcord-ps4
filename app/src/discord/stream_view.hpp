// ps5-discord - Someone's screen share: its picture and its sound.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>

namespace discord
{

// The voice room's handle on the stream being watched. Every call returns at once; the work is
// on the implementation's own thread (PS4: ps4/ui/stream_view.cpp).
class StreamView
{
  public:
    enum class State : std::uint8_t
    {
        off,
        connecting,
        live,
        ended,  // the person stopped, or the call did
        failed, // why says it
    };
    struct Now
    {
        State state = State::off;
        std::string why;
        std::uint32_t texture = 0; // the latest picture, 0 before the first
        int w = 0, h = 0;
        // Of a clip.
        double at = 0.0, length = 0.0; // seconds
        float loaded = 0.0f;           // 0..1
        bool paused = false, waiting = false, over = false;
    };
    virtual ~StreamView() = default;

    // Someone in our call who shares their screen; "" stops. The same person again after the
    // stream failed is another try.
    virtual void watch(const std::string &user_id) = 0;
    virtual Now now() const = 0;

    // A video from a message, in the stream's place; watch("") closes it. bytes: its size, 0 if not known.
    virtual void play(const std::string &url, std::uint64_t bytes) = 0;
    virtual void toggle() = 0; // stop or go on; at the end, from the start
    virtual void seek(double seconds) = 0;
};

} // namespace discord
