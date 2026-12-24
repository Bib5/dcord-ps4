// SPDX-License-Identifier: AGPL-3.0-or-later
// The background program (ps4/prx/ingame.c, with its real core) and the app (client.cpp), in two
// processes, as on the console: the first start, without any folder, and the sign-in with a password
// and code; linking, "Quit" and coming back, "Log out" and the QR sign-in, the program's second
// start. Only Discord, the console and the game are simulated.
#include "../ui/core_link.h"
#include "discord/client.hpp"
#include "fake_console.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <functional>

static bool exists(const char *file) { return access(at(file).c_str(), F_OK) == 0; }
static bool ok = true;
static std::int64_t begun;
static double since(std::int64_t t) { return static_cast<double>(hui::sys::monotonic_us() - t) / 1000.0; }
static void check(const char *what, bool good)
{
    std::printf("%s %s\n", good ? "OK  " : "FAIL", what);
    std::fflush(stdout);
    ok &= good;
}
static bool until(const std::function<bool()> &done, int ms = 5000)
{
    for (int i = 0; i < ms; ++i, usleep(1000))
        if (done())
            return true;
    return false;
}

static bool logged(const char *text)
{
    std::string all;
    if (std::FILE *f = std::fopen(at("ps4-discord-background.txt").c_str(), "r"))
    {
        char part[4096];
        for (std::size_t n; (n = std::fread(part, 1, sizeof part, f)) > 0;)
            all.append(part, n);
        std::fclose(f);
    }
    return all.find(text) != std::string::npos;
}

static pid_t start_program()
{
    const pid_t p = fork();
    if (p == 0)
    {
        std::freopen(at("program.txt").c_str(), "a", stdout);
        char *argv[] = {const_cast<char *>("ingame"), root, nullptr};
        _exit(resident_main(2, argv));
    }
    return p;
}

// One start of the app, until "ready"; then what it is asked to do.
static discord::Snapshot now;
static const char *program_of_app = ""; // the version of the background program in the app's package
static double app(const std::function<void(discord::Client &)> &then)
{
    now = {};
    const std::int64_t started = hui::sys::monotonic_us();
    until([] { return core_link_ready(at("ps4-discord/core.key").c_str()) != 0; });
    discord::Client client;
    client.expect_program(program_of_app);
    client.start();
    const bool ready = until([&] { return client.take(now), now.connection == discord::Connection::ready && !now.guilds.empty(); });
    const double ms = since(started);
    check("the app sees the account", ready);
    then(client);
    return ms;
}
static void ask(discord::Client &client, discord::Request::Kind kind)
{
    discord::Request r;
    r.kind = kind;
    r.account = now.account;
    client.submit(r);
}

