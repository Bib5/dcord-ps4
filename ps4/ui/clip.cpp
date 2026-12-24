// SPDX-License-Identifier: GPL-3.0-or-later
#include "clip.hpp"

#include "core/thread_use.hpp"
#include "platform/ps5/system.hpp"

#include <neaacdec.h>
#include <opus.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstring>

namespace ps4
{

using hui::sys::log, hui::sys::monotonic_us;

namespace
{
constexpr std::size_t kSoundAhead = 12000;  // frames in the ring, a quarter of a second
constexpr std::size_t kPicturesAhead = 3;   // decoded and waiting for their time
constexpr std::int64_t kSoundLate = 20000;  // us from the ring to the ear, at least
constexpr std::int64_t kNever = INT64_MAX;
} // namespace

// ---- 48 kHz, whatever the clip has: a windowed sinc

void Clip::Resampler::open(int rate)
{
    step_ = rate / 48000.0;
    const double cut = std::min(1.0, 1.0 / step_) * 0.95;
    taps_ = step_ == 1.0 ? 0 : step_ > 1.0 ? 32 : 24;
    table_.assign(static_cast<std::size_t>((kPhases + 1) * taps_), 0.0f);
    for (int p = 0; taps_ > 0 && p <= kPhases; ++p)
    {
        double sum = 0.0;
        for (int t = 0; t < taps_; ++t)
        {
            const double x = t - (taps_ / 2 - 1) - static_cast<double>(p) / kPhases, turn = 2.0 * M_PI * (x / taps_ + 0.5);
            const double sinc = x == 0.0 ? cut : std::sin(M_PI * cut * x) / (M_PI * x);
            const double v = sinc * std::max(0.0, 0.42 - 0.5 * std::cos(turn) + 0.08 * std::cos(2.0 * turn));
            table_[static_cast<std::size_t>(p * taps_ + t)] = static_cast<float>(v), sum += v;
        }
        for (int t = 0; t < taps_; ++t)
            table_[static_cast<std::size_t>(p * taps_ + t)] /= static_cast<float>(sum);
    }
    reset();
}

void Clip::Resampler::reset()
{
    kept_.assign(static_cast<std::size_t>(2 * std::max(0, taps_ / 2 - 1)), 0.0f); // silence before the start
    at_ = 0.0;
}

void Clip::Resampler::add(const float *stereo, std::size_t frames, std::vector<float> &out)
{
    if (taps_ == 0)
    {
        out.insert(out.end(), stereo, stereo + 2 * frames);
        return;
    }
    kept_.insert(kept_.end(), stereo, stereo + 2 * frames);
    const auto have = static_cast<std::int64_t>(kept_.size() / 2);
    for (; static_cast<std::int64_t>(at_) + taps_ <= have; at_ += step_)
    {
        const auto first = static_cast<std::int64_t>(at_);
        const auto phase = static_cast<std::size_t>((at_ - static_cast<double>(first)) * kPhases + 0.5);
        const float *const w = &table_[phase * static_cast<std::size_t>(taps_)], *const s = &kept_[static_cast<std::size_t>(2 * first)];
        float l = 0.0f, r = 0.0f;
        for (int t = 0; t < taps_; ++t)
            l += w[t] * s[2 * t], r += w[t] * s[2 * t + 1];
        out.push_back(l), out.push_back(r);
    }
    const auto used = std::min(static_cast<std::int64_t>(at_), have);
    kept_.erase(kept_.begin(), kept_.begin() + 2 * used);
    at_ -= static_cast<double>(used);
}

// ---- opening and closing

Clip::Clip(VideoDecoder &decoder, hui::audio::StreamRing &ring, std::string file) : decoder_(decoder), ring_(ring), path_(std::move(file)) {}
Clip::~Clip() { close(); }

void Clip::reset()
{
    at_ = length_ = seek_by_ = 0;
    loaded_ = size_ = 0;
    toggles_ = 0;
    paused_ = ended_ = false;
    waiting_ = true;
}

Clip::Now Clip::now() const
{
    Now n;
    n.length = static_cast<double>(length_) / 1e6;
    n.at = std::clamp(static_cast<double>(at_) / 1e6, 0.0, std::max(0.0, n.length));
    if (const std::uint64_t size = size_; size > 0)
        n.loaded = std::min(1.0f, static_cast<float>(static_cast<double>(loaded_) / static_cast<double>(size)));
    n.paused = paused_, n.waiting = waiting_, n.ended = ended_;
    return n;
}

void Clip::close()
{
    if (aac_ != nullptr)
        NeAACDecClose(aac_);
    if (opus_ != nullptr)
        opus_decoder_destroy(opus_);
    aac_ = nullptr, opus_ = nullptr;
    decoder_.close();
    if (file_ >= 0)
        ::close(file_), ::unlink(path_.c_str());
    file_ = -1;
    mp4_ = {};
    ready_ = {}, spare_ = {}, raw_ = {}, au_ = {}, pcm_ = {}, inside_ = {}, earliest_ = {};
    open_ = false;
}

bool Clip::read(std::uint64_t at, void *to, std::size_t size) const
{
    if (at + size > have_ || ::lseek(file_, static_cast<off_t>(at), SEEK_SET) < 0)
        return false;
    for (auto *p = static_cast<char *>(to); size > 0;)
    {
        const ssize_t n = ::read(file_, p, size);
        if (n <= 0)
            return false;
        p += n, size -= static_cast<std::size_t>(n);
    }
    return true;
}

// The header is here: the decoders. "" or why it cannot be played.
std::string Clip::begin()
{
    const std::string &codec = mp4_.video.codec;
    if (codec.empty() || mp4_.video.samples.empty())
    {
        if (mp4_.sound.samples.empty())
            return "There is no video in this file.";
    }
    else if (codec != "avc1" && codec != "avc3")
        return "This clip is " + std::string(codec == "hvc1" || codec == "hev1" ? "HEVC (H.265)" : codec == "vp09" ? "VP9" : codec == "av01" ? "AV1" : codec) +
               ". The PS4 plays H.264.";
    else if (!read_sps(mp4_.video.config.data(), mp4_.video.config.size(), sps_))
        return "This clip has a kind of H.264 that the PS4 does not play.";
    else if (!decoder_.open(sps_, std::max_element(mp4_.video.samples.begin(), mp4_.video.samples.end(), [](const auto &a, const auto &b) { return a.size < b.size; })->size +
                                         mp4_.video.config.size() + 1024))
        return "The console's video decoder did not start for " + std::to_string(sps_.width) + "×" + std::to_string(sps_.height) + ".";

    const Mp4::Track &s = mp4_.sound;
    if (!s.samples.empty() && s.codec == "mp4a")
    {
        aac_ = NeAACDecOpen();
        if (NeAACDecConfigurationPtr c = aac_ != nullptr ? NeAACDecGetCurrentConfiguration(aac_) : nullptr; c != nullptr)
        {
            c->outputFormat = FAAD_FMT_FLOAT, c->downMatrix = 1;
            NeAACDecSetConfiguration(aac_, c);
        }
        unsigned long rate = 0;
        unsigned char channels = 0;
        std::vector<std::uint8_t> config = s.config;
        if (aac_ == nullptr || NeAACDecInit2(aac_, config.data(), static_cast<unsigned long>(config.size()), &rate, &channels) < 0 || rate < 7000 || rate > 96000)
        {
            log("clip: the sound cannot be decoded");
            mp4_.sound.samples.clear();
        }
        else
            resampler_.open(static_cast<int>(rate));
    }
    else if (!s.samples.empty())
    {
        int error = 0;
        opus_ = opus_decoder_create(48000, 2, &error);
        resampler_.open(48000);
    }
    const std::vector<Mp4::Sample> &v = mp4_.video.samples;
    earliest_.assign(v.size() + 1, kNever);
    for (std::size_t i = v.size(); i-- > 0;)
        earliest_[i] = std::min(earliest_[i + 1], v[i].time);
    length_ = mp4_.length;
    log("clip: %s %dx%d, %zu pictures, turned %d; %s, %zu pieces of sound; %.1f s", codec.c_str(), sps_.width, sps_.height, v.size(), mp4_.video.turn,
        s.codec.empty() ? "no sound" : s.codec.c_str(), mp4_.sound.samples.size(), static_cast<double>(mp4_.length) / 1e6);
    open_ = true;
    go_to(0);
    return {};
}

// ---- time

std::int64_t Clip::clock()
{
    const std::int64_t real = monotonic_us();
    if (stopped_clock_)
        return clock_at_ = real, clock_;
    std::int64_t t = clock_ + (real - clock_at_);
    if (const std::size_t left = to_hear(); left > 0 && sound_end_ > 0)
    {
        // The outputs take the sound in pieces of 10 ms: drawn towards it, not in steps with it.
        const std::int64_t heard = sound_end_ - static_cast<std::int64_t>(left) * 1000000 / 48000 - kSoundLate;
        const std::int64_t off = heard - t;
        t += std::abs(off) > 200000 ? off : off / 16;
    }
    clock_ = std::max(clock_, t), clock_at_ = real;
    return clock_;
}

// From the clock's time again; what waits in the ring is not heard any more.
void Clip::rewind_sound()
{
    const std::vector<Mp4::Sample> &s = mp4_.sound.samples;
    ring_.discard_buffered();
    written_ = 0, sound_end_ = 0, from_ = clock_;
    for (sound_ = 0; sound_ < s.size() && s[sound_].time < clock_;)
        ++sound_;
    sound_ -= std::min<std::size_t>(sound_, 3); // the decoder needs a few before to sound right
    if (aac_ != nullptr)
        NeAACDecPostSeekReset(aac_, 0);
    if (opus_ != nullptr)
        opus_decoder_ctl(opus_, OPUS_RESET_STATE);
    resampler_.reset();
}

void Clip::go_to(std::int64_t time)
{
    const std::vector<Mp4::Sample> &v = mp4_.video.samples;
    time = std::clamp<std::int64_t>(time, 0, std::max<std::int64_t>(0, mp4_.length - 100000));
    picture_ = 0;
    for (std::size_t i = 0; i < v.size(); ++i)
        if (v[i].key && v[i].time <= time)
            picture_ = i;
    for (Frame &f : ready_)
        spare_.push_back(std::move(f.film));
    ready_.clear(), inside_.clear();
    decoder_.restart();
    flushed_ = false, need_key_ = true, catching_ = true, shown_any_ = false;
    clock_ = at_ = time, stopped_clock_ = true;
    rewind_sound();
    ended_ = false;
}

// ---- sound

void Clip::silence(std::size_t frames, std::int64_t from)
{
    const std::vector<float> none(2 * frames);
    written_ += ring_.write(none.data(), frames);
    sound_end_ = from + static_cast<std::int64_t>(frames) * 1000000 / 48000;
}

void Clip::feed_sound()
{
    const std::vector<Mp4::Sample> &s = mp4_.sound.samples;
    while (sound_ < s.size() && to_hear() < kSoundAhead && here(s[sound_]))
    {
        if (const std::int64_t from = sound_end_ > 0 ? sound_end_ : clock_; s[sound_].time > from + 30000) // it starts later, or has a hole
        {
            silence(static_cast<std::size_t>(std::min<std::int64_t>(s[sound_].time - from, 200000) * 48 / 1000), from);
            continue;
        }
        const Mp4::Sample &piece = s[sound_++];
        if (piece.size == 0 || piece.size > 1u << 20)
            continue;
        raw_.resize(piece.size);
        if (!read(piece.at, raw_.data(), raw_.size()))
            continue;
        pcm_.clear();
        if (aac_ != nullptr)
        {
            NeAACDecFrameInfo info{};
            const auto *out = static_cast<const float *>(NeAACDecDecode(aac_, &info, raw_.data(), piece.size));
            if (out == nullptr || info.error != 0 || info.channels == 0 || info.samples == 0)
                continue;
            const std::size_t frames = info.samples / info.channels;
            if (info.channels == 2)
                resampler_.add(out, frames, pcm_);
            else // one: in both ears
            {
                std::vector<float> both(2 * frames);
                for (std::size_t i = 0; i < frames; ++i)
                    both[2 * i] = both[2 * i + 1] = out[i * info.channels];
                resampler_.add(both.data(), frames, pcm_);
            }
        }
        else
        {
            std::vector<std::int16_t> out(2 * 5760);
            const int n = opus_ == nullptr ? 0 : opus_decode(opus_, raw_.data(), static_cast<opus_int32>(piece.size), out.data(), 5760, 0);
            for (int i = 0; i < 2 * n; ++i)
                pcm_.push_back(static_cast<float>(out[static_cast<std::size_t>(i)]) / 32768.0f);
        }
        std::size_t frames = pcm_.size() / 2, skip = 0;
        std::int64_t begins = sound_end_ > 0 ? sound_end_ : piece.time;
        if (sound_end_ == 0 && begins < from_) // before the place we jumped to
            skip = std::min(frames, static_cast<std::size_t>((from_ - begins) * 48 / 1000)), begins += static_cast<std::int64_t>(skip) * 1000 / 48;
        if (skip == frames)
            continue;
        frames = ring_.write(pcm_.data() + 2 * skip, frames - skip);
        written_ += frames;
        sound_end_ = begins + static_cast<std::int64_t>(frames) * 1000000 / 48000;
    }
}

// ---- pictures

void Clip::add_picture(const Picture &p)
{
    if (inside_.empty())
        return;
    // By its own time, or, when the decoder does not say, in the order they are shown.
    auto at = p.time >= 0 ? std::find(inside_.begin(), inside_.end(), p.time) : inside_.end();
    if (at == inside_.end())
        at = std::min_element(inside_.begin(), inside_.end());
    const std::int64_t time = *at;
    inside_.erase(at);
    ++decoded_;
    if (time < from_)
        return;
    Frame f;
    if (!spare_.empty())
        f.film = std::move(spare_.back()), spare_.pop_back();
    f.film.take(p, sps_.bt601, sps_.full_range, mp4_.video.turn);
    f.time = time;
    ready_.insert(std::upper_bound(ready_.begin(), ready_.end(), time, [](std::int64_t t, const Frame &g) { return t < g.time; }), std::move(f));
}

std::string Clip::feed_pictures(const std::function<void(Film &)> &show)
{
    const std::vector<Mp4::Sample> &v = mp4_.video.samples;
    if (v.empty())
    {
        catching_ = false;
        return {};
    }
    // Far behind (the processor, or a long wait for data): on from the last key picture.
    if (!catching_ && picture_ < v.size() && earliest_[picture_] < clock_ - 1000000)
        for (std::size_t i = v.size(); i-- > picture_ + 1;)
            if (v[i].key && v[i].time <= clock_)
            {
                picture_ = i, inside_.clear(), decoder_.restart(), need_key_ = true, ++late_;
                break;
            }
    if (picture_ < v.size() && ready_.size() < kPicturesAhead && here(v[picture_]))
    {
        const Mp4::Sample &s = v[picture_++];
        if (s.size > 0 && s.size <= 8u << 20 && (!need_key_ || s.key))
        {
            raw_.resize(s.size);
            au_.clear();
            if (s.key)
                au_ = mp4_.video.config;
            const auto prefix = static_cast<std::size_t>(mp4_.video.prefix);
            if (read(s.at, raw_.data(), raw_.size()))
                for (std::size_t at = 0; at + prefix <= raw_.size();)
                {
                    std::size_t size = 0;
                    for (std::size_t i = 0; i < prefix; ++i)
                        size = size << 8 | raw_[at + i];
                    at += prefix;
                    size = std::min(size, raw_.size() - at);
                    const std::uint8_t start[4] = {0, 0, 0, 1};
                    au_.insert(au_.end(), start, start + 4);
                    au_.insert(au_.end(), raw_.begin() + static_cast<std::ptrdiff_t>(at), raw_.begin() + static_cast<std::ptrdiff_t>(at + size));
                    at += size;
                }
            inside_.push_back(s.time);
            Picture p;
            const std::int64_t start = monotonic_us();
            const VideoDecoder::Result got = decoder_.decode(au_.data(), au_.size(), p, s.time);
            decode_us_ += monotonic_us() - start;
            need_key_ = got == VideoDecoder::Result::failed;
            if (need_key_)
                inside_.clear(), ++lost_;
            else if (got == VideoDecoder::Result::picture)
                add_picture(p);
        }
    }
    else if (picture_ >= v.size() && !flushed_ && ready_.size() < kPicturesAhead)
    {
        Picture p;
        if (decoder_.flush(p) == VideoDecoder::Result::picture)
            add_picture(p);
        else
            flushed_ = true, inside_.clear();
    }

    // The last one whose time has come. One that is shown earlier may still be in the decoder.
    std::int64_t safe = earliest_[std::min(picture_, v.size())];
    for (const std::int64_t t : inside_)
        safe = std::min(safe, t);
    if (catching_)
        catching_ = !(!ready_.empty() && ready_.front().time < safe) && !(flushed_ && ready_.empty());
    const std::int64_t t = clock();
    std::size_t due = 0;
    while (due < ready_.size() && ready_[due].time < safe && (ready_[due].time <= t || (!shown_any_ && due == 0)))
        ++due;
    if (due > 0)
    {
        show(ready_[due - 1].film);
        shown_any_ = true;
        for (std::size_t i = 0; i < due; ++i)
            spare_.push_back(std::move(ready_[i].film));
        ready_.erase(ready_.begin(), ready_.begin() + static_cast<std::ptrdiff_t>(due));
    }
    return {};
}

// ---- the player

std::string Clip::play(int fd, std::uint64_t size, const std::function<bool()> &stopped, const std::function<void(Film &)> &show)
{
    close();
    size_ = size;
    have_ = tried_ = 0, whole_ = false, shown_any_ = false;
    decoded_ = lost_ = late_ = 0, decode_us_ = 0;
    file_ = ::open(path_.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (file_ < 0)
        return "Dcord cannot write on the console's disc.";
    std::vector<char> part(256 * 1024);
    std::string wrong;
    int toggles = toggles_;
    const std::int64_t began = monotonic_us();
    hui::ThreadUse use("film");
    while (!stopped())
    {
        use.note();
        // What came. With nothing else to do we wait for it here.
        const bool busy = open_ && !paused_ && !hidden_ && !ended_;
        const bool hungry = busy && picture_ < mp4_.video.samples.size() && ready_.size() < kPicturesAhead && here(mp4_.video.samples[picture_]);
        const int wait = hungry ? 0 : !busy && shown_any_ ? 30 : ready_.empty() ? 5 : static_cast<int>(std::clamp<std::int64_t>((ready_.front().time - clock_) / 1000, 1, 10));
        if (!whole_)
        {
            pollfd p{fd, POLLIN, 0};
            if (::poll(&p, 1, wait) > 0)
            {
                const ssize_t n = ::recv(fd, part.data(), part.size(), 0);
                if (n > 0)
                {
                    if (::lseek(file_, static_cast<off_t>(have_), SEEK_SET) < 0 || ::write(file_, part.data(), static_cast<std::size_t>(n)) != n)
                    {
                        wrong = "There is no room for this clip on the console's disc.";
                        break;
                    }
                    loaded_ = have_ += static_cast<std::uint64_t>(n);
                }
                else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
                {
                    whole_ = true;
                    log("clip: %llu of %llu bytes in %.1f s", static_cast<unsigned long long>(have_), static_cast<unsigned long long>(size),
                        static_cast<double>(monotonic_us() - began) / 1e6);
                    if (have_ == 0 || have_ < size)
                    {
                        wrong = "The clip did not come whole. Try again.";
                        break;
                    }
                    size_ = have_;
                }
            }
        }
        else if (wait > 0)
            hui::sys::sleep_us(static_cast<std::uint32_t>(wait) * 1000);
        if (!open_)
        {
            if (!whole_ && have_ < tried_ + 65536)
                continue;
            tried_ = have_;
            const Mp4::Result got = mp4_.open([this](std::uint64_t at, void *to, std::size_t n) { return read(at, to, n); }, have_, whole_);
            if (got == Mp4::Result::bad)
            {
                wrong = "Dcord plays MP4 and MOV clips; this is something else.";
                break;
            }
            if (got == Mp4::Result::ready && !(wrong = begin()).empty())
                break;
            continue;
        }

        // What was asked for.
        if (const std::int64_t by = seek_by_.exchange(0); by != 0)
        {
            go_to(clock_ + by);
        }
        if (const int asked = toggles_; asked != toggles)
        {
            if (ended_)
                go_to(0), paused_ = false;
            else if ((asked - toggles) % 2 != 0)
                paused_ = !paused_;
            toggles = asked;
        }
        const bool still = paused_ || hidden_ || ended_;
        if (still && !stopped_clock_)
        {
            clock();
            stopped_clock_ = true;
            if (!ended_)
                rewind_sound();
        }
        if (!still || !shown_any_)
            if (!(wrong = feed_pictures(show)).empty())
                break;
        if (still)
            continue;
        if (catching_)
        {
            waiting_ = true;
            continue;
        }
        feed_sound();
        // Data that has not come yet stops the time.
        const std::vector<Mp4::Sample> &v = mp4_.video.samples, &s = mp4_.sound.samples;
        const bool no_sound = sound_ < s.size() && to_hear() == 0, no_picture = picture_ < v.size() && !here(v[picture_]) && ready_.empty();
        waiting_ = stopped_clock_ = no_sound || no_picture;
        at_ = clock();
        if (picture_ >= v.size() && (v.empty() || flushed_) && ready_.empty() && sound_ >= s.size() && to_hear() == 0)
        {
            ended_ = stopped_clock_ = true;
            at_ = mp4_.length;
            log("clip: at its end; %d decoded in %.1f ms each, %d lost, %d jumps", decoded_, static_cast<double>(decode_us_) / 1000.0 / std::max(1, decoded_), lost_, late_);
        }
    }
    ring_.discard_buffered();
    written_ = 0;
    close();
    return stopped() ? std::string() : wrong;
}

} // namespace ps4
