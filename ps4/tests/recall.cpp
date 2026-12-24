// SPDX-License-Identifier: AGPL-3.0-or-later
// The last Home, kept from one start to the next: it is on screen before the core answers, what the user
// asks for waits for the connection, the live account replaces it, and signing out deletes it.
#include "discord/client.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>

extern "C"
{
const char *core_key_text(void);
int core_key_make(const char *dir, const unsigned char raw[32]);
}

static bool ok = true;
static void check(const char *what, bool good)
{
    std::printf("%s %s\n", good ? "OK  " : "FAIL", what);
    ok &= good;
}
static bool until(const std::function<bool()> &done, int ms = 4000)
{
    for (int i = 0; i < ms; ++i, usleep(1000))
        if (done())
            return true;
    return false;
}

// ---- a core that answers with what it is told to
static std::mutex lock;
static std::map<std::string, std::string> answers; // by path, without the query
static std::string asked;                          // the paths asked for
static std::atomic<int> listening{-1};
static void serve(int c)
{
    std::string in;
    char buf[4096];
    for (ssize_t n; in.find("\r\n\r\n") == std::string::npos && (n = recv(c, buf, sizeof buf, 0)) > 0;)
        in.append(buf, static_cast<std::size_t>(n));
    const std::size_t from = in.find(' ') + 1;
    const std::string path = in.substr(from, in.find_first_of(" ?", from) - from);
    std::string body, head;
    {
        const std::lock_guard<std::mutex> guard(lock);
        asked += path + " ";
        const auto at = answers.find(path);
        body = at == answers.end() ? "{}" : at->second;
        head = (at == answers.end() ? "HTTP/1.0 404 No\r\n" : "HTTP/1.0 200 OK\r\n") + ("Content-Length: " + std::to_string(body.size())) + "\r\n\r\n";
    }
    if (path == "/api/events")
        usleep(200000);
    send(c, (head + body).data(), head.size() + body.size(), 0);
    close(c);
}
constexpr int kPort = 19241;
static void core_on()
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_port = htons(kPort), a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(fd, 16) != 0)
        std::puts("FAIL the port is taken"), std::exit(1);
    listening = fd;
    std::thread([fd]
                {
                    for (int c; (c = accept(fd, nullptr, nullptr)) >= 0;)
                        std::thread(serve, c).detach();
                })
        .detach();
}
static void core_off()
{
    const int fd = listening.exchange(-1);
    shutdown(fd, SHUT_RDWR), close(fd);
}

static const char *kTree = R"({"version":7,"me":{"id":"1","username":"tester","global_name":"Tester"},
"users":{"2":{"id":"2","username":"ana","avatar":"aa"},"3":{"id":"3","username":"ben"}},"friends":["2","3"],
"presence":{"2":{"status":"online","activity":"Chess"}},"voice":{"42":[{"user_id":"2"}]},
"reads":{"21":{"last_read":"100","mentions":2},"22":{"last_read":"900000000000000000","mentions":0}},
"guilds":[{"id":"20","name":"First","icon":"ic","member_count":5,"emojis":[{"id":"9","name":"smile"}],"stickers":[],"roles":{"8":"Admin"},
"channels":[{"id":"21","type":0,"name":"news","last_message_id":"800000000000000000"},{"id":"22","type":0,"name":"old","last_message_id":"800000000000000000"}],
"rooms":[{"id":"42","name":"Lounge"}]}],"dms":[{"id":"30","type":1,"recipient_ids":["2"],"last_message_id":"700000000000000000"}]})";
static const char *kState = R"({"state":"ready","api_version":6,"session":5,"version":""})";
// a picture of one red pixel
static const unsigned char kPicture[] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 1, 0, 0, 0, 1, 8, 2, 0, 0, 0, 0x90, 0x77, 0x53, 0xde,
                                         0, 0, 0, 12, 'I', 'D', 'A', 'T', 8, 0xd7, 0x63, 0xf8, 0xcf, 0xc0, 0, 0, 3, 1, 1, 0, 0x18, 0xdd, 0x8d, 0xb0, 0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82};

static std::string kept;
static int saves;
static std::mutex kept_lock;
static std::string kept_now()
{
    const std::lock_guard<std::mutex> guard(kept_lock);
    return kept;
}
static discord::Client::Memory memory()
{
    return {kept_now,
            [](const std::string &home) { const std::lock_guard<std::mutex> guard(kept_lock); kept = home, ++saves; }};
}
static bool same_home(const discord::Snapshot &s)
{
    return s.me.name == "Tester" && s.friends_online == 1 && !s.friends.empty() && s.friends[0].activity == "Playing Chess" && s.friends[0].voice_room == "Lounge" && s.guilds.size() == 1 &&
           s.guilds[0].name == "First" && s.guilds[0].unread == 2 && s.live_rooms.size() == 1 && s.recent.size() == 2 && s.recent[0].title == "@you in #news";
}

