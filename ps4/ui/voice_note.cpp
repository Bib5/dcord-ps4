// SPDX-License-Identifier: GPL-3.0-or-later
#include "voice_note.hpp"

#include "core/save_file.hpp"
#include "mic.hpp"
#include "platform/ps5/system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace ps4
{

namespace
{
constexpr float kLongest = 600.0f; // ten minutes
constexpr float kShortest = 0.5f;  // anything shorter is a press by mistake
constexpr std::size_t kStack = 512 * 1024;

bool spawn(pthread_t &thread, void *(*run)(void *), void *self)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kStack);
    const bool ok = pthread_create(&thread, &attr, run, self) == 0;
    pthread_attr_destroy(&attr);
    return ok;
}
} // namespace

VoiceNote::VoiceNote(Fetch fetch, std::string folder, int user) : fetch_(std::move(fetch)), folder_(std::move(folder)), user_(user)
{
    player_started_ = spawn(player_, [](void *self) -> void * { return static_cast<VoiceNote *>(self)->playback_run(), nullptr; }, this);
}

VoiceNote::~VoiceNote()
{
    recording_ = false;
    join();
    {
        const std::lock_guard<std::mutex> guard(lock_);
        closing_ = true;
        ++request_;
    }
    wake_.notify_all();
    if (player_started_)
        pthread_join(player_, nullptr);
}

void VoiceNote::join()
{
    if (recorder_started_)
        pthread_join(recorder_, nullptr);
    recorder_started_ = false;
}

// ---- the recording

void VoiceNote::record()
{
    if (recording_)
        return;
    join(); // the thread from last time has already ended
    silence();
    const std::lock_guard<std::mutex> guard(lock_);
    take_ = Take{};
    take_.state = State::recording;
    recording_ = true;
    recorder_started_ = spawn(recorder_, [](void *self) -> void * { return static_cast<VoiceNote *>(self)->listen(), nullptr; }, this);
    if (!recorder_started_)
        recording_ = false, take_.state = State::failed, take_.error = "The recorder did not start.";
}

void VoiceNote::listen()
{
    const auto fail = [this](const char *why)
    {
        const std::lock_guard<std::mutex> guard(lock_);
        take_.state = State::failed;
        take_.error = why;
        recording_ = false;
    };
    OggOpusWriter writer;
    const int handle = mic_open(user_, 0, 0, 256, 48000, 0);
    if (handle < 0)
        return fail("The microphone did not open. Check that a headset is connected.");
    std::int16_t grain[256];
    int loudest = 0, rc = 0;
    while (recording_ && writer.seconds() < static_cast<double>(kLongest) && (rc = mic_input(handle, grain)) >= 0)
    {
        const float gain = gain_;
        double sum = 0;
        for (std::int16_t &s : grain)
        {
            s = static_cast<std::int16_t>(std::clamp(static_cast<float>(s) * gain, -32768.0f, 32767.0f));
            sum += static_cast<double>(s) * s;
            loudest = std::max(loudest, std::abs(static_cast<int>(s)));
        }
        writer.add(grain, 256);
        const std::lock_guard<std::mutex> guard(lock_);
        take_.seconds = static_cast<float>(writer.seconds());
        take_.level = std::min(1.0f, static_cast<float>(std::sqrt(sum / 256.0)) / 6000.0f);
        take_.waveform = writer.waveform();
    }
    mic_close(handle);
    hui::sys::log("voice message: %.1f s, peak %d, 0x%x", writer.seconds(), loudest, static_cast<unsigned>(rc));
    if (rc < 0)
        return fail("The microphone stopped. Try again.");
    if (static_cast<float>(writer.seconds()) < kShortest)
        return fail("Too short. Hold on for a moment before you stop.");
    if (loudest < 40)
        return fail("The console heard only silence. Check the headset's microphone.");
    const std::string &ogg = writer.finish();
    const std::string path = folder_ + "/voice-message-" + std::to_string(hui::sys::monotonic_us() / 1000) + ".ogg";
    if (!hui::save::write_atomic(path, ogg).empty())
        return fail("The recording could not be saved.");
    const std::lock_guard<std::mutex> guard(lock_);
    file_ = ogg;
    take_.path = path;
    take_.waveform = writer.waveform();
    take_.level = 0.0f;
    take_.state = State::ready;
    recording_ = false;
}

void VoiceNote::stop() { recording_ = false; }

void VoiceNote::discard()
{
    recording_ = false;
    join();
    silence();
    const std::lock_guard<std::mutex> guard(lock_);
    if (!take_.path.empty())
        std::remove(take_.path.c_str());
    take_ = Take{};
    file_.clear();
}

void VoiceNote::sent()
{
    silence();
    const std::lock_guard<std::mutex> guard(lock_);
    take_ = Take{}; // the background program deletes the file, after uploading it
    file_.clear();
}

discord::VoiceNotes::Take VoiceNote::take() const
{
    const std::lock_guard<std::mutex> guard(lock_);
    return take_;
}

// ---- playing

void VoiceNote::play(const std::string &url)
{
    {
        const std::lock_guard<std::mutex> guard(lock_);
        const bool same = want_ && wanted_ == url;
        want_ = !same;
        wanted_ = url;
        at_ = -1.0f;
        ++request_;
    }
    wake_.notify_all();
}

void VoiceNote::silence()
{
    {
        const std::lock_guard<std::mutex> guard(lock_);
        want_ = false;
        ++request_;
    }
    wake_.notify_all();
}

bool VoiceNote::playing(std::string &url, float &at) const
{
    const std::lock_guard<std::mutex> guard(lock_);
    url = wanted_, at = at_;
    return want_;
}

void VoiceNote::playback_run()
{
    unsigned done = 0;
    for (;;)
    {
        std::string url, data;
        unsigned request;
        bool want;
        {
            std::unique_lock<std::mutex> guard(lock_);
            wake_.wait(guard, [&] { return request_ != done; });
            if (closing_)
                return;
            done = request = request_;
            url = wanted_, want = want_;
            if (url.empty())
                data = file_;
        }
        ring_.discard_buffered();
        if (!want)
            continue;
        if (!url.empty())
            data = fetch_(url);
        const auto current = [&] { const std::lock_guard<std::mutex> guard(lock_); return request_ == request; };
        OggOpusReader reader;
        if (!reader.open(std::move(data)))
            hui::sys::log("voice message: cannot be played");
        else
        {
            std::vector<float> part;
            while (current() && reader.read(part))
                for (std::size_t sent = 0, frames = part.size() / 2; sent < frames && current();)
                {
                    sent += ring_.write(part.data() + sent * 2, frames - sent);
                    if (sent < frames)
                        hui::sys::sleep_us(10000);
                    const std::lock_guard<std::mutex> guard(lock_);
                    const std::uint64_t waiting = ring_.available() + (frames - sent);
                    at_ = static_cast<float>(reader.position() > waiting ? reader.position() - waiting : 0) / static_cast<float>(reader.total());
                }
            while (current() && ring_.available() > 0) // the last fractions of a second
                hui::sys::sleep_us(10000);
        }
        const std::lock_guard<std::mutex> guard(lock_);
        if (request_ == request)
            want_ = false;
    }
}

} // namespace ps4