int main()
{
    if (mkdtemp(root) == nullptr)
        return 1;
    mkdir(at("ps4-discord-ui").c_str(), 0755); // the app's
    {
        const std::string home(100000, 'h');
        std::size_t n = 0, m = 0;
        char *sealed = static_cast<char *>(sealed_make("home", home.data(), home.size(), &n));
        void *back = sealed_open("home", sealed, n, &m);
        check("what is sealed opens again", back != nullptr && std::string(static_cast<char *>(back), m) == home);
        check("it is not readable", std::string(sealed, n).find("hhhh") == std::string::npos);
        check("not under another name, nor cut short", sealed_open("token", sealed, n, &m) == nullptr && sealed_open("home", sealed, n - 1, &m) == nullptr && sealed_open("home", sealed, 5, &m) == nullptr);
        sealed[n / 2] ^= 1;
        check("nor damaged", sealed_open("home", sealed, n, &m) == nullptr);
        std::free(back), std::free(sealed);
    }
    begun = hui::sys::monotonic_us();
    pid_t program = start_program();

    {
        until([] { return core_link_ready(at("ps4-discord/core.key").c_str()) != 0; });
        discord::Client client;
        client.start();
        const auto answers = [&client](discord::Request r, const char *result)
        {
            const std::uint64_t seen = now.login_reply.seq;
            client.submit(r);
            return until([&] { return client.take(now), now.login_reply.seq != seen; }) && now.login_reply.result == result;
        };
        check("first start, without any folder: asks to sign in", until([&] { return client.take(now), now.connection == discord::Connection::signing_in; }));
        std::printf("     %.0f ms after the program started\n", since(begun));
        discord::Request r;
        r.kind = discord::Request::Kind::login;
        r.content = "me@example.com", r.secret = "password \"wrong\"";
        check("wrong password: Discord's reason", answers(r, "refused") && now.login_reply.message == "Login or password is invalid.");
        r.secret = "good-password";
        check("right password: asks for the code", answers(r, "code") && now.login_reply.totp && !now.login_reply.sms && now.login_reply.backup);
        r.kind = discord::Request::Kind::login_code, r.secret.clear(), r.emoji = "totp", r.content = "000000";
        check("wrong code", answers(r, "refused"));
        r.content = "123456";
        const std::int64_t asked = hui::sys::monotonic_us();
        check("right code: the account signs in", answers(r, "ok") && until([&] { return client.take(now), now.connection == discord::Connection::ready; }));
        std::printf("     in %.0f ms\n", since(asked));
    }
    check("the session is saved", exists("ps4-discord/token"));
    check("nothing secret in the log", !logged("good-password") && !logged("wrong") && !logged("example") && !logged("123456") && !logged("fake.token"));
    const double second = app([](discord::Client &) {});
    std::printf("     the program is already running: the account in %.0f ms\n", second);
    check("the app's second start is immediate", second < 150);
    program_of_app = "another version";
    app([](discord::Client &client) { check("after an update it asks for a console restart", until([&] { return client.take(now), now.restart_needed; })); });
    program_of_app = "";
    app([](discord::Client &client) { check("otherwise it does not", (usleep(1300000), client.take(now), !now.restart_needed)); });

    int status = 0;
    const pid_t twin = start_program();
    check("a second program steps back by itself", waitpid(twin, &status, 0) == twin && WIFEXITED(status) && WEXITSTATUS(status) == 0);

    // An update of the app: the old program leaves by itself, and with the new one the account is there.
    const std::int64_t asked_to_leave = hui::sys::monotonic_us();
    check("another version: it leaves", core_link_replace("another version") == 1 && waitpid(program, &status, 0) == program && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    std::printf("     in %.0f ms\n", since(asked_to_leave));
    program = start_program();
    std::printf("     with the new program: the account in %.0f ms\n", app([](discord::Client &) {}));

    // A call, then the game: the program links itself to the real voice engine, as a relay.
    app([](discord::Client &client)
        {
            // A stream requested without a call: the answer comes over its connection and says why.
            const int fd = client.open("/api/watch?user=1001");
            std::string said;
            char c;
            while (fd >= 0 && recv(fd, &c, 1, 0) == 1)
                said += c;
            close(fd);
            check("a stream without a call says why", said.size() > 12 && said[0] == 'S' && said.substr(12) == "failed\nJoin the call first.");
            check("a stream without a name is refused", client.open("/api/watch?user=x") < 0);
            discord::Request look;
            look.kind = discord::Request::Kind::watch_system, look.on = true;
            client.submit(look);
            std::system(("mkdir -p " + at("preinst/common/font") + " && cp app/assets/fonts/NotoSansYi-Regular.ttf " + at("preinst/common/font/A.otf")).c_str());
            check("the app gets the console's fonts through the program", client.fetch("file:///preinst/common/font/A.otf").size() == 182988);
            check("the Developer page gets its numbers", until([&] { return client.take(now), now.system.known && now.system.program_mb > 0; }));
            look.on = false;
            client.submit(look);
            discord::Request writing;
            writing.kind = discord::Request::Kind::typing, writing.channel_id = "30";
            client.submit(writing);
            check("the others are told that we write", until([] { return exists("typing-30"); }));
            // Friends: a good request, a wrong name, a captcha; each with its answer.
            const auto friendly = [&](discord::Request::Kind kind, const char *name, const char *user, bool ok, const char *part)
            {
                discord::Request f;
                f.kind = kind, f.account = now.account, f.content = name, f.user_id = user;
                const std::uint64_t before = now.friend_answer.seq;
                client.submit(f);
                const bool came = until([&] { return client.take(now), now.friend_answer.seq != before; });
                return came && now.friend_answer.ok == ok && now.friend_answer.text.find(part) != std::string::npos;
            };
            using K = discord::Request::Kind;
            check("the friend request is sent", friendly(K::friend_add, "ana.b", "", true, "sent to ana.b"));
            check("a wrong name says why", friendly(K::friend_add, "Ana B", "", false, "Nobody has that username"));
            check("the captcha is not bypassed", friendly(K::friend_add, "", "5", false, "captcha"));
            check("a request can be taken back", friendly(K::friend_remove, "", "5", true, ""));
            discord::Request v;
            v.kind = K::volume, v.account = now.account, v.user_id = "1001", v.value = 150;
            client.submit(v);
            usleep(1500000); // and after the core answers again
            check("a person's volume stays", until([&] { return client.take(now), discord::volume_of(now, "1001") == 150; }) && exists("ps4-discord-ui/volume.txt"));
            discord::Request m;
            m.kind = K::send, m.account = now.account, m.channel_id = "30", m.content = "refused";
            client.submit(m);
            check("a refused message says why", until([&]
                                                        {
                                                            client.take(now);
                                                            const auto at = now.messages.find("30");
                                                            return at != now.messages.end() && !at->second->empty() && at->second->back().failed &&
                                                                   at->second->back().failed_why.find("friend request") != std::string::npos;
                                                        }));
            discord::Request r;
            r.kind = discord::Request::Kind::voice_join;
            r.account = now.account;
            r.guild_id = "40", r.channel_id = "42";
            client.submit(r);
            check("the call starts", until([&] { return client.take(now), now.voice.channel_id == "42"; }));
        });
    std::fclose(std::fopen(at("game").c_str(), "w"));
    check("the voice engine accepts the link from the game", until([] { return logged("the call is heard in the game"); }, 9000));
    usleep(1500000);
    check("the link holds", !logged("lost the link to the engine") && !logged("refuses the link"));
    unlink(at("game").c_str());
    app([](discord::Client &client)
        {
            check("the call is still there on return", until([&] { return client.take(now), now.voice.channel_id == "42"; }));
            ask(client, discord::Request::Kind::voice_leave);
            check("leaving the call", until([&] { return client.take(now), !now.voice.active(); }));

            discord::Request r;
            r.kind = discord::Request::Kind::voice_join;
            r.account = now.account;
            r.guild_id = "40", r.channel_id = "43";
            client.submit(r);
            const std::int64_t asked = hui::sys::monotonic_us();
            check("a forbidden channel says why", until([&] { return client.take(now), now.voice.state == discord::VoiceState::error && !now.voice.error.empty(); }, 11000));
            std::printf("     after %.0f ms: %s\n", since(asked), now.voice.error.c_str());
        });

    app([](discord::Client &client)
        {
            ask(client, discord::Request::Kind::quit);
            check("Quit closes the app", until([&] { return client.quit_wanted(); }));
        });
    usleep(2200000); // the requests in the first two seconds are the closing app's
    const double back = app([](discord::Client &client)
                            {
                                std::fclose(std::fopen(at("phone").c_str(), "w"));
                                ask(client, discord::Request::Kind::sign_out);
                                check("Log out deletes the session", until([] { return !exists("ps4-discord/token"); }, 8000));
                                check("after Log out one can sign in with the QR code", until([&] { return client.take(now), exists("ps4-discord/token") && now.connection == discord::Connection::ready; }, 8000));
                            });
    std::printf("     after Quit: the account in %.0f ms\n", back);

    kill(program, SIGINT);
    waitpid(program, &status, 0);
    check("the program closes cleanly (only on the Mac)", WIFEXITED(status) && WEXITSTATUS(status) == 0);
    if (!ok)
        std::system(("cat " + at("ps4-discord-background.txt")).c_str());
    std::system(("rm -r " + std::string(root)).c_str());
    std::printf("%s resident_test\n", ok ? "OK  " : "FAIL");
    return ok ? 0 : 1;
}
