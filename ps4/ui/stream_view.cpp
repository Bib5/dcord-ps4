// SPDX-License-Identifier: GPL-3.0-or-later
#include "stream_view.hpp"

#include "core/thread_use.hpp"
#include "platform/ps5/system.hpp"

#include <opus.h>

#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace ps4
{

using hui::sys::monotonic_us;

#ifndef SMALLER_US // how long we wait for a smaller picture after asking for it
#define SMALLER_US 4000000
#endif

Stream::Stream(Open open, Open clip, hui::gfx::GlBatch &batch, const std::string &folder)
    : open_(std::move(open)), open_clip_(std::move(clip)), batch_(batch), clip_(decoder_, ring_, folder + "/clip.tmp")
{
    int error = 0;
    opus_ = opus_decoder_create(48000, 2, &error);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1u << 20);
    started_ = pthread_create(&thread_, &attr, [](void *self) -> void * { return static_cast<Stream *>(self)->run(), nullptr; }, this) == 0;
    pthread_attr_destroy(&attr);
}

Stream::~Stream()
{
    {
        const std::lock_guard<std::mutex> lock(lock_);
        closing_ = true;
        ++request_;
        wake_.notify_all();
    }
    if (started_)
        pthread_join(thread_, nullptr);
    if (opus_ != nullptr)
        opus_decoder_destroy(opus_);
}

void Stream::watch(const std::string &user_id)
{
    const std::lock_guard<std::mutex> lock(lock_);
    if (user_id == wanted_ && now_.state != State::ended && now_.state != State::failed)
        return;
    wanted_ = user_id;
    clip_wanted_ = false;
    ++request_;
    fresh_ = false;
    now_.state = user_id.empty() ? State::off : State::connecting;
    news_ = true;
    now_.why.clear();
    now_.w = now_.h = 0;
    wake_.notify_all();
}

void Stream::play(const std::string &url, std::uint64_t bytes)
{
    const std::lock_guard<std::mutex> lock(lock_);
    wanted_ = url;
    clip_wanted_ = true, clip_bytes_ = bytes;
    clip_.reset();
    ++request_;
    fresh_ = false;
    now_.state = State::connecting;
    now_.why.clear();
    now_.w = now_.h = 0;
    wake_.notify_all();
}

void Stream::set_visible(bool visible)
{
    const std::lock_guard<std::mutex> lock(lock_);
    if (visible == visible_)
        return;
    visible_ = visible;
    clip_.hold(!visible);
    if (clip_wanted_)
        return; // it waits where it is
    if (now_.state != State::connecting && now_.state != State::live)
        return;
    ++request_;
    now_.state = State::connecting;
    wake_.notify_all();
}

Stream::Now Stream::now() const
{
    const std::lock_guard<std::mutex> lock(lock_);
    Now n = now_;
    if (n.w == 0)
        n.texture = 0; // what is in the texture is from another stream
    if (clip_wanted_)
    {
        const Clip::Now c = clip_.now();
        n.at = c.at, n.length = c.length, n.loaded = c.loaded, n.paused = c.paused, n.waiting = c.waiting, n.over = c.ended;
    }
    return n;
}

bool Stream::update()
{
    if (!news_.exchange(false)) // looked at much more often than there is a picture
        return false;
    const std::lock_guard<std::mutex> lock(lock_);
    if (now_.state == State::off && now_.texture != 0)
    {
        batch_.destroy_texture(now_.texture);
        now_.texture = 0;
        ready_ = front_.film = {};
        return true;
    }
    if (!fresh_)
        return false;
    fresh_ = false;
    std::swap(front_.film, ready_);
    front_.prepare(ready_);
    if (now_.texture == 0)
    {
        constexpr std::uint32_t kBlack = 0xff000000u;
        now_.texture = batch_.adopt_texture(1, 1, {kBlack, kBlack});
        batch_.find(now_.texture)->live = &front_;
    }
    ++batch_.find(now_.texture)->version;
    now_.w = front_.film.width, now_.h = front_.film.height;
    return true;
}

