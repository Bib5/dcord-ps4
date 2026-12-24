// SPDX-License-Identifier: AGPL-3.0-or-later
// A cold start, as after a restart of the console: the real app and background program in their own
// processes, the console's disc (slow_disc.c), its PayLoader and Discord with the times measured there.
// How long until the first screen, until Home shows the account, and until it is up to date.
#define USAGE_TEST
#include "app_main.cpp"
#include "fake_account.hpp"

#include <mach-o/dyld.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>

extern "C"
{
#include "../prx/game.h"
#include "browser_storage.h"
#include "gateway.h"
#include "remote_auth.h"
#include <arpa/inet.h>
int resident_main(int argc, char **argv);

// ---- measured on the console: from the program's last byte until it runs, and from there until READY
constexpr int kPayLoaderMs = 1150, kDiscordMs = 1050;
int gateway_run(const char *)
{
    usleep(kDiscordMs * 1000);
    fake_account();
    for (;;)
        pause();
}
void gateway_switch(int) {}
int gateway_switching(void) { return 0; }
void gateway_retry(void) {}
void gateway_watch_suspend(void) {}
void gateway_poke(void) {}
int gateway_subscribe(const char *) { return 0; }
int gateway_send(const char *) { return 0; }
void remote_auth_restart(void) {}
unsigned remote_auth_restarts(void) { return 0; }
int remote_auth_login(char *, std::size_t) { return -1; }
void console_look(console_state *out) { std::memset(out, 0, sizeof *out), out->app_present = 1; }
std::int64_t game_last_sound(const console_state *) { return 0; }
int game_load_plugin(const console_state *, const char *) { return 0; }
int game_firmware_ok(void) { return 1; }
int scePadRead(int, void *samples, int)
{
    auto *raw = static_cast<unsigned char *>(samples);
    std::memset(raw, 0, 120);
    raw[4] = raw[5] = raw[6] = raw[7] = 128, raw[0x4c] = 1;
    return 1;
}
}
namespace hui::ps5
{
void *linked_function(std::string_view) { return nullptr; }
} // namespace hui::ps5
int ps4::mic_open(int, int, int, unsigned, unsigned, unsigned) { return -1; }
int ps4::mic_input(int, void *) { return -1; }
int ps4::mic_close(int) { return 0; }
int ps4::bench(const std::string &, const std::string &, const char *) { return 0; }

static char self[1024];
static pid_t run(const char *as, bool slow, int *lines)
{
    int ends[2] = {-1, -1};
    if (lines != nullptr)
        pipe(ends);
    const pid_t p = fork();
    if (p == 0)
    {
        if (lines != nullptr)
            dup2(ends[1], 1), dup2(ends[1], 2), close(ends[0]), close(ends[1]);
        else
            std::freopen("build/start-core.txt", "w", stdout), dup2(1, 2);
        if (slow)
            setenv("DYLD_INSERT_LIBRARIES", SLOW_DISC, 1);
        execl(self, self, as, nullptr);
        _exit(127);
    }
    if (lines != nullptr)
        close(ends[1]), *lines = ends[0];
    return p;
}

struct Times
{
    double screen = 0, home = 0, live = 0, sent = 0;
};
static Times start(bool slow, bool until_kept)
{
    const int loader = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(loader, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_port = htons(9090), a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(loader, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(loader, 2) != 0)
        std::puts("FAIL port 9090 is taken"), std::exit(1);
    const std::int64_t from = us();
    const auto ms = [from] { return static_cast<double>(us() - from) / 1000.0; };
    int lines = -1, got = -1;
    const pid_t app = run("app", slow, &lines);
    pid_t core = 0;
    double core_due = 0;
    Times t;
    bool remembered = false;
    std::string text;
    while (ms() < 12000 && (t.live == 0 || (until_kept && access(DATA_ROOT "/ps4-discord/home", F_OK) != 0)))
    {
        pollfd p[] = {{lines, POLLIN, 0}, {got >= 0 ? got : loader, POLLIN, 0}};
        poll(p, 2, 5);
        char buf[65536];
        if (p[1].revents != 0)
        {
            if (got < 0)
                got = accept(loader, nullptr, nullptr);
            else if (recv(got, buf, sizeof buf, 0) <= 0)
                close(got), got = -1, t.sent = ms(), core_due = t.sent + kPayLoaderMs;
        }
        if (core_due > 0 && core == 0 && ms() >= core_due)
            core = run("core", false, nullptr);
        if (p[0].revents == 0)
            continue;
        const ssize_t n = read(lines, buf, sizeof buf);
        if (n <= 0)
            break;
        text.append(buf, static_cast<std::size_t>(n));
        const auto seen = [&](const char *what) { return text.find(what) != std::string::npos; };
        remembered |= seen("account remembered");
        if (t.screen == 0 && seen("first screen: drawn"))
            t.screen = ms(), t.home = remembered || seen("account ready") ? t.screen : 0;
        if (t.screen > 0 && t.live == 0 && seen("account up to date"))
            t.live = ms(), t.home = t.home == 0 ? t.live : t.home;
    }
    if (t.live == 0)
        std::printf("FAIL the account did not come\n%s", text.c_str());
    kill(app, SIGKILL), waitpid(app, nullptr, 0);
    if (core > 0)
        kill(core, SIGKILL), waitpid(core, nullptr, 0);
    close(lines), close(loader);
    return t;
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc > 1 && std::strcmp(argv[1], "app") == 0)
        return begun = us(), app_main();
    if (argc > 1 && std::strcmp(argv[1], "core") == 0)
    {
        char root[1024], *arguments[] = {argv[0], realpath(DATA_ROOT, root), nullptr};
        return resident_main(2, arguments);
    }
    std::uint32_t size = sizeof self;
    _NSGetExecutablePath(self, &size);
    mkdir("build", 0755), mkdir(DATA_ROOT, 0755), mkdir(DATA_ROOT "/ps4-discord-ui", 0755);
    unlink(DATA_ROOT "/ps4-discord"); // the link that a measurement (usage) leaves when it is stopped
    if (session_save(DATA_ROOT "/ps4-discord", "token", "fake.token") != 0)
        return std::puts("FAIL no session"), 1;
    unlink(DATA_ROOT "/ps4-discord/home"), unlink(DATA_ROOT "/ps4-discord/core.key");
    const Times first = start(true, true);
    unlink(DATA_ROOT "/ps4-discord/core.key"); // a restart: the program is gone
    Times sum;
    constexpr int kRuns = 3;
    for (int i = 0; i < kRuns; ++i)
    {
        const Times t = start(true, false);
        unlink(DATA_ROOT "/ps4-discord/core.key");
        sum.screen += t.screen / kRuns, sum.home += t.home / kRuns, sum.live += t.live / kRuns, sum.sent += t.sent / kRuns;
    }
    for (const char *mine : {"token", "home", "core.key"})
        unlink((std::string(DATA_ROOT "/ps4-discord/") + mine).c_str());
    rmdir(DATA_ROOT "/ps4-discord"); // usage has a link in its place
    std::printf("ms after the app's start     first screen   Home with the account   up to date   program sent\n");
    std::printf("the very first start         %12.0f %23.0f %12.0f %14.0f\n", first.screen, first.home, first.live, first.sent);
    std::printf("after a restart (mean of %d)  %12.0f %23.0f %12.0f %14.0f\n", kRuns, sum.screen, sum.home, sum.live, sum.sent);
    const bool good = sum.screen > 0 && sum.screen < 400 && sum.home < 400 && sum.live < 4000;
    std::printf("%s start_test\n", good ? "OK  " : "FAIL");
    return good ? 0 : 1;
}
