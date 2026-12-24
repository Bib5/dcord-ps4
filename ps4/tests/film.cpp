// SPDX-License-Identifier: GPL-3.0-or-later
// ps4/ui/film.hpp against a plain floating-point calculation, for various sizes and colours; then
// ps4/ui/video.cpp: what reaches the screen with a film under the interface, when either one changes, and
// when the picture for the screen becomes one of 1280 x 720, or again one of 1920 x 1080.
#include "film.hpp"
#include "video.hpp"

#include <orbis/VideoOut.h>

#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

using namespace hui;
static std::uint32_t *images[4], *front;
static bool shares; // the console lets two pictures be in the same memory
extern "C"
{
int sceVideoOutOpen(int, int, int, const void *) { return 1; }
void sceVideoOutSetBufferAttribute(OrbisVideoOutBufferAttribute *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
int sceVideoOutRegisterBuffers(int, int first, void *const *b, int, const OrbisVideoOutBufferAttribute *)
{
    assert(images[first] == nullptr);
    if (first != 0 && b[0] == images[0] && !shares)
        return -1;
    return images[first] = static_cast<std::uint32_t *>(b[0]), images[first + 1] = static_cast<std::uint32_t *>(b[1]), first / 2;
}
int sceVideoOutSetFlipRate(int, int) { return 0; }
int sceVideoOutIsFlipPending(int) { return 0; }
int sceVideoOutGetFlipStatus(int, OrbisVideoOutFlipStatus *) { return -1; }
int sceVideoOutSubmitFlip(int, int index, unsigned, std::int64_t) { return front = images[index], 0; }
std::size_t sceKernelGetDirectMemorySize(void) { return 1u << 30; }
int sceKernelAllocateDirectMemory(off_t, off_t, std::size_t, std::size_t, int, off_t *) { return 0; }
int sceKernelMapDirectMemory(void **at, std::size_t size, int, int, off_t, std::size_t align) { return posix_memalign(at, align, size); }
int sceKernelMunmap(void *at, std::size_t) { return free(at), 0; }
int sceKernelReleaseDirectMemory(off_t, std::size_t) { return 0; }
int sceKernelUsleep(unsigned n) { return usleep(n); }
}
namespace hui::sys
{
void log(const char *, ...) {}
std::int64_t monotonic_us() { return 0; }
} // namespace hui::sys

static ps4::Film made(int w, int h, bool bt601, bool full, unsigned seed)
{
    std::srand(seed);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(w) * static_cast<std::size_t>(h + (h + 1) / 2));
    const int kind = static_cast<int>(seed % 3); // noise, smooth gradients, colours at the limits
    for (std::size_t i = 0; i < data.size(); ++i)
    {
        const int x = static_cast<int>(i % static_cast<std::size_t>(w)), y = static_cast<int>(i / static_cast<std::size_t>(w));
        data[i] = static_cast<std::uint8_t>(kind == 0 ? std::rand() % 256 : kind == 1 ? 128 + 100 * std::sin((x / 2 * 2 + (x & 1) * (y >= h) * 40) * 0.02 + y * 0.03) : (x / 32 + y / 16) % 2 != 0 ? 255 : 0);
    }
    ps4::Picture p;
    p.y = data.data(), p.uv = data.data() + w * h, p.pitch = w, p.width = w, p.height = h;
    ps4::Film film;
    film.take(p, bt601, full);
    return film;
}

static double sample(const std::uint8_t *at, int pitch, int w, int h, int step, double x, double y)
{
    x = std::clamp(x, 0.0, w - 1.0), y = std::clamp(y, 0.0, h - 1.0);
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
    const double a = at[y0 * pitch + x0 * step] * (1 - x + x0) + at[y0 * pitch + x1 * step] * (x - x0);
    const double b = at[y1 * pitch + x0 * step] * (1 - x + x0) + at[y1 * pitch + x1 * step] * (x - x0);
    return a * (1 - y + y0) + b * (y - y0);
}

