// SPDX-License-Identifier: GPL-3.0-or-later
// ps4/ui/stream_view.cpp with a simulated core and a decoder that reads the pictures from the file
// decoded by ffmpeg: order, colours (against ffmpeg), sound, losses, stopping, resuming.
// Also here: the H.264 header for various sizes and colours, compared with what ffprobe says.
#include "stream_view.hpp"
#include "video_probe.hpp"

#include <opus.h>

#include <sys/socket.h>
#include <unistd.h>

#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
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
void log(const char *, ...) {}
} // namespace hui::sys

using ps4::Picture, ps4::Sps, ps4::VideoDecoder;
using State = discord::StreamView::State;

namespace
{
std::vector<std::uint8_t> file(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
std::vector<std::uint8_t> decoded; // NV12, picture after picture
constexpr int kW = 638, kH = 358;  // the last pixels in the row do not fill a group of eight
std::atomic<int> opened{0}, closed{0}, bad_from{-1}, bad_to{-1}, refuse{0};
std::atomic<int> slow_ms{0};
int next_picture = 0;
int probing = -1; // the decoder check: the pictures come in turn
} // namespace

bool VideoDecoder::open(const Sps &sps, std::size_t)
{
    assert(probing >= 0 || (sps.width == kW && sps.height == kH && sps.coded_width == 640 && sps.coded_height == 368));
    sps_ = sps;
    ++opened;
    decoder_ = refuse != 0 ? nullptr : this;
    return refuse == 0;
}
void VideoDecoder::frame_done() {}
void VideoDecoder::restart() {}
VideoDecoder::Result VideoDecoder::flush(Picture &) { return Result::later; }
void VideoDecoder::close()
{
    closed += decoder_ != nullptr;
    decoder_ = nullptr;
}
VideoDecoder::Result VideoDecoder::decode(const std::uint8_t *au, std::size_t size, Picture &out, std::int64_t)
{
    // The test writes the picture's number in its last four bytes.
    std::int32_t at;
    std::memcpy(&at, au + size - 4, 4);
    if (probing >= 0)
    {
        const std::uint8_t *base = decoded.data() + static_cast<std::size_t>(probing++) * static_cast<std::size_t>(sps_.width) * static_cast<std::size_t>(sps_.height) * 3 / 2;
        out = {base, base + sps_.width * sps_.height, sps_.width, sps_.width, sps_.height};
        return Result::picture;
    }
    if (at >= bad_from && at < bad_to)
        return Result::failed;
    if (slow_ms > 0)
        usleep(static_cast<unsigned>(slow_ms) * 1000);
    next_picture = at;
    const std::uint8_t *base = decoded.data() + static_cast<std::size_t>(at) * kW * kH * 3 / 2;
    out = {base, base + kW * kH, kW, kW, kH};
    return Result::picture;
}

namespace
{
std::vector<std::vector<std::uint8_t>> pictures; // Annex B, each with its number at the end
std::vector<bool> keys;

void send_record(int fd, char type, int flags, std::uint32_t ts, const void *data, std::size_t size)
{
    std::uint8_t head[12] = {static_cast<std::uint8_t>(type), static_cast<std::uint8_t>(flags)};
    for (int i = 0; i < 4; ++i)
        head[4 + i] = static_cast<std::uint8_t>(size >> 8 * i), head[8 + i] = static_cast<std::uint8_t>(ts >> 8 * i);
    // In pieces, as on the network.
    std::vector<std::uint8_t> all(head, head + 12);
    all.insert(all.end(), static_cast<const std::uint8_t *>(data), static_cast<const std::uint8_t *>(data) + size);
    for (std::size_t at = 0; at < all.size();)
    {
        const ssize_t n = send(fd, all.data() + at, std::min<std::size_t>(all.size() - at, 1 + static_cast<std::size_t>(rand()) % 9000), 0);
        if (n <= 0)
            return;
        at += static_cast<std::size_t>(n);
    }
}
void say(int fd, const char *text) { send_record(fd, 'S', 0, 0, text, std::strlen(text)); }

void headers(const std::string &folder)
{
    // name, width, height, references, the matrix (601?), full range: written by ffprobe.
    std::ifstream list(folder + "/sps.txt");
    int count = 0;
    for (std::string line; std::getline(list, line);)
    {
        std::istringstream in(line);
        std::string name;
        int w, h, refs, bt601, full, usable;
        in >> name >> w >> h >> refs >> bt601 >> full >> usable;
        const std::vector<std::uint8_t> data = file(folder + "/" + name);
        assert(!data.empty());
        Sps s;
        const bool ok = ps4::read_sps(data.data(), data.size(), s);
        if (ok != (usable != 0) || (ok && (s.width != w || s.height != h || s.references != refs || s.bt601 != (bt601 != 0) || s.full_range != (full != 0))))
        {
            std::printf("%s: %d %dx%d, %d references, 601 %d, full range %d; ffprobe: %s\n", name.c_str(), ok, s.width, s.height, s.references, s.bt601, s.full_range, line.c_str());
            std::abort();
        }
        ++count;
        // Any byte changed: without leaving the memory bounds and without impossible sizes.
        for (int i = 0; i < 20000; ++i)
        {
            std::vector<std::uint8_t> junk(data.begin(), data.begin() + std::min<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(data.size()), 80));
            for (int k = 0; k < 3; ++k)
                junk[static_cast<std::size_t>(rand()) % junk.size()] = static_cast<std::uint8_t>(rand());
            junk.resize(static_cast<std::size_t>(rand()) % (junk.size() + 1));
            Sps j;
            if (ps4::read_sps(junk.data(), junk.size(), j))
                assert(j.width >= 16 && j.height >= 16 && j.width <= 8192 && j.left + j.width <= j.coded_width && j.top + j.height <= j.coded_height && j.left % 2 == 0 && j.top % 2 == 0);
        }
    }
    std::printf("     headers: %d formats, same as ffprobe\n", count);
    assert(count >= 8);
}

} // namespace

