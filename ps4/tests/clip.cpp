// SPDX-License-Identifier: GPL-3.0-or-later
// ps4/ui/clip.cpp and mp4.cpp in real time: clips made by ffmpeg, a decoder that gives ffmpeg's pictures
// back the ways a console's can (at once or in the order they are shown, with or without their time) and
// an ear that takes the sound 10 ms at a time. Then damaged files.
#include "clip.hpp"

#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#undef NDEBUG
#include <cassert>
#include <csignal>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>

namespace hui::sys
{
std::int64_t monotonic_us()
{
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<std::int64_t>(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
}
void sleep_us(std::uint32_t us) { usleep(us); }
void log(const char *f, ...)
{
    if (std::getenv("V") == nullptr)
        return;
    va_list a;
    va_start(a, f);
    std::vprintf(f, a), std::puts("");
    va_end(a);
}
} // namespace hui::sys

using ps4::Clip, ps4::Film, ps4::Mp4, ps4::Picture, ps4::VideoDecoder;

namespace
{
constexpr int kW = 320, kH = 180;
constexpr std::size_t kPicture = kW * kH * 3 / 2;
std::string folder;
std::vector<std::uint8_t> file(const std::string &name)
{
    std::ifstream in(folder + "/" + name, std::ios::binary);
    std::vector<std::uint8_t> all{std::istreambuf_iterator<char>(in), {}};
    if (all.empty())
        std::printf("missing: %s\n", name.c_str()), std::exit(1);
    return all;
}

// ---- the decoder
enum class Way { at_once, in_order, in_order_untold } way;
std::vector<std::uint8_t> pictures, stream; // ffmpeg's, as shown; everything the decoder was given
std::map<std::int64_t, int> waiting;        // time -> number
int restarts = 0;
std::int64_t starts = 0; // us: the first picture's time, where the file does not begin with it
Picture picture(std::int64_t time)
{
    const auto at = static_cast<std::size_t>(std::llround(static_cast<double>(time - starts) * 30.0 / 1e6));
    assert((at + 1) * kPicture <= pictures.size());
    const std::uint8_t *const base = pictures.data() + at * kPicture;
    return {base, base + kW * kH, kW, kW, kH, way == Way::in_order_untold ? -1 : time};
}
} // namespace

bool VideoDecoder::open(const ps4::Sps &sps, std::size_t)
{
    assert(sps.width == kW && sps.height == kH);
    return decoder_ = this, true;
}
void VideoDecoder::close() { decoder_ = nullptr; }
void VideoDecoder::restart() { waiting.clear(), ++restarts; }
VideoDecoder::Result VideoDecoder::decode(const std::uint8_t *au, std::size_t size, Picture &out, std::int64_t time)
{
    stream.insert(stream.end(), au, au + size);
    usleep(1500);
    if (way == Way::at_once)
        return out = picture(time), Result::picture;
    waiting[time] = 0;
    if (waiting.size() < 4)
        return Result::later;
    out = picture(waiting.begin()->first);
    waiting.erase(waiting.begin());
    return Result::picture;
}
VideoDecoder::Result VideoDecoder::flush(Picture &out)
{
    if (waiting.empty())
        return Result::later;
    out = picture(waiting.begin()->first);
    waiting.erase(waiting.begin());
    return Result::picture;
}

namespace
{
struct Shown
{
    int number;
    std::int64_t when;
};

// Which of ffmpeg's pictures this is; turned back first.
int number_of(const Film &f, int turn, int from)
{
    assert(turn == 0 ? f.width == kW && f.height == kH : f.width == kH && f.height == kW);
    const int count = static_cast<int>(pictures.size() / kPicture);
    for (int d = 0; d <= count; ++d)
        for (const int n : {from + d, from - d})
        {
            if (n < 0 || n >= count)
                continue;
            const std::uint8_t *const base = pictures.data() + static_cast<std::size_t>(n) * kPicture;
            bool same = true;
            for (int y = 0; same && y < kH; y += 3)
                for (int x = 0; same && x < kW; x += 5)
                {
                    const int fx = turn == 90 ? kH - 1 - y : turn == 270 ? y : x, fy = turn == 90 ? x : turn == 270 ? kW - 1 - x : y;
                    same = f.y(fy)[fx] == base[y * kW + x];
                }
            for (int y = 0; same && y < kH / 2; y += 3)
                for (int x = 0; same && x < kW / 2; x += 5)
                {
                    const int fx = turn == 90 ? kH / 2 - 1 - y : turn == 270 ? y : x, fy = turn == 90 ? x : turn == 270 ? kW / 2 - 1 - x : y;
                    same = std::memcmp(f.uv(fy) + 2 * fx, base + kW * kH + y * kW + 2 * x, 2) == 0;
                }
            if (same)
                return n;
        }
    return -1;
}

struct Playing
{
    hui::audio::StreamRing ring{1u << 15};
    VideoDecoder decoder;
    Clip clip{decoder, ring, folder + "/clip-" + std::to_string(getpid()) + ".tmp"};
    std::vector<Shown> shown;
    std::vector<float> heard;                 // everything, with silence where there was nothing
    std::vector<std::int64_t> when;           // of each 10 ms
    std::atomic<bool> stop{false};
    std::string why;
    std::mutex lock;
    std::thread player, ear, line;

