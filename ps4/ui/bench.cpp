// SPDX-License-Identifier: GPL-3.0-or-later
// On the Mac it is a program (build/bench.txt). On the PS4 it runs inside the app, if at start it finds
// the file /data/ps4-discord-ui/bench, and writes /data/ps4-discord-bench.txt.
#include "bench.hpp"

#include "app/art.hpp"
#include "emoji_art.hpp"
#include "app/shell.hpp"
#include "app/text_engine.hpp"
#include "app/tour.hpp"
#include "core/save_file.hpp"
#include "discord/sample.hpp"
#include "gfx/renderer.hpp"
#include "platform/ps5/system.hpp"
#include "sample_art.hpp"
#include "ui/fonts.hpp"
#include "film.hpp"
#ifdef __ORBIS__
#include "video_probe.hpp"
#endif

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#ifdef __ORBIS__
extern "C" int sceKernelDebugOutText(int channel, const char *text);
extern "C" const char __text_start[], __data_relro_start[]; // from link.x
#endif

namespace
{
struct Stats
{
    int frames = 0;
    double total = 0, worst = 0;
    void add(double ms)
    {
        ++frames;
        total += ms;
        worst = std::max(worst, ms);
    }
    double mean() const { return total / std::max(1, frames); }
};

double ms_since(std::int64_t start) { return static_cast<double>(hui::sys::monotonic_us() - start) / 1000.0; }

// A file of the package, read in pieces of so many bytes: how many KB and in what time.
struct Read
{
    double kb = 0, ms = 0;
};
Read time_read(const std::string &path, std::size_t piece)
{
    std::vector<char> buffer(piece);
    const std::int64_t start = hui::sys::monotonic_us();
    Read r;
    const int fd = ::open(path.c_str(), O_RDONLY);
    for (ssize_t n; fd >= 0 && (n = ::read(fd, buffer.data(), piece)) > 0;)
        r.kb += static_cast<double>(n) / 1024.0;
    if (fd >= 0)
        ::close(fd);
    r.ms = ms_since(start);
    return r;
}
} // namespace

