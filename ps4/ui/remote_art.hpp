// SPDX-License-Identifier: GPL-3.0-or-later
// Avatars and pictures from Discord: requested when drawn, brought by the client, kept within a budget.
// Those that move play while they are on the screen: a thread has the next frame of each one ready.
#pragma once

#include "app/concept.hpp"
#include "discord/client.hpp"
#include "discord/movie.hpp"
#include "gfx/gl_batch.hpp"

#include <pthread.h>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ps4
{

class RemoteArt
{
  public:
    RemoteArt(discord::Client &client, hui::gfx::GlBatch &batch) : client_(client), batch_(batch) {}
    ~RemoteArt();
    RemoteArt(const RemoteArt &) = delete;
    RemoteArt &operator=(const RemoteArt &) = delete;
    void attach(hui::app::ArtSet &art);
    bool update(); // between frames; true if pictures came
    bool play();   // between frames; true if one that moves is at its next frame

  private:
    struct Film // the thread's while `decoding`, ours the rest of the time
    {
        std::unique_ptr<discord::Movie> movie;
        std::vector<std::uint8_t> next;
        int next_ms = 0;     // how long `next` stays; 0: not there yet
        bool wanted = false, decoding = false, broken = false;
    };
    struct Entry
    {
        hui::app::ArtSet::Remote art; // texture 0: on its way, or failed
        std::int64_t used_us = 0, failed_us = 0;
        std::size_t bytes = 0;
        std::shared_ptr<Film> film;
        std::int64_t due_us = 0; // when its next frame comes
    };
    void drop(std::unordered_map<std::string, Entry>::iterator entry);
    void project();

    discord::Client &client_;
    hui::gfx::GlBatch &batch_;
    std::unordered_map<std::string, Entry> entries_;
    std::size_t bytes_ = 0;
    std::int64_t swept_us_ = 0; // when those not seen for long were last looked for

    pthread_mutex_t lock_ = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t wake_ = PTHREAD_COND_INITIALIZER;
    std::vector<std::shared_ptr<Film>> asked_; // under the lock: frames to make ready
    pthread_t thread_{};
    bool started_ = false, stop_ = false;
};

} // namespace ps4