static void colours()
{
    double worsts[3] = {}, total = 0; // noise, a smooth picture, squares with hard edges
    long count = 0;
    unsigned seed = 0;
    for (const auto &[w, h, W, H] : std::initializer_list<std::array<int, 4>>{{1280, 720, 1920, 1080}, {1920, 1080, 1920, 1080}, {1106, 718, 1664, 1080}, {638, 358, 1920, 1078}, {854, 480, 1920, 1080}, {720, 1280, 608, 1080}, {16, 16, 1080, 1080}, {1920, 1088, 1906, 1080}, {1280, 720, 1280, 720}, {1106, 718, 1106, 718}})
        for (int m = 0; m < 4; ++m, ++seed)
        {
            const ps4::Film film = made(w, h, m & 1, m & 2, seed);
            ps4::FilmPainter painter;
            painter.prepare(film, W, H);
            std::vector<std::uint32_t> out(static_cast<std::size_t>(W) * static_cast<std::size_t>(H) + 1, 0x12345678u);
            for (int y = 0; y < H; y += 32)
                for (int x = 0; x < W; x += 128) // in pieces, as it is drawn
                    painter.paint(film, x, y, std::min(W, x + 128), std::min(H, y + 32), [&](int r) { return out.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(W); });
            assert(out.back() == 0x12345678u); // nothing written past the edge
            const double kr = m & 1 ? 0.299 : 0.2126, kb = m & 1 ? 0.114 : 0.0722, kg = 1 - kr - kb, ys = m & 2 ? 1 : 255.0 / 219, cs = m & 2 ? 1 : 255.0 / 224;
            for (int y = 0; y < H; y += 7)
                for (int x = 0; x < W; ++x)
                {
                    const double sx = static_cast<double>(w) / W, sy = static_cast<double>(h) / H;
                    const double l = (sample(film.y(0), film.pitch, w, h, 1, (x + 0.5) * sx - 0.5, (y + 0.5) * sy - 0.5) - (m & 2 ? 0 : 16)) * ys;
                    const double cx = ((x / 2 * 2 + 1) * sx - 0.5) / 2, cy = ((y / 2 * 2 + 1) * sy - 1) / 2;
                    const double u = (sample(film.uv(0), film.pitch, (w + 1) / 2, (h + 1) / 2, 2, cx, cy) - 128) * cs, v = (sample(film.uv(0) + 1, film.pitch, (w + 1) / 2, (h + 1) / 2, 2, cx, cy) - 128) * cs;
                    const double want[3] = {l + 2 * (1 - kr) * v, l - 2 * (1 - kb) * kb / kg * u - 2 * (1 - kr) * kr / kg * v, l + 2 * (1 - kb) * u};
                    const std::uint32_t got = out[static_cast<std::size_t>(y) * static_cast<std::size_t>(W) + static_cast<std::size_t>(x)];
                    assert(got >> 24 == 255);
                    for (int c = 0; c < 3; ++c, ++count)
                    {
                        const double off = std::fabs(std::clamp(want[c], 0.0, 255.0) - (got >> 8 * c & 255));
                        worsts[seed % 3] = std::max(worsts[seed % 3], off), total += off;
                    }
                }
        }
    std::printf("colours and scaling: %ld values, mean deviation %.2f of 255; largest %.1f in a smooth picture, %.1f at hard edges, %.1f in noise\n", count,
                total / static_cast<double>(count), worsts[1], worsts[2], worsts[0]);
    // The weights are in 1/64, so the deviation grows between two very different pixels.
    assert(worsts[1] < 2.5 && worsts[2] < 8.0 && worsts[0] < 9.0 && total / static_cast<double>(count) < 0.6);
}