int ps4::bench(const std::string &assets, const std::string &data_root, const char *path)
{
    using namespace hui;
    std::FILE *result = std::fopen(path, "w");
    if (result == nullptr)
        return 1;
    const auto say = [result](const char *format, auto... values)
    {
        std::fprintf(result, format, values...);
        std::fputc('\n', result);
        std::fflush(result);
    };
    say("START bench%s", "");
#ifdef __ORBIS__
    // First, while nothing is in the console's memory yet: the pages of the program not touched so far.
    std::int64_t touched = sys::monotonic_us();
    unsigned sum = 0;
    int pages = 0;
    for (const char *p = __text_start; p < __data_relro_start; p += 16384, ++pages)
        sum += static_cast<unsigned char>(*const_cast<const volatile char *>(p));
    say("the program's code: %d pages touched in %.1f ms (%u)", pages, ms_since(touched), sum);
    touched = sys::monotonic_us();
    for (int i = 0; i < 10; ++i) // 100 bytes with the end of the line
        sceKernelDebugOutText(0, "[ps4-discord] measuring: one line of a hundred bytes, to see how long the program waits for it, ok.\n");
    say("klog: %.2f ms for a line of 100 bytes", ms_since(touched) / 10);
#endif
    // About the same size, first from the disk and then from memory.
    const std::string small = assets + "/fonts/NotoSansDevanagari-VF.ttf", large = assets + "/fonts/NotoSansTelugu-VF.ttf";
    for (const char *when : {"from the disc", "from memory"})
    {
        const Read a = time_read(small, 4096), b = time_read(large, 256 * 1024);
        say("reading %s: pieces of 4 KB %.0f KB in %.1f ms, of 256 KB %.0f KB in %.1f ms", when, a.kb, a.ms, b.kb, b.ms);
    }
    save::ensure_directory(data_root);
    std::int64_t start = sys::monotonic_us();
    gfx::Renderer renderer;
    renderer.init(1);
    gfx::Font font[4];
    ui::Fonts fonts;
    ui::FontRef *refs[4] = {&fonts.regular, &fonts.semibold, &fonts.display, &fonts.mono};
    const char *names[4] = {"nunito-sans-regular", "nunito-sans-bold", "nunito-sans-extrabold", "dejavu-sans-mono"};
    for (int i = 0; i < 4; ++i)
    {
        std::string data;
        if (!save::read_file(assets + "/fonts/" + names[i] + ".huifont", &data) || !font[i].load(data))
        {
            say("END font missing: %s", names[i]);
            std::fclose(result);
            return 1;
        }
        *refs[i] = {&font[i], renderer.batch().create_font_texture(font[i])};
    }
    fonts.pixel = fonts.hand = fonts.regular;
    say("fonts: %.1f ms", ms_since(start));
    start = sys::monotonic_us();
    gfx::Shaper shaper;
    app::attach_text_engine(shaper, renderer, assets + "/fonts", {&font[0], &font[1], &font[2], &font[3]});
    say("text scripts: %.1f ms", ms_since(start));
    start = sys::monotonic_us();
    ps4::EmojiArt emoji(renderer.batch(), 1 << 20);
    emoji.load(assets + "/art/emoji.pack");
    app::ArtSet art;
    art.emoji_cell = [&emoji](int at) { return emoji.get(at); };
    ps4::SampleArt pictures_of(renderer, art);
    say("emoji: %.1f ms", ms_since(start));
    discord::Snapshot snapshot = discord::sample_snapshot();
    pictures_of.fill(snapshot);
    const std::function<void(const discord::Request &)> submit = [&](const discord::Request &r)
    { discord::apply_sample(snapshot, r); };
    app::Shell shell(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
    shell.set_reduced_motion(true); // the same screens every time

    std::vector<std::uint32_t> pixels(1920 * 1080), kept(pixels.size());
    constexpr int kThreads[] = {1, 4, 6};
    Stats draw[3], first, build, partial;
    std::string slowest;
    double slowest_ms = 0;
    app::Tour tour(shell, "Dcord");
    for (long i = 0; !tour.finished() && i < 60 * 60 * 60; ++i)
    {
        const InputFrame input = tour.step(1.0f / 60.0f);
        start = sys::monotonic_us();
        shell.update(input, 1.0f / 60.0f);
        if (tour.capture().empty())
        {
            shell.rehearse();
            continue;
        }
        discord::sample_picture(snapshot, tour.capture());
        pictures_of.fill(snapshot);
        shell.compose(renderer);
        shaper.upload(renderer.batch());
        build.add(ms_since(start));
        for (int t = 0; t < 3; ++t)
        {
            renderer.set_threads(kThreads[t]);
            if (t == 0) // the letters not drawn yet are part of this
            {
                start = sys::monotonic_us();
                renderer.present({pixels.data(), 1920, 1080, 1920});
                first.add(ms_since(start));
            }
            start = sys::monotonic_us();
            renderer.present({pixels.data(), 1920, 1080, 1920});
            const double ms = ms_since(start);
            draw[t].add(ms);
            if (t == 2 && ms > slowest_ms)
                slowest_ms = ms, slowest = tour.capture();
        }
        // As in the app: only what changed since the screen before.
        start = sys::monotonic_us();
        renderer.present({kept.data(), 1920, 1080, 1920}, true);
        partial.add(ms_since(start));
        tour.capture_done();
    }
    say("screens: %d, composing mean %.2f ms, max %.2f ms", build.frames, build.mean(), build.worst);
    for (int t = 0; t < 3; ++t)
        say("1080p, whole screen, %d threads: mean %.2f ms, max %.2f ms", kThreads[t], draw[t].mean(), draw[t].worst);
    say("1080p, first time (with new letters), 1 thread: mean %.2f ms, max %.2f ms", first.mean(), first.worst);
    say("1080p, only what changed, 6 threads: mean %.2f ms, max %.2f ms", partial.mean(), partial.worst);
    say("slowest: %s", slowest.c_str());
    // A stream over the whole screen: scaled and coloured, on one thread and on six.
    for (const auto &[w, h] : {std::pair{1920, 1080}, std::pair{1280, 720}})
    {
        const auto size = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
        std::vector<std::uint8_t> nv(size * 3 / 2);
        for (std::size_t i = 0; i < nv.size(); ++i)
            nv[i] = static_cast<std::uint8_t>(i * 7 + i / 1000);
        ps4::Picture picture;
        picture.y = nv.data(), picture.uv = nv.data() + size, picture.pitch = w, picture.width = w, picture.height = h;
        ps4::Film film;
        ps4::FilmPainter painter;
        Stats copy, one, six;
        for (int i = 0; i < 30; ++i)
        {
            start = sys::monotonic_us();
            film.take(picture, false, false);
            copy.add(ms_since(start));
            painter.prepare(film, 1920, 1080);
            const auto strip = [&](int r)
            { painter.paint(film, 0, r * 32, 1920, std::min(1080, r * 32 + 32), [&](int y) { return kept.data() + y * 1920; }); };
            start = sys::monotonic_us();
            for (int r = 0; r < 34; ++r)
                strip(r);
            one.add(ms_since(start));
            start = sys::monotonic_us();
            renderer.each(34, strip);
            six.add(ms_since(start));
        }
        say("stream %dx%d over the whole screen: copy %.2f ms, one thread %.2f ms (max %.2f), 6 threads %.2f ms (max %.2f)", w, h, copy.mean(), one.mean(), one.worst, six.mean(), six.worst);
    }
#ifdef __ORBIS__
    for (const char *name : {"720", "1080", "window", "1440", "2160"})
        say("the console's decoder, %s", ps4::probe_video(data_root + "/../film/" + name).c_str());
#endif
    say("END failed=%d", build.frames == 64 ? 0 : 1);
    std::fclose(result);
    return build.frames == 64 ? 0 : 1;
}

#ifndef __ORBIS__
int main() { return ps4::bench("app/assets", "build/bench-data", "build/bench.txt"); }
#endif