void Stream::finish(unsigned request, State state, const std::string &why)
{
    const std::lock_guard<std::mutex> lock(lock_);
    if (request != request_)
        return;
    now_.state = state;
    now_.why = why;
}

void Stream::run()
{
    std::unique_lock<std::mutex> lock(lock_);
    for (int lost = 0;;)
    {
        wake_.wait(lock, [this] { return closing_ || (visible_ && !wanted_.empty() && now_.state == State::connecting); });
        if (closing_)
            return;
        const unsigned request = request_;
        const std::string path = clip_wanted_ ? wanted_ : "/api/watch?user=" + wanted_;
        const bool is_clip = clip_wanted_;
        const std::uint64_t bytes = clip_bytes_;
        lock.unlock();
        if (is_clip)
        {
            const int fd = open_clip_(path);
            const auto stopped = [&] { return request != request_; };
            const auto show = [&](Film &film)
            {
                const std::lock_guard<std::mutex> guard(lock_);
                if (request != request_)
                    return;
                std::swap(ready_, film);
                fresh_ = news_ = true;
                now_.state = State::live;
            };
            const std::string why = fd >= 0 ? clip_.play(fd, bytes, stopped, show) : "Discord did not give the clip. It may have been deleted.";
            if (fd >= 0)
                close(fd);
            finish(request, State::failed, why);
            lock.lock();
            continue;
        }
        need_key_ = true;
        too_big_ = 0;
        spent_ = {};
        spent_.since = monotonic_us();
        const int fd = open_(path);
        const bool told = fd >= 0 && follow(fd, request);
        if (fd >= 0)
            close(fd);
        decoder_.close();
        lock.lock();
        if (request != request_ || told)
        {
            lost = 0;
            continue;
        }
        // The link to the core broke without a word (the console froze the app): once more.
        now_.state = ++lost < 4 ? State::connecting : State::failed;
        now_.why = "Lost Dcord's background program.";
        if (now_.state == State::failed)
            lost = 0;
        else
        {
            lock.unlock();
            for (int i = 0; i < 5 && request == request_; ++i)
                hui::sys::sleep_us(100000);
            lock.lock();
        }
    }
}

bool Stream::read_all(int fd, void *to, std::size_t size, unsigned request)
{
    for (auto *p = static_cast<char *>(to); size > 0;)
    {
        if (request != request_)
            return false;
        const ssize_t n = recv(fd, p, size, 0); // at most 100 ms
        if (n > 0)
            p += n, size -= static_cast<std::size_t>(n);
        else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            return false;
    }
    return true;
}

