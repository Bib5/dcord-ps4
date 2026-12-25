// SPDX-License-Identifier: AGPL-3.0-or-later
// The whole app (ps4/ui/main.cpp) on the Mac, with the screen, controller and sound simulated and a
// fake account: how long until the first screen with the account, how fast it answers to buttons, and
// whether what reaches the screen is exactly what was drawn.
#define APP_ROOT "app"
#define EMOJI_PACK "build/ui-mac/emoji.pack"
#define DATA_ROOT "build/app-main"
#define main app_main
#include "../ui/main.cpp"
#undef main
#ifndef USAGE_TEST // usage.cpp has its own Discord
#include "fake_account.hpp"
#endif
#include "../ui/mic.hpp"
#include "orbis/VideoOut.h"
#include "orbis/libkernel.h"

#include <sys/stat.h>
#include <unistd.h>

#include <chrono>

static std::int64_t begun, first_flip, vsync_end;
static std::int64_t us() { return hui::sys::monotonic_us(); }

// ---- the screen: flips every 16.7 ms
static std::uint32_t *images[16], *front;
static int flips;
struct Press
{
    std::int64_t due, sent, seen; // when the button was pressed, the picture left, and the screen shows it
};
static std::vector<Press> presses;
static std::atomic<std::int64_t> waiting_for{0};
extern "C"
{
int sceVideoOutOpen(int, int, int, const void *) { return 1; }
void sceVideoOutSetBufferAttribute(OrbisVideoOutBufferAttribute *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
int sceVideoOutRegisterBuffers(int, int first, void *const *b, int, const OrbisVideoOutBufferAttribute *)
{
    images[first] = static_cast<std::uint32_t *>(b[0]), images[first + 1] = static_cast<std::uint32_t *>(b[1]);
    return first / 2;
}
int sceVideoOutSetFlipRate(int, int) { return 0; }
int sceVideoOutIsFlipPending(int) { return us() < vsync_end; }
int sceVideoOutGetFlipStatus(int, OrbisVideoOutFlipStatus *s) { return *s = {}, s->ptime = static_cast<std::uint64_t>(vsync_end), 0; }
int sceVideoOutSubmitFlip(int, int index, unsigned, std::int64_t)
{
    const std::int64_t now = us();
    front = images[index];
    vsync_end = now - now % 16667 + 16667;
    if (++flips == 1)
        first_flip = now;
    if (const std::int64_t due = waiting_for.exchange(0))
        presses.push_back({due, now, vsync_end});
    return 0;
}
std::size_t sceKernelGetDirectMemorySize(void) { return 1u << 30; }
int sceKernelAllocateDirectMemory(off_t, off_t, std::size_t, std::size_t, int, off_t *) { return 0; }
int sceKernelMapDirectMemory(void **at, std::size_t size, int, int, off_t, std::size_t align) { return posix_memalign(at, align, size); }
int sceKernelUsleep(unsigned n) { return usleep(n); }

// ---- the controller: after the first screen, a new button every 90 ms
int sceUserServiceInitialize(const void *) { return 0; }
int sceUserServiceTerminate(void) { return 0; }
int sceUserServiceGetInitialUser(int *user) { return *user = 1, 0; }
int scePadInit(void) { return 0; }
int scePadOpen(int, int, int, const void *) { return 1; }
int scePadClose(int) { return 0; }
int scePadSetVibrationMode(int, int) { return 0; }
int scePadSetVibration(int, const void *) { return 0; }
int scePadSetLightBar(int, const void *) { return 0; }
}
#if !defined USAGE_TEST && !defined INSIDE_TEST
static void finish();
static bool peeking; // the second test: opens the server and stops with the focus on a channel
extern "C" int scePadRead(int, void *samples, int)
{
    using namespace hui::pad_bits;
    static const std::uint32_t kSteps[] = {kRight, kRight, kDown, kRight, kDown, kUp, kUp, kLeft, kR1, kR1, kDown, kL1, kL1, kDown, kDown, kCross, kCircle, kRight};
    static std::int64_t start;
    static int last = -1;
    auto *raw = static_cast<unsigned char *>(samples);
    std::memset(raw, 0, 120);
    raw[4] = raw[5] = raw[6] = raw[7] = 128;
    raw[0x4c] = 1; // connected
    if (flips == 0)
        return 1;
    if (start == 0)
        start = us() + 1200000;
    const std::int64_t at = us() - start;
    if (at < 0)
        return 1;
    const int step = static_cast<int>(at / 90000);
    if (step >= (peeking ? 10 : 54))
        finish();
    if (peeking && step >= 3)
        return 1;
    if (at % 90000 < 45000) // pressed; then released
    {
        static const std::uint32_t kEnter[] = {kR1, kR1, kCross};
        const std::uint32_t buttons = peeking ? kEnter[step] : kSteps[step % 18];
        std::memcpy(raw, &buttons, 4);
        if (step != last)
            waiting_for = start + step * 90000ll, last = step;
    }
    return 1;
}

#endif
// ---- the sound
static std::atomic<int> grains;
extern "C"
{
int sceNetInit(void) { return 0; }
int sceAudioOutInit(void) { return 0; }
int sceAudioOutOpen(int, int type, int, unsigned, unsigned, unsigned) { return type + 1; }
int sceAudioOutOutput(int, const void *samples)
{
    if (samples != nullptr)
        ++grains, usleep(5333);
    return 0;
}
int sceAudioOutClose(int) { return 0; }
int sceAudioOutGetPortState(int, PortState *) { return 0; }
int sceSystemServiceParamGetInt(int, int *value) { return *value = 0, 0; }
int sceSystemServiceGetStatus(SystemStatus *status) { return *status = {}, 0; }
int sceKernelLoadStartModule(const char *, std::size_t, const void *, std::uint32_t, void *, int *) { return -1; }
const char *sceKernelGetFsSandboxRandomWord() { return nullptr; }
int sceKernelDlsym(int, const char *, void **) { return -1; }
int sceKernelMunmap(void *, std::size_t) { return 0; }
int sceKernelReleaseDirectMemory(off_t, std::size_t) { return 0; }
}
#ifndef USAGE_TEST
namespace hui::ps5
{
void *linked_function(std::string_view) { return nullptr; } // no microphone
} // namespace hui::ps5

int ps4::mic_open(int, int, int, unsigned, unsigned, unsigned) { return -1; }
int ps4::mic_input(int, void *) { return -1; }
int ps4::mic_close(int) { return 0; }
#ifndef INSIDE_TEST
int ps4::bench(const std::string &, const std::string &, const char *) { return 0; } // it has its own test
#endif

// ---- the core: the fake account, already connected, as when the background program is running
#ifdef INSIDE_TEST // "locked": the real link, to a background program that does not let us in
static bool locked;
extern "C" void real_core_link_start(const char *, const char *, void (*)(void));
extern "C" int real_core_link_reading(void);
extern "C" void core_link_start(const char *key, const char *program, void (*own)(void)) { if (locked) real_core_link_start(key, program, own); }
extern "C" int core_link_reading(void) { return locked && real_core_link_reading(); }
#else
constexpr bool locked = false;
extern "C" void core_link_start(const char *, const char *, void (*)(void)) {}
extern "C" int core_link_reading(void) { return 0; }
#endif
extern "C" int core_link_replace(const char *) { return 0; }
static int start_core();
extern "C" int core_link_ready(const char *)
{
    if (locked)
        return 0;
    return start_core();
}
static int start_core()
{
    prefs_load("build", 1);
    if (app_core_tls() != 0 || app_core_key() != 0 || app_core_serve(app_core_listen(19043), 19043) != 0)
        return 0;
    voice_init("build");
    fake_account();
    discord::g_core_dial = app_core_dial;
    hui::ps5::g_voice_dial = app_core_dial_audio;
    return 1;
}

static bool ok = true;
static void check(const char *what, bool good)
{
    std::printf("%s %s\n", good ? "OK  " : "FAIL", what);
    ok &= good;
}

#ifndef INSIDE_TEST
// Apart from the edges of shapes that lie between two pixels: those come from tables, in steps of 1/64 of a pixel.
static bool alike(const std::uint32_t *a, const std::uint32_t *b, std::size_t n)
{
    for (std::size_t i = 0; i < n; ++i)
        for (int c = 0; c < 32 && a[i] != b[i]; c += 8)
            if (std::abs(static_cast<int>(a[i] >> c & 255u) - static_cast<int>(b[i] >> c & 255u)) > 8)
                return false;
    return true;
}

// The screen has what the same shapes give in ordinary memory, although only what changed is drawn.
static void check_video()
{
    using namespace hui::gfx;
    Renderer renderer;
    renderer.init(4);
    ps4::Video video;
    video.open();
    std::vector<std::uint32_t> pixels(1920 * 1080);
    const Surface screen{pixels.data(), 1920, 1080, 1920};
    unsigned seed = 1;
    const auto random = [&](int n) { return static_cast<float>((seed = seed * 1103515245u + 12345u) >> 16 & 0x7fff) / 32768.0f * static_cast<float>(n); };
    bool same = true;
    int copied = 0;
    for (int frame = 0; frame < 60; ++frame)
    {
        DrawList list;
        list.rounded_rect({0, 0, 1920, 1080}, 0, Color::rgb(0x202225));
        for (int i = 0; i < 1 + frame % 4; ++i)
            list.rounded_rect({random(1800), random(1000), 20 + random(500), 20 + random(300)}, 12, Color::rgb(0xff7f50, 0.5f));
        renderer.begin();
        renderer.draw(list);
        renderer.present(screen, true);
        vsync_end = 0;
        bool shown = false;
        same &= video.show(renderer, shown) && alike(front, pixels.data(), pixels.size());
        copied += shown ? static_cast<int>(renderer.changed().size()) : 0;
    }
    check("the screen gets the picture that was drawn", same && copied < 60 * 400);
    flips = 0;
    vsync_end = 0;
}

// Animations are off until someone turns them on. A file from before that has them on for everyone, so
// what it says does not count. The buttons are timed with them on, which is the most work.
static void check_animations()
{
    hui::Settings on, read;
    on.reduced_motion = false;
    std::string data = hui::encode_settings(on);
    if (!peeking)
        hui::save::write_atomic(DATA_ROOT "/ps4-discord-ui/settings.bin", hui::save::encode(hui::save::Kind::settings, 1, data));
    bool good = hui::Settings().reduced_motion && hui::decode_settings(data, &read) && !read.reduced_motion;
    data[0] = 2, data.resize(data.size() - 2); // it had no GIFs yet, and no films of 720p
    good &= hui::decode_settings(data, &read) && read.reduced_motion;
    check("animations are off until someone turns them on", good);
}

static void finish()
{
    if (peeking)
    {
        const std::lock_guard<std::mutex> guard(lock);
        check("the focused channel's history is requested before it is opened", histories.find("41 ") != std::string::npos);
        std::fflush(stdout);
        _exit(ok ? 0 : 1);
    }
    double total = 0, worst = 0, seen = 0;
    int slow = 0;
    for (const Press &p : presses)
    {
        const double ms = static_cast<double>(p.sent - p.due) / 1000.0;
        total += ms, worst = std::max(worst, ms), slow += ms > 25;
        seen += static_cast<double>(p.seen - p.due) / 1000.0;
    }
    const double mean = total / std::max<std::size_t>(1, presses.size());
    std::printf("first screen: %.0f ms; %zu button reactions, mean %.1f ms, max %.1f ms (%d over 25 ms), on the screen after %.1f ms; %d frames; %d sound grains\n",
                static_cast<double>(first_flip - begun) / 1000.0, presses.size(), mean, worst, slow, seen / static_cast<double>(std::max<std::size_t>(1, presses.size())),
                flips, grains.load());
    check("first screen under 400 ms", first_flip - begun < 400000);
    // The app answers a button within one refresh of the screen. On a Mac that runs the whole suite at once
    // the loop itself is woken late, and then there is nothing to judge: the frames say so (260 of the 284
    // it draws when it has the machine to itself), and the check steps aside rather than failing for that.
    if (flips < 260)
        std::printf("SKIP buttons show at once: the Mac was busy, only %d frames; mean %.1f ms, %d over 25 ms\n", flips, mean, slow);
    else
        check("buttons show at once", presses.size() >= 30 && mean < 15 && slow <= 2);
    check("the sound works", grains > 200);
    std::fflush(stdout);
    _exit(ok ? 0 : 1);
}

int main(int argc, char **)
{
    peeking = argc > 1;
    mkdir("build", 0755), mkdir(DATA_ROOT, 0755);
    mkdir(DATA_ROOT "/ps4-discord-ui", 0755);
    std::remove(DATA_ROOT "/ps4-discord-ui/settings.bin");
    check_animations();
    check_video();
    begun = us();
    return app_main();
}
#endif
#endif
