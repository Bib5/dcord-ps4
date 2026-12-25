// SPDX-License-Identifier: AGPL-3.0-or-later
// Dcord as a part of another app (ps4/ui/inside.hpp), on the Mac: the other app has the screen first, gives
// it away, gets it back with Circle on Home, and gives it away again. In between Dcord neither draws nor
// reads the controller, and the account stays connected.
#define DCORD_INSIDE 1
#define INSIDE_TEST 1
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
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

// The console as Orbita found it on 25.12.2026: the account's folder does not open, so there is no key; the
// background program that runs, with its account, tells its state to everyone but the rest only to who has
// the key; the PayLoader takes what we send.
static std::atomic<std::size_t> taken_in{0};
static void serve(int port, void (*one)(int))
{
    static struct { int fd; void (*one)(int); } jobs[2];
    static int n;
    auto *job = &jobs[n++];
    *job = {app_core_listen(port), one};
    pthread_t t;
    pthread_create(&t, nullptr, [](void *p) -> void *
                   {
                       auto *j = static_cast<decltype(job)>(p);
                       for (int fd; (fd = accept(j->fd, nullptr, nullptr)) >= 0; close(fd))
                           j->one(fd);
                       return nullptr; }, job);
}
static void take(int fd)
{
    static char part[65536];
    for (ssize_t n; (n = recv(fd, part, sizeof part, 0)) > 0; usleep(2000))
        taken_in += static_cast<std::size_t>(n);
}

static pid_t program;
static int locked_out(dcord::Host &host)
{
    using namespace hui::pad_bits;
    locked = true;
    serve(19090, take);
    dcord::show(host);
    check("without the key it takes the screen all the same", until([] { return flips > 0; }, 5000));
    for (const std::uint32_t b : {kCross, kDown, kUp, kDown, kCross, kCircle, kRight, kSquare, kTriangle, kOptions, kR1, kL1})
        press(b), dcord::show(host);
    check("a program goes to the PayLoader", until([] { return taken_in > 1000000; }, 5000));
    std::printf("     %zu bytes\n", taken_in.load());
    usleep(12000000); // it does not answer; the core of the app itself starts
    for (const std::uint32_t b : {kCross, kCircle, kDown, kCross, kCircle})
        press(b), dcord::show(host);
    dcord::hide();
    check("and leaves it", until([] { return !dcord::shown(); }, 2000));
    std::fflush(stdout);
    kill(program, SIGKILL), waitpid(program, nullptr, 0); // its ports are free for the next test
    _exit(ok ? 0 : 1);
}

int main(int argc, char **argv)
{
    using namespace hui::pad_bits;
    if (argc > 2 && (program = fork()) == 0) // the background program, with a key of its own
    {
        if (app_core_tls() != 0 || app_core_key() != 0 || app_core_serve(app_core_listen(9041), 9041) != 0)
            _exit(1);
        start_core();
        for (int i = 0; i < 60 && getppid() != 1; ++i)
            sleep(1);
        _exit(0);
    }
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
    if (argc > 2)
        return usleep(700000), host.assets = argv[2], locked_out(host); // argv[2]: assets with the background program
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