int main()
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const unsigned char raw[32] = {1, 2, 3};
    core_key_make(".", raw);
    answers["/api/state"] = kState, answers["/api/chat"] = kTree, answers["/api/voice"] = "{}", answers["/api/events"] = R"({"next":1,"events":[]})";
    answers["/api/image"] = std::string(reinterpret_cast<const char *>(kPicture), sizeof kPicture);
    answers["/api/messages"] = R"({"status":200,"body":[]})", answers["/api/mentions"] = "[]";
    using discord::Connection;

    std::string face; // the address of a friend's picture
    {
        core_on();
        discord::Client client(kPort);
        client.recall(memory());
        discord::Snapshot s;
        check("the first start remembers nothing", !client.take(s));
        client.start();
        check("the account comes", until([&] { return client.take(s), s.connection == Connection::ready && same_home(s); }) && !s.remembered);
        if (!ok)
        {
            if (!s.friends.empty() && !s.guilds.empty() && !s.recent.empty())
                std::printf("     %s, %s, unread %d, %s\n", s.friends[0].activity.c_str(), s.friends[0].voice_room.c_str(), s.guilds[0].unread, s.recent[0].title.c_str());
            std::printf("     connection %d, %s, online %d, friends %zu, guilds %zu, rooms %zu, recent %zu; asked %s\n", static_cast<int>(s.connection), s.me.name.c_str(), s.friends_online,
                        s.friends.size(), s.guilds.size(), s.live_rooms.size(), s.recent.size(), asked.substr(0, 200).c_str());
            _exit(1);
        }
        face = s.friends[0].avatar_url;
        client.set_front(false); // the PS button
        check("Home is kept when the app leaves the screen", until([] { return !kept_now().empty(); }));
        client.set_front(true);
        core_off();
    }
    const std::string home = kept_now();
    std::printf("     %zu bytes\n", home.size());
    check("without what Home does not show", home.find("smile") == std::string::npos && home.find("Admin") == std::string::npos && home.find("\"old\"") == std::string::npos);
    check("the friend's picture is kept too", !face.empty() && home.find(face) != std::string::npos);
    {
        discord::Client client(kPort);
        client.recall(memory());
        discord::Snapshot s;
        check("the next start has Home before anything answers", client.take(s) && s.connection == Connection::ready && s.remembered && same_home(s));
        client.start();
        client.want_image(face);
        std::vector<discord::Image> pictures;
        check("and its pictures", until([&] { return pictures = client.take_images(), !pictures.empty(); }, 1500) && pictures[0].w == 1 && pictures[0].rgba[0] == 255);
        discord::Request open;
        open.kind = discord::Request::Kind::open_channel, open.account = s.account, open.channel_id = "30";
        client.submit(open);
        usleep(700000);
        client.take(s);
        check("still there while the core is not", s.connection == Connection::ready && s.remembered && same_home(s) && s.load_failed.empty());
        answers["/api/chat"] = std::string(kTree).replace(std::string(kTree).find("First"), 5, "Later");
        asked.clear();
        core_on();
        check("the live account replaces it", until([&] { return client.take(s), !s.remembered; }) && s.connection == Connection::ready && s.guilds[0].name == "Later");
        check("what was asked for meanwhile is done now", until([] { const std::lock_guard<std::mutex> guard(lock); return asked.find("/api/messages") != std::string::npos; }) && s.load_failed.empty());

        // Discord does not answer the core: the usual card, over the remembered Home.
        core_off();
    }
    {
        answers["/api/state"] = R"({"state":"connecting","api_version":6,"session":5,"attempt":2})";
        core_on();
        discord::Client client(kPort);
        client.recall(memory());
        client.start();
        discord::Snapshot s;
        check("without Discord it says so", until([&] { return client.take(s), s.connection == Connection::reconnecting; }) && s.remembered && s.guilds.size() == 1);
        // Another account signed in meanwhile: nothing of the first one stays.
        answers["/api/chat"] = R"({"version":1,"me":{"id":"77","username":"other"},"users":{},"friends":[],"guilds":[],"dms":[]})";
        answers["/api/state"] = kState;
        check("another account: nothing of the first one stays", until([&] { return client.take(s), s.me.id == "77"; }) && s.guilds.empty() && s.friends.empty() && s.recent.empty());
        core_off();
    }
    {
        answers["/api/state"] = R"({"state":"login","api_version":6,"session":6,"qr":"1","qr_size":1})";
        core_on();
        discord::Client client(kPort);
        client.recall(memory());
        client.start();
        discord::Snapshot s;
        check("signed out: the sign-in, without the account", until([&] { return client.take(s), s.connection == Connection::signing_in; }) && s.me.id.empty() && s.guilds.empty());
        check("and the kept Home is deleted", until([] { return kept_now().empty(); }));
        core_off();
    }
    // A damaged file: every length, and noise.
    int bad = 0;
    for (std::size_t n = 0; n < home.size(); n += n < 64 ? 1 : 97)
    {
        discord::Client client(kPort);
        client.recall({[&] { return home.substr(0, n); }, nullptr});
        discord::Snapshot s;
        bad += client.take(s) && !same_home(s);
    }
    for (unsigned seed = 1; seed < 200; ++seed)
    {
        std::string noisy = home;
        for (unsigned k = 0, x = seed; k < 6; ++k)
            noisy[(x = x * 1103515245u + 12345u) % noisy.size()] = static_cast<char>(x >> 16);
        discord::Client client(kPort);
        client.recall({[&] { return noisy; }, nullptr});
    }
    check("a damaged file does no harm", bad == 0);
    std::printf("%s recall_test\n", ok ? "OK  " : "FAIL");
    std::fflush(stdout);
    _exit(ok ? 0 : 1);
}