bool Stream::follow(int fd, unsigned request)
{
    timeval wait{0, 100000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    std::vector<std::uint8_t> data;
    std::uint8_t head[12]; // see watch.h
    hui::ThreadUse use("film");
    while (read_all(fd, head, sizeof head, request))
    {
        use.note();
        const std::size_t size = head[4] | head[5] << 8 | head[6] << 16 | static_cast<std::size_t>(head[7]) << 24;
        if (size > (16u << 20))
            return false;
        data.resize(size);
        if (!read_all(fd, data.data(), size, request))
            return false;
        if (head[0] == 'S')
        {
            const std::string said(data.begin(), data.end());
            const std::size_t line = said.find('\n');
            const std::string state = said.substr(0, line), why = line == std::string::npos ? "" : said.substr(line + 1);
            if (state == "ended" || state == "failed")
                return finish(request, state == "ended" ? State::ended : State::failed, why), true;
        }
        else if (head[0] == 'A')
            sound(data);
        else if (head[0] == 'V' && (!need_key_ || (head[1] & 1) != 0))
        {
            const int asked = too_big_;
            if (!picture(data, (head[1] & 1) != 0, request))
                return true;
            if (too_big_ != asked)
                send(fd, "L", 1, MSG_NOSIGNAL); // the one who streams can make the picture smaller
            else if (need_key_)
                send(fd, "K", 1, MSG_NOSIGNAL); // the core asks for another key picture
        }
        if (const std::int64_t now = monotonic_us(); now - spent_.since > 5000000)
        {
            hui::sys::log("stream: 5 s: %d pictures %dx%d, decode %.1f ms (max %.1f), copy %.1f ms, %d not decoded, %d sounds, %zu ms of sound waiting",
                          spent_.pictures, sps_.width, sps_.height, static_cast<double>(spent_.decode) / 1000.0 / std::max(1, spent_.pictures),
                          static_cast<double>(spent_.worst) / 1000.0, static_cast<double>(spent_.convert) / 1000.0 / std::max(1, spent_.pictures),
                          spent_.failed, spent_.sounds, ring_.available() / 48);
            spent_ = {};
            spent_.since = now;
        }
    }
    return false;
}

// False when the stream cannot be decoded at all.
bool Stream::picture(const std::vector<std::uint8_t> &au, bool key, unsigned request)
{
    if (Sps sps; key && read_sps(au.data(), au.size(), sps) && (!decoder_.is_open() || !(sps == sps_)))
    {
        sps_ = sps;
        if (!decoder_.open(sps))
        {
            const bool big = sps.width > 1920 || sps.height > 1088;
            const std::int64_t now = monotonic_us();
            if (big && too_big_ > 0 && now - too_big_us_ < SMALLER_US)
                return true; // it has not had time to make it smaller yet
            if (big && too_big_ < 2)
            {
                ++too_big_, too_big_us_ = now;
                need_key_ = true;
                return true;
            }
            finish(request, State::failed,
                   big ? "This stream is " + std::to_string(sps.width) + "×" + std::to_string(sps.height) + "; the PS4 can play up to 1920×1080. Ask them to share at 1080p."
                       : std::string("The console's video decoder did not start."));
            return false;
        }
    }
    const std::int64_t start = monotonic_us();
    Picture p;
    const VideoDecoder::Result got = decoder_.is_open() ? decoder_.decode(au.data(), au.size(), p) : VideoDecoder::Result::failed;
    const std::int64_t decoded = monotonic_us();
    need_key_ = got == VideoDecoder::Result::failed;
    spent_.failed += need_key_;
    if (got != VideoDecoder::Result::picture)
        return true;
    back_.take(p, sps_.bt601, sps_.full_range);
    ++spent_.pictures;
    spent_.decode += decoded - start;
    spent_.worst = std::max(spent_.worst, decoded - start);
    spent_.convert += monotonic_us() - decoded;
    const std::lock_guard<std::mutex> lock(lock_);
    if (request != request_)
        return true;
    std::swap(ready_, back_);
    fresh_ = news_ = true;
    now_.state = State::live;
    return true;
}

void Stream::sound(const std::vector<std::uint8_t> &packet)
{
    constexpr std::size_t kMost = 5760; // an Opus packet has at most 120 ms
    std::int16_t pcm[2 * kMost];
    const int n = opus_ == nullptr ? 0 : opus_decode(opus_, packet.data(), static_cast<opus_int32>(packet.size()), pcm, kMost, 0);
    if (n <= 0 || deaf_)
        return;
    ++spent_.sounds;
    // 60 ms gathered in advance, so that delays on the network are not heard; over 250 ms we skip.
    const std::size_t waiting = ring_.available();
    if (waiting > 12000)
        return;
    pcm_.assign(waiting == 0 ? 2 * 2880 : 0, 0.0f);
    for (int i = 0; i < 2 * n; ++i)
        pcm_.push_back(static_cast<float>(pcm[i]) / 32768.0f);
    ring_.write(pcm_.data(), pcm_.size() / 2);
}

} // namespace ps4