int main(int argc, char **argv)
{
    assert(argc > 1);
    const std::string folder = argv[1];
    std::srand(3);
    headers(folder);
    for (const char *name : {"720", "1080", "window"}) // the signatures in the package, against what ffmpeg decoded
    {
        const std::string path = std::string("build/ui-mac/probe/") + name;
        decoded = file(path + ".nv12");
        probing = 0;
        const std::string said = ps4::probe_video(path);
        std::printf("     %s\n", said.c_str());
        assert(said.find("45 pictures of 45, 45 identical") != std::string::npos);
    }
    probing = -1, opened = closed = 0;

    const std::vector<std::uint8_t> movie = file(folder + "/small.h264");
    decoded = file(folder + "/small.nv12");
    std::vector<std::size_t> at;
    for (std::size_t i = 0; i + 5 < movie.size(); ++i)
        if (movie[i] == 0 && movie[i + 1] == 0 && movie[i + 2] == 0 && movie[i + 3] == 1 && (movie[i + 4] & 31) == 9)
            at.push_back(i);
    at.push_back(movie.size());
    const int count = static_cast<int>(at.size()) - 1;
    assert(count >= 60 && decoded.size() == static_cast<std::size_t>(count) * kW * kH * 3 / 2);
    for (int i = 0; i < count; ++i)
    {
        std::vector<std::uint8_t> au(movie.begin() + static_cast<std::ptrdiff_t>(at[static_cast<std::size_t>(i)]), movie.begin() + static_cast<std::ptrdiff_t>(at[static_cast<std::size_t>(i) + 1]));
        bool key = false;
        for (std::size_t k = 0; k + 3 < au.size(); ++k)
            key |= au[k] == 0 && au[k + 1] == 0 && au[k + 2] == 1 && (au[k + 3] & 31) == 5;
        keys.push_back(key);
        const auto *n = reinterpret_cast<const std::uint8_t *>(&i);
        au.insert(au.end(), n, n + 4);
        pictures.push_back(std::move(au));
    }

    std::vector<int> cores; // the ends of the simulated core
    std::atomic<int> asked{0};
    std::string last_path;
    std::mutex cores_lock;
    hui::gfx::GlBatch batch;
    {
        ps4::Stream stream(
            [&](const std::string &path)
            {
                int pair[2];
                assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
                const std::lock_guard<std::mutex> lock(cores_lock);
                cores.push_back(pair[1]);
                last_path = path;
                ++asked;
                return pair[0];
            },
            [](const std::string &) { return -1; }, batch, "/tmp");
        const auto until = [&](auto done)
        {
            const std::int64_t end = hui::sys::monotonic_us() + 3000000;
            while (!done())
            {
                assert(hui::sys::monotonic_us() < end);
                stream.update();
                usleep(500);
            }
        };
        assert(stream.now().state == State::off && !stream.update());
        stream.watch("77");
        assert(stream.now().state == State::connecting);
        until([&] { return asked == 1; });
        assert(last_path == "/api/watch?user=77");
        int core = cores[0];
        say(core, "connecting\n");

        // The pictures, one by one: each reaches the interface exactly as it left the decoder.
        send_record(core, 'V', 0, 0, pictures[1].data(), pictures[1].size()); // without a key picture: skipped
        for (int i = 0; i < count; ++i)
        {
            send_record(core, 'V', keys[static_cast<std::size_t>(i)] ? 1 : 0, static_cast<std::uint32_t>(i) * 3000, pictures[static_cast<std::size_t>(i)].data(), pictures[static_cast<std::size_t>(i)].size());
            const std::int64_t end = hui::sys::monotonic_us() + 3000000;
            while (!stream.update())
                assert(hui::sys::monotonic_us() < end), usleep(500);
            const ps4::Film &film = stream.film();
            assert(stream.now().state == State::live && next_picture == i && film.width == kW && film.height == kH && stream.now().w == kW && stream.now().h == kH);
            const std::uint8_t *const want = decoded.data() + static_cast<std::size_t>(i) * kW * kH * 3 / 2;
            for (int y = 0; y < kH * 3 / 2; ++y)
                assert(std::memcmp(film.y(y), want + y * kW, kW) == 0);
            const hui::gfx::Texture *const shown = batch.find(stream.now().texture); // it draws itself, and says that it is another one
            assert(shown->live != nullptr && shown->version == static_cast<unsigned>(i + 1));
        }
        std::printf("     %d pictures %dx%d, identical to the decoded ones\n", count, kW, kH);
        assert(opened == 1);

        // The sound: 60 ms of silence, then what was sent.
        int error = 0;
        OpusEncoder *enc = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &error);
        std::vector<std::int16_t> tone(1920);
        for (int p = 0; p < 10; ++p)
        {
            for (int i = 0; i < 960; ++i)
                tone[static_cast<std::size_t>(2 * i)] = tone[static_cast<std::size_t>(2 * i + 1)] =
                    static_cast<std::int16_t>(13107.0f * std::sin(static_cast<float>(p * 960 + i) * 0.0576f));
            std::uint8_t packet[1500];
            const int n = opus_encode(enc, tone.data(), 960, packet, sizeof packet);
            assert(n > 0);
            send_record(core, 'A', 0, static_cast<std::uint32_t>(p) * 960, packet, static_cast<std::size_t>(n));
        }
        until([&] { return stream.playback().available() == 2880 + 9600; });
        std::vector<float> heard(2 * 12480);
        assert(stream.playback().read(heard.data(), 12480) == 12480);
        float quiet = 0, loud = 0;
        for (int i = 0; i < 2 * 2880; ++i)
            quiet = std::max(quiet, std::fabs(heard[static_cast<std::size_t>(i)]));
        for (int i = 2 * 6000; i < 2 * 12000; ++i)
            loud = std::max(loud, std::fabs(heard[static_cast<std::size_t>(i)]));
        assert(quiet == 0.0f && loud > 0.3f && loud < 0.5f);
        stream.set_deaf(true); // Deafen: the stream is not heard either
        const std::uint8_t silence[3] = {0xf8, 0xff, 0xfe};
        send_record(core, 'A', 0, 0, silence, 3);
        usleep(50000);
        assert(stream.playback().available() == 0);
        stream.set_deaf(false);

        // The decoder stumbles: it asks for a key picture and skips until it comes.
        bad_from = 3, bad_to = 5;
        const auto feed = [&](int i) { send_record(core, 'V', keys[static_cast<std::size_t>(i)] ? 1 : 0, 0, pictures[static_cast<std::size_t>(i)].data(), pictures[static_cast<std::size_t>(i)].size()); };
        feed(3);
        char k = 0;
        assert(recv(core, &k, 1, 0) == 1 && k == 'K');
        next_picture = -1;
        feed(6);
        usleep(50000);
        assert(next_picture == -1); // not a key picture yet
        feed(0);
        until([&] { return next_picture == 0; });

        // Background: the connection closes; on return, another one.
        stream.set_visible(false);
        assert(recv(core, &k, 1, 0) == 0 && stream.now().state == State::connecting);
        until([&] { return closed == 1; });
        assert(asked == 1);
        stream.set_visible(true);
        until([&] { return asked == 2; });
        close(core), core = cores[1];
        feed(0);
        until([&] { return stream.now().state == State::live && opened == 2; });

        // The core disappears without a word: once more, by itself.
        close(core);
        until([&] { return asked == 3; });
        core = cores[2];
        feed(0);
        until([&] { return stream.now().state == State::live; });

        // It ends; the same person again is a new attempt.
        say(core, "ended\nThe stream ended.");
        until([&] { return stream.now().state == State::ended; });
        assert(stream.now().why == "The stream ended." && asked == 3);
        close(core);
        stream.watch("77");
        until([&] { return asked == 4; });
        core = cores[3];

        // A decoder that does not start says why.
        refuse = 1;
        feed(0);
        until([&] { return stream.now().state == State::failed; });
        assert(stream.now().why == "The console's video decoder did not start.");
        refuse = 0;

        // A stream that is too large: asks for a smaller one twice; if it comes, it plays.
        const std::vector<std::uint8_t> big = file("build/ui-mac/probe/1440.h264");
        const auto feed_big = [&] { send_record(core, 'V', 1, 0, big.data(), 4000); };
        for (int turn = 0; turn < 2; ++turn)
        {
            close(core);
            stream.watch("77");
            until([&] { return asked == 5 + turn; });
            core = cores[static_cast<std::size_t>(4 + turn)];
            refuse = 1, probing = 0;
            feed_big();
            assert(recv(core, &k, 1, 0) == 1 && k == 'L' && stream.now().state == State::connecting);
            if (turn == 0) // the second request, then it gives up
            {
                usleep(200000);
                feed_big();
                while (recv(core, &k, 1, 0) == 1 && k == 'K') {}
                assert(k == 'L');
                usleep(200000);
                feed_big();
                until([&] { return stream.now().state == State::failed; });
                assert(stream.now().why.find("2560×1440") != std::string::npos);
            }
            refuse = 0, probing = -1;
        }
        feed(0);
        until([&] { return stream.now().state == State::live; });

        // Someone else, then done: the texture is released.
        close(core);
        stream.watch("78");
        until([&] { return asked == 7; });
        assert(last_path == "/api/watch?user=78" && stream.now().w == 0 && stream.now().texture == 0);
        core = cores[6];
        feed(0);
        until([&] { return stream.now().texture != 0; });
        const std::uint32_t texture = stream.now().texture;
        stream.watch("");
        assert(recv(core, &k, 1, 0) == 0);
        until([&] { return batch.find(texture) == nullptr; });
        assert(stream.now().state == State::off);
        close(core);

        // Closed in the middle.
        stream.watch("79");
        until([&] { return asked == 8; });
        feed(0);
        opus_encoder_destroy(enc);
    }
    std::puts("stream_view_test: ok");
}