// The screen against the same shapes over the same film as an ordinary picture, drawn in ordinary memory.
static void screens()
{
    std::fill(std::begin(images), std::end(images), nullptr);
    ps4::Video video;
    assert(video.open());
    gfx::Renderer renderer, plain;
    renderer.init(4), plain.init(1);
    std::vector<std::uint32_t> want(1920 * 1080);
    ps4::ShownFilm film;
    film.film = made(1106, 718, false, false, 1);
    const std::uint32_t live = renderer.batch().adopt_texture(1, 1, {0xff000000u, 0xff000000u});
    renderer.batch().find(live)->live = &film;
    ps4::Film before;
    int checked = 0, kept = 0, partly = 0, smaller = 0;
    for (int step = 0; step < 24; ++step)
    {
        const bool under = step >= 3 && step < 19, small = under && step % 3 == 1;
        const int W = small ? 1280 : 1920, H = small ? 720 : 1080;
        assert(!small || video.small());
        assert(images[2] == nullptr || (images[2] == images[0]) == shares);
        smaller += small;
        if (step == 12)
            film.film = made(1152, 720, false, false, 4); // its edges are inside the pieces
        else if (under && step % 4 == 3) // only a corner of it is something else
        {
            for (int y = 200; y < 300; ++y)
                std::memset(film.film.data.data() + static_cast<std::ptrdiff_t>(y) * film.film.pitch + 301, step * 9, 150);
            for (int y = 100; y < 150; ++y)
                std::memset(film.film.data.data() + static_cast<std::ptrdiff_t>(film.film.height + y) * film.film.pitch + 300, step * 5, 150);
            film.film.add_up();
        }
        else if (under && step % 2 == 1)
            film.film = made(film.film.width, film.film.height, false, false, static_cast<unsigned>(3 * step + 1));
        film.fit(W, H);
        film.prepare(before);
        before = film.film;
        ++renderer.batch().find(live)->version;
        const gfx::Box at = ps4::film_place(film.film.width, film.film.height, W, H), given = ps4::film_place(film.film.width, film.film.height);
        const int w = at.x1 - at.x0, h = at.y1 - at.y0;
        std::vector<std::uint32_t> whole(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) + 1);
        ps4::FilmPainter painter;
        painter.prepare(film.film, w, h);
        for (int y = 0; y < h; y += 32) // in the screen's pieces, not in the film's
            painter.paint(film.film, 0, y, w, std::min(h, y + 32), [&](int row) { return whole.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(w); });
        const std::uint32_t still = plain.batch().adopt_texture(w, h, std::move(whole));
        const auto shapes = [&](gfx::DrawList &list, std::uint32_t texture, const gfx::Box &place, float up)
        {
            list.rounded_rect({0, 0, 1920, 1080}, 0.0f, gfx::Color::rgb(under ? 0 : 0x203040));
            if (under)
                list.image(texture, {static_cast<float>(place.x0) * up, static_cast<float>(place.y0) * up, static_cast<float>(place.x1 - place.x0) * up, static_cast<float>(place.y1 - place.y0) * up}, gfx::kFullUv, gfx::Color::rgb(0xffffff));
            if (step % 4 != 0)
            {
                list.rounded_rect({0, 0, 1920, 130}, 0.0f, gfx::Color::rgb(0, 0.88f));
                list.gradient_rect({0, 130, 1920, 60}, 0.0f, gfx::Color::rgb(0, 0.88f), gfx::Color::rgb(0, 0.0f));
                list.rounded_rect({100.0f + 40.0f * static_cast<float>(step), 300, 333, 222}, 40.0f, gfx::Color::rgb(0xff8020));
            }
        };
        gfx::DrawList a, b;
        shapes(a, live, given, 1.0f), shapes(b, still, at, small ? 1.5f : 1.0f);
        plain.begin(), plain.draw(b), plain.present({want.data(), W, H, W});
        // Twice: the second time nothing is new, and the screen stays as it is.
        for (int time = 0; time < 2; ++time)
        {
            renderer.begin(), renderer.draw(a);
            bool shown = false;
            const std::uint32_t *const was = front;
            assert(video.show(renderer, shown, small));
            kept += time == 1 && !shown;
            partly += time == 0 && under && step % 4 == 3 && step > 4 && renderer.changed().size() < 510;
            assert(time == 1 || shown);
            assert(!shown || front != was); // never into what the screen reads
            for (int i = 0; i < W * H; ++i)
                for (int c = 0; c < 32; c += 8)
                    if (const int x = want[static_cast<std::size_t>(i)] >> c & 255, got = front[i] >> c & 255; std::abs(x - got) > 1)
                        std::printf("step %d (%d), x %d y %d: %d instead of %d\n", step, time, i % W, i / W, got, x), std::abort();
            ++checked;
        }
    }
    assert(kept == 24 && partly > 0 && smaller == 5);
    // A film counts as alone with a whole page hidden under it, but not with text over it.
    for (const bool over : {false, true})
    {
        gfx::DrawList list;
        const auto page = [&] { for (int i = 0; i < 40; ++i) list.rounded_rect({static_cast<float>(40 * i), 500, 30, 30}, 4.0f, gfx::Color::rgb(0xffffff)); };
        if (!over)
            page();
        list.rounded_rect({0, 0, 1920, 1080}, 0.0f, gfx::Color::rgb(0));
        list.image(live, {0, 0, 1920, 1080}, gfx::kFullUv, gfx::Color::rgb(0xffffff));
        if (over)
            page();
        renderer.begin(), renderer.draw(list);
        assert(renderer.only_film() == !over);
    }
    std::printf("%d whole screens, with and without a film, with the interface on top, %d of them 1280 x 720: the same (at most 1 of 255)\n", checked, 2 * smaller);
}

int main()
{
    colours();
    screens();
    shares = true;
    screens();
}
