// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote_art.hpp"

#include "core/thread_use.hpp"
#include "platform/ps5/system.hpp"

#include <algorithm>

namespace ps4
{

namespace
{
constexpr std::size_t kBudget = 8u << 20; // for those not on the screen; each is only as large as it is drawn
constexpr std::int64_t kForgetUs = 60000000; // not seen for a minute: the background program still has it, small
constexpr std::int64_t kOnScreenUs = 2000000, kRetryUs = 10000000;
constexpr std::int64_t kPlaysUs = 1500000; // drawn since then: still on the screen
} // namespace

void RemoteArt::attach(hui::app::ArtSet &art)
{
    art.remote = [this](const std::string &url) -> hui::app::ArtSet::Remote
    {
        const std::int64_t now = hui::sys::monotonic_us();
        const auto [entry, fresh] = entries_.try_emplace(url);
        entry->second.used_us = now;
        const bool retry = entry->second.failed_us != 0 && now - entry->second.failed_us > kRetryUs;
        if (fresh || retry)
        {
            entry->second.failed_us = 0;
            client_.want_image(url);
        }
        return entry->second.art;
    };
    art.forget = [this](const std::string &url)
    {
        if (const auto entry = entries_.find(url); entry != entries_.end())
            drop(entry);
    };
}

void RemoteArt::drop(std::unordered_map<std::string, Entry>::iterator entry)
{
    if (entry->second.art.texture != 0)
        batch_.destroy_texture(entry->second.art.texture);
    bytes_ -= entry->second.bytes;
    entries_.erase(entry);
}

bool RemoteArt::update()
{
    const std::int64_t now = hui::sys::monotonic_us();
    if (now - swept_us_ > 5000000)
    {
        swept_us_ = now;
        for (auto it = entries_.begin(); it != entries_.end();)
            if (const auto next = std::next(it); it->second.bytes != 0 && now - it->second.used_us > kForgetUs)
                drop(it), it = next;
            else
                it = next;
    }
    const std::vector<discord::Image> images = client_.take_images();
    if (images.empty())
        return false;
    for (const discord::Image &image : images)
    {
        const auto found = entries_.find(image.url);
        if (found == entries_.end())
            continue; // forgotten meanwhile
        Entry &e = found->second;
        if (image.w <= 0)
        {
            e.failed_us = now;
            continue;
        }
        if (e.art.texture != 0)
            batch_.destroy_texture(e.art.texture);
        bytes_ -= e.bytes;
        e.art = {batch_.create_texture(image.w, image.h, image.rgba.data()), image.w, image.h, image.frames, image.columns, image.fps};
        e.bytes = static_cast<std::size_t>(image.w) * static_cast<std::size_t>(image.h) * 4;
        e.film = nullptr;
        if (!image.movie.empty())
        {
            auto film = std::make_shared<Film>();
            film->movie = discord::Movie::open(image.movie, std::max(image.w, image.h));
            if (film->movie != nullptr && film->movie->width() == image.w && film->movie->height() == image.h)
                e.bytes += film->movie->bytes(), e.film = std::move(film), e.due_us = 0;
        }
        bytes_ += e.bytes;
    }
    while (bytes_ > kBudget) // those not drawn for the longest time
    {
        auto oldest = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it)
            if (it->second.bytes != 0 && now - it->second.used_us > kOnScreenUs &&
                (oldest == entries_.end() || it->second.used_us < oldest->second.used_us))
                oldest = it;
        if (oldest == entries_.end())
            break;
        drop(oldest);
    }
    return true;
}

bool RemoteArt::play()
{
    const std::int64_t now = hui::sys::monotonic_us();
    bool moved = false, asked = false;
    for (auto &[url, e] : entries_)
    {
        if (e.film == nullptr || now - e.used_us > kPlaysUs)
            continue;
        pthread_mutex_lock(&lock_);
        Film &f = *e.film;
        const bool ready = f.next_ms > 0 && !f.decoding;
        if (!ready && !f.wanted && !f.decoding && !f.broken)
            f.wanted = asked = true, asked_.push_back(e.film);
        pthread_mutex_unlock(&lock_);
        if (!ready || now < e.due_us)
            continue;
        // Nobody else touches a frame that is ready.
        moved |= batch_.replace_texture(e.art.texture, e.art.w, e.art.h, f.next.data());
        e.due_us = now - e.due_us > 250000 ? now + f.next_ms * 1000ll : e.due_us + f.next_ms * 1000ll; // it keeps its pace
        pthread_mutex_lock(&lock_);
        f.next_ms = 0;
        f.wanted = asked = true, asked_.push_back(e.film);
        pthread_mutex_unlock(&lock_);
    }
    if (!asked)
        return moved;
    if (!started_)
    {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 512 * 1024);
        started_ = pthread_create(&thread_, &attr, [](void *self) -> void * { return static_cast<RemoteArt *>(self)->project(), nullptr; }, this) == 0;
        pthread_attr_destroy(&attr);
    }
    pthread_cond_signal(&wake_);
    return moved;
}

void RemoteArt::project()
{
    hui::ThreadUse use("gifs");
    pthread_mutex_lock(&lock_);
    while (!stop_)
    {
        use.note();
        if (asked_.empty())
        {
            pthread_cond_wait(&wake_, &lock_);
            continue;
        }
        const std::shared_ptr<Film> film = std::move(asked_.back());
        asked_.pop_back();
        film->wanted = false, film->decoding = true;
        pthread_mutex_unlock(&lock_);
        const int ms = film->movie->next(film->next);
        pthread_mutex_lock(&lock_);
        film->next_ms = ms, film->broken = ms <= 0, film->decoding = false;
    }
    pthread_mutex_unlock(&lock_);
}

RemoteArt::~RemoteArt()
{
    if (!started_)
        return;
    pthread_mutex_lock(&lock_);
    stop_ = true;
    pthread_cond_signal(&wake_);
    pthread_mutex_unlock(&lock_);
    pthread_join(thread_, nullptr);
}

} // namespace ps4
