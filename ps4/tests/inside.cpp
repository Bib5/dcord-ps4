// SPDX-License-Identifier: AGPL-3.0-or-later
// Dcord as a part of another app (ps4/ui/inside.hpp), on the Mac: the other app has the screen first, gives
// it away, gets it back with Circle on Home, and gives it away again. In between Dcord neither draws nor
// reads the controller, and the account stays connected.
#define DCORD_INSIDE 1
#define INSIDE_TEST 1
#include "app_main.cpp"

static std::atomic<std::uint32_t> held{0};

#ifdef HOST_PROGRAM // the other app is a real one, with a test of its own: only the simulated console and Discord are from here
extern "C" std::uint32_t host_buttons(void);
extern "C" std::uint32_t *host_front(void) { return front; }
extern "C" int host_flips(void) { return flips; }
#else
static std::uint32_t host_buttons() { return held; }
#endif
static std::uint32_t *theirs[2]; // the other app's own pictures, numbers 0 and 1
static std::atomic<int> reads{0};
extern "C" int scePadRead(int, void *samples, int)
{
    ++reads;
    auto *raw = static_cast<unsigned char *>(samples);
    std::memset(raw, 0, 120);
    raw[4] = raw[5] = raw[6] = raw[7] = 128;
    raw[0x4c] = 1; // connected
    const std::uint32_t buttons = host_buttons();
    std::memcpy(raw, &buttons, 4);
    return 1;
}
#ifndef HOST_PROGRAM
static bool until(bool (*what)(), int ms)
{
    for (int i = 0; i < ms && !what(); ++i)
        usleep(1000);
    return what();
}
static void press(std::uint32_t button) { held = button, usleep(60000), held = 0, usleep(400000); }

int main()
{
    using namespace hui::pad_bits;
    mkdir("build", 0755), mkdir(DATA_ROOT, 0755), mkdir(DATA_ROOT "/ps4-discord-ui", 0755);
    std::remove(DATA_ROOT "/ps4-discord-ui/settings.bin");
    // The other app: two pictures of its own, one of them on the screen.
    const int video = sceVideoOutOpen(255, 0, 0, nullptr);
    void *own[2];
    for (int i = 0; i < 2; ++i)
        theirs[i] = static_cast<std::uint32_t *>(own[i] = std::calloc(1920 * 1080, 4)), std::fill_n(theirs[i], 1920 * 1080, 0xff112233u);
    sceVideoOutRegisterBuffers(video, 0, own, 2, nullptr);
    sceVideoOutSubmitFlip(video, 0, 1, 1);

    static int before;
    static dcord::Host host;
    host.video = video, host.first_picture = 4, host.pad = 1, host.user = 1;
    host.assets = "app/assets", host.name = "Orbita";
    check("nothing runs before it is asked for", !dcord::now().started && !dcord::shown() && reads == 0);
    before = flips;
    std::int64_t from = us();
    dcord::show(host);
    check("it takes the screen", dcord::shown() && until([] { return flips > before && front != theirs[0] && front != theirs[1]; }, 5000));
    std::printf("the first start: %.0f ms\n", static_cast<double>(us() - from) / 1000.0);
    usleep(1500000);
    check("the account is there", dcord::now().started && !dcord::now().failed);

    press(kRight), press(kLeft);
    press(kCircle); // on Home
    check("Circle on Home gives the screen back", until([] { return !dcord::shown(); }, 1000));
    sceVideoOutSubmitFlip(video, 1, 1, 2);
    before = flips;
    const int asked = reads;
    usleep(1200000);
    check("hidden, it draws nothing and reads no button", flips == before && reads == asked && front == theirs[1]);
    check("the other app's pictures are as it left them", std::all_of(theirs[0], theirs[0] + 1920 * 1080, [](std::uint32_t p) { return p == 0xff112233u; }) &&
                                                              std::all_of(theirs[1], theirs[1] + 1920 * 1080, [](std::uint32_t p) { return p == 0xff112233u; }));
    held = kCross; // still pressed from choosing the tile
    from = us();
    dcord::show(host);
    check("it comes back at once", until([] { return flips > before && front != theirs[1]; }, 1000));
    std::printf("the second time: %.0f ms\n", static_cast<double>(us() - from) / 1000.0);
    usleep(300000), held = 0, usleep(300000);
    press(kCircle);
    check("a button from before opened nothing: Circle still leaves", until([] { return !dcord::shown(); }, 1000));

    // An incoming call, a message: seen from the other app.
    check("it says what it knows", !dcord::now().call && dcord::now().unread >= 0);
    std::fflush(stdout);
    _exit(ok ? 0 : 1);
}
#endif