    void start(const std::string &name, int turn, std::size_t rate, std::size_t cut = 0)
    {
        std::vector<std::uint8_t> data = file(name);
        const std::size_t size = data.size();
        data.resize(size - cut);
        int fds[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
        line = std::thread([this, data = std::move(data), rate, fd = fds[0]]
        {
            for (std::size_t at = 0; at < data.size() && !stop;)
            {
                const std::size_t n = std::min(rate / 100 + 1, data.size() - at);
                if (send(fd, data.data() + at, n, 0) <= 0)
                    break;
                at += n;
                usleep(10000);
            }
            close(fd);
        });
        ear = std::thread([this]
        {
            float part[2 * 480];
            for (std::int64_t next = hui::sys::monotonic_us(); !stop; next += 10000)
            {
                const std::size_t n = ring.read(part, 480);
                {
                    const std::lock_guard<std::mutex> guard(lock);
                    when.push_back(hui::sys::monotonic_us());
                    for (std::size_t i = 0; i < 480; ++i)
                        heard.push_back(i < n ? part[2 * i] : 0.0f);
                }
                if (const std::int64_t left = next + 10000 - hui::sys::monotonic_us(); left > 0)
                    usleep(static_cast<unsigned>(left));
            }
        });
        player = std::thread([this, turn, size, fd = fds[1]]
        {
            why = clip.play(fd, size, [this] { return stop.load(); }, [this, turn](Film &f)
            {
                const int n = number_of(f, turn, shown.empty() ? 0 : shown.back().number + 1);
                if (n < 0 && std::getenv("V") != nullptr)
                    std::printf("not one of them: %dx%d after %d\n", f.width, f.height, shown.empty() ? -1 : shown.back().number);
                const std::lock_guard<std::mutex> guard(lock);
                shown.push_back({n, hui::sys::monotonic_us()});
            });
            close(fd);
            stop = true;
        });
    }
    void end()
    {
        stop = true;
        player.join(), ear.join(), line.join();
    }
};

void until(const std::function<bool()> &what, int ms = 8000)
{
    for (int i = 0; i < ms && !what(); ++i)
        usleep(1000);
    assert(what());
}

// The delay (in samples) at which b sounds like a, and how alike they are there.
double alike(const std::vector<float> &a, const std::vector<float> &b, int lowest, int highest, int &best)
{
    double most = -1.0;
    for (int d = lowest; d <= highest; ++d)
    {
        double ab = 0, aa = 0, bb = 0;
        for (std::size_t i = 12000; i < a.size(); i += 3)
        {
            const auto j = static_cast<std::ptrdiff_t>(i) + d;
            if (j < 0 || j >= static_cast<std::ptrdiff_t>(b.size()))
                break;
            ab += static_cast<double>(a[i]) * b[static_cast<std::size_t>(j)], aa += static_cast<double>(a[i]) * a[i], bb += static_cast<double>(b[static_cast<std::size_t>(j)]) * b[static_cast<std::size_t>(j)];
        }
        if (const double c = ab / std::sqrt(aa * bb + 1e-9); c > most)
            most = c, best = d;
    }
    return most;
}

std::vector<float> reference(const std::string &name)
{
    const std::vector<std::uint8_t> raw = file(name);
    std::vector<float> out(raw.size() / 4);
    std::memcpy(out.data(), raw.data(), out.size() * 4);
    return out;
}

// From the start to the end: every picture once, in order, on time with the sound.
void whole(const char *name, Way w, int turn, std::size_t rate, const char *sound)
{
    way = w;
    Playing p;
    p.start(name, turn, rate);
    until([&] { return p.clip.now().ended || p.stop; }, 12000);
    const Clip::Now n = p.clip.now();
    p.end();
    assert(p.why.empty() && n.ended && std::fabs(n.at - 3.0) < 0.15 && std::fabs(n.length - 3.0) < 0.15);
    int next = 0, missed = 0;
    for (const Shown &s : p.shown)
    {
        assert(s.number >= next); // whole, and never back
        missed += s.number - next, next = s.number + 1;
    }
    assert(next == 90 && missed <= 3);
    double jitter = 0;
    for (const Shown &s : p.shown)
        jitter = std::max(jitter, std::fabs(static_cast<double>(s.when - p.shown[30].when) / 1000.0 - (s.number - p.shown[30].number) * 1000.0 / 30.0));
    double sure = 0, apart = 0;
    if (sound != nullptr)
    {
        const std::vector<float> want = reference(sound);
        // Where picture 30 (one second in) was shown, one second of sound should have been heard.
        std::size_t at = 0;
        while (at < p.when.size() && p.when[at] < p.shown[30].when)
            ++at;
        int delay = 0;
        const int expect = static_cast<int>(at * 480) - p.shown[30].number * 1600; // the sound of a file that starts later does too
        sure = alike(want, p.heard, expect - 6000, expect + 6000, delay);
        apart = (delay - expect) / 48.0;
        assert(sure > 0.97 && std::fabs(apart) < 45.0);
    }
    // What the decoder got is what ffmpeg reads from the file.
    if (std::FILE *f = std::fopen((folder + "/" + name + ".given").c_str(), "wb"); f != nullptr)
        std::fwrite(stream.data(), 1, stream.size(), f), std::fclose(f);
    std::printf("OK   %-12s %zu pictures shown, %d left out, up to %.0f ms off; sound %.3f alike, %.0f ms from the picture\n", name, p.shown.size(), missed, jitter, sure, apart);
}

void controls()
{
    way = Way::in_order;
    Playing p;
    p.start("end.mp4", 0, 50000000);
    until([&] { return p.clip.now().at > 0.5; });
    p.clip.toggle();
    until([&] { return p.clip.now().paused; });
    usleep(100000);
    const double at = p.clip.now().at;
    std::size_t count, quiet;
    {
        const std::lock_guard<std::mutex> guard(p.lock);
        count = p.shown.size(), quiet = p.heard.size();
    }
    usleep(400000);
    {
        const std::lock_guard<std::mutex> guard(p.lock);
        assert(p.shown.size() == count && p.clip.now().at == at);
        for (std::size_t i = quiet; i < p.heard.size(); ++i)
            assert(p.heard[i] == 0.0f);
    }
    p.clip.seek(1.5); // while it stands: the picture from there, at once
    until([&] { const std::lock_guard<std::mutex> guard(p.lock); return p.shown.size() > count; }, 500);
    {
        const std::lock_guard<std::mutex> guard(p.lock);
        assert(std::abs(p.shown.back().number - static_cast<int>((at + 1.5) * 30.0)) <= 1);
    }
    p.clip.toggle();
    until([&] { return p.clip.now().at > at + 1.8; }, 1500);
    p.clip.seek(-60.0);
    until([&] { return p.clip.now().at < 0.3; }, 500);
    until([&] { return p.clip.now().ended; }, 5000);
    p.clip.toggle(); // from the start
    until([&] { return !p.clip.now().ended && p.clip.now().at > 0.2; }, 1500);
    p.clip.hold(true);
    usleep(150000);
    const double held = p.clip.now().at;
    usleep(300000);
    assert(p.clip.now().at == held);
    p.clip.hold(false);
    until([&] { return p.clip.now().at > held + 0.3; }, 1000);
    p.end();
    for (const Shown &s : p.shown)
        assert(s.number >= 0);
    assert(p.why.empty() && access((folder + "/clip-" + std::to_string(getpid()) + ".tmp").c_str(), F_OK) != 0);
    std::puts("OK   pause, jump while it stands, jump back, the end and again, the app hidden; the file is gone");
}

// Comes slower than it plays: waits, and goes on from the same place.
void slow()
{
    way = Way::in_order;
    Playing p;
    const std::size_t size = file("start.mp4").size();
    p.start("start.mp4", 0, size / 5);
    bool waited = false;
    until([&] { const Clip::Now n = p.clip.now(); waited |= n.waiting && n.at > 0.3; return n.ended; }, 12000);
    p.end();
    int next = 0;
    for (const Shown &s : p.shown)
        assert(s.number >= next), next = s.number + 1;
    assert(waited && next == 90 && p.shown.size() >= 86);
    std::puts("OK   a slow line: it waits and loses nothing");
}

void refused()
{
    const std::pair<const char *, const char *> cases[] = {{"hevc.mp4", "HEVC"}, {"vp9.webm", "MP4 and MOV"}, {"vp9.mp4", "VP9"}};
    for (const auto &[name, says] : cases)
    {
        Playing p;
        p.start(name, 0, 100000000);
        until([&] { return p.stop.load(); });
        p.end();
        assert(p.why.find(says) != std::string::npos);
    }
    Playing p;
    p.start("start.mp4", 0, 100000000, 5000);
    until([&] { return p.stop.load(); });
    p.end();
    assert(p.why.find("whole") != std::string::npos);
    std::puts("OK   what cannot be played says why");
}

// Files with bytes changed or cut: any answer, but only from inside the file.
void damaged()
{
    std::srand(7);
    int fine = 0, all = 0;
    for (const char *name : {"start.mp4", "end.mp4", "parts.mp4", "phone.mov"})
    {
        const std::vector<std::uint8_t> good = file(name);
        std::size_t moov = 0;
        for (std::size_t i = 0; i + 4 < good.size(); ++i)
            if (std::memcmp(&good[i], "moov", 4) == 0)
                moov = i - 4;
        for (int turn = 0; turn < 4000; ++turn, ++all)
        {
            std::vector<std::uint8_t> bad = good;
            const std::size_t span = std::min<std::size_t>(good.size() - moov, 3000);
            for (int i = rand() % 6; i >= 0; --i)
                bad[moov + static_cast<std::size_t>(rand()) % span] = static_cast<std::uint8_t>(rand() % 3 == 0 ? 255 : rand());
            if (rand() % 3 == 0)
                bad.resize(static_cast<std::size_t>(rand()) % bad.size());
            Mp4 m;
            const Mp4::Result r = m.open([&](std::uint64_t at, void *to, std::size_t n) { assert(at + n <= bad.size()); return std::memcpy(to, bad.data() + at, n), true; }, bad.size(), rand() % 2 == 0);
            fine += r == Mp4::Result::ready;
        }
    }
    std::printf("OK   %d damaged files, %d of them still readable\n", all, fine);
}
} // namespace

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    folder = argv[1];
    pictures = file("pictures.nv12");
    assert(pictures.size() == 90 * kPicture);
    const std::vector<std::function<void()>> cases = {
        [] { whole("end.mp4", Way::at_once, 0, 100000000, "sound.f32"); },
        [] { whole("start.mp4", Way::in_order, 0, 3000000, "sound.f32"); },
        [] { starts = 66667, whole("parts.mp4", Way::in_order_untold, 0, 100000000, "sound.f32"); },
        [] { whole("phone.mov", Way::in_order, 90, 100000000, "mono.f32"); },
        [] { whole("silent.mp4", Way::in_order_untold, 0, 100000000, nullptr); },
        [] { whole("opus.mp4", Way::in_order, 0, 100000000, "sound.f32"); },
        controls, slow, refused, damaged,
    };
    const int only = argc > 2 ? std::atoi(argv[2]) : -1;
    std::fflush(stdout);
    int bad = 0;
    std::vector<pid_t> at;
    for (std::size_t i = 0; i < cases.size(); ++i)
        if (only < 0 || only == static_cast<int>(i))
        {
            if (const pid_t child = fork(); child != 0)
                at.push_back(child);
            else
                cases[i](), std::fflush(stdout), _exit(0);
        }
    for (const pid_t child : at)
    {
        int status = 0;
        waitpid(child, &status, 0);
        bad += status != 0;
    }
    std::printf("clip_test: %s\n", bad == 0 ? "ok" : "FAILED");
    return bad;
}
