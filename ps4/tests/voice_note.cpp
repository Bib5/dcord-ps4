// SPDX-License-Identifier: GPL-3.0-or-later
// The voice message, with a simulated microphone: recorded, played, sent; too short, no microphone,
// silence; playing a received one, stopped at the second press.
#include "../ui/mic.hpp"
#include "../ui/voice_note.hpp"

#include <unistd.h>

#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <functional>

static std::atomic<int> opened{0}, open_result{7}, loud{8000};
static std::atomic<long> heard{0};
namespace ps4
{
int mic_open(int user, int, int, unsigned, unsigned, unsigned)
{
    assert(user == 5 && opened == 0);
    if (open_result >= 0)
        ++opened;
    return open_result;
}
int mic_input(int, void *out)
{
    auto *pcm = static_cast<std::int16_t *>(out);
    for (int i = 0; i < 256; ++i)
        pcm[i] = static_cast<std::int16_t>(loud * std::sin(static_cast<double>(heard + i) * 0.0576));
    heard += 256;
    usleep(500); // ten times faster than on the console
    return 0;
}
int mic_close(int) { return --opened; }
} // namespace ps4
namespace hui::sys
{
std::int64_t monotonic_us()
{
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<std::int64_t>(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
}
void sleep_us(std::uint32_t us) { usleep(us); }
void log(const char *, ...) {}
} // namespace hui::sys

using State = discord::VoiceNotes::State;
static bool until(const std::function<bool()> &done)
{
    for (int i = 0; i < 3000; ++i, usleep(1000))
        if (done())
            return true;
    return false;
}

int main()
{
    char folder[] = "/tmp/voice-note-XXXXXX";
    assert(mkdtemp(folder));
    std::string server, asked;
    ps4::VoiceNote notes([&](const std::string &url) { return asked = url, server; }, folder, 5);

    notes.record();
    assert(until([&] { return notes.take().seconds > 1.2f; }));
    const float level = notes.take().level;
    assert(notes.take().state == State::recording && level > 0.85f && level < 1.0f);
    notes.stop();
    assert(until([&] { return notes.take().state == State::ready; }) && opened == 0);
    const discord::VoiceNotes::Take take = notes.take();
    assert(access(take.path.c_str(), F_OK) == 0 && take.waveform.size() == static_cast<std::size_t>(std::ceil(take.seconds * 10.0f)) && take.waveform[2] > 240);

    // Played before sending: all the sound comes out, then it stops by itself.
    std::string url;
    float at = 0;
    std::vector<float> out(512 * 2);
    std::size_t frames = 0;
    float peak = 0, last = -1;
    notes.play("");
    const auto drain = [&]
    {
        const std::size_t n = notes.playback().read(out.data(), 512);
        for (std::size_t i = 0; i < n * 2; ++i)
            peak = std::max(peak, std::fabs(out[i]));
        frames += n;
    };
    assert(until([&] { drain(); const bool on = notes.playing(url, at); assert(at >= last || !on); last = at; return !on; }));
    assert(url.empty() && peak > 0.15f && std::fabs(static_cast<float>(frames) / 48000.0f - take.seconds) < 0.001f);

    // A received one; the second press stops it, and what was left in the queue is no longer heard.
    if (std::FILE *f = std::fopen(take.path.c_str(), "rb"))
    {
        char part[4096];
        for (std::size_t n; (n = std::fread(part, 1, sizeof part, f)) > 0;)
            server.append(part, n);
        std::fclose(f);
    }
    notes.play("https://cdn/a.ogg");
    assert(until([&] { return notes.playback().available() > 9000; }) && asked == "https://cdn/a.ogg" && notes.playing(url, at) && url == asked);
    notes.play("https://cdn/a.ogg");
    assert(!notes.playing(url, at) && until([&] { return notes.playback().read(out.data(), 512) == 0; }));
    server = "not an ogg";
    notes.play("https://cdn/b.ogg");
    assert(until([&] { return !notes.playing(url, at); }));

    notes.sent(); // sent: the file stays for the background program
    assert(notes.take().state == State::idle && access(take.path.c_str(), F_OK) == 0);
    unlink(take.path.c_str());

    notes.record(), notes.stop();
    assert(until([&] { return notes.take().state == State::failed; }) && notes.take().error.rfind("Too short", 0) == 0);
    loud = 3;
    notes.record();
    assert(until([&] { return notes.take().seconds > 0.8f; }));
    notes.stop();
    assert(until([&] { return notes.take().state == State::failed; }) && notes.take().error.find("silence") != std::string::npos);
    open_result = -5;
    notes.record();
    assert(until([&] { return notes.take().state == State::failed; }) && notes.take().error.find("headset") != std::string::npos);
    open_result = 7, loud = 8000;
    notes.record();
    assert(until([&] { return notes.take().seconds > 0.8f; }));
    notes.discard(); // discarded: nothing stays on the disk
    assert(notes.take().state == State::idle && rmdir(folder) == 0);
    std::puts("voice_note_test: ok");
    return 0;
}
