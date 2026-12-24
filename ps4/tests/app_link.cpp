// SPDX-License-Identifier: AGPL-3.0-or-later
// The interface (client.cpp) and the core (web.c, chat.c) linked as in the app, with a fake account
// and a simulated Discord: conversations, history, sending, a live message, a refused picture, a wrong key.
#include "../ui/app_core.h"
extern "C" {
#include "../ui/files.h"
}
#include "discord/client.hpp"
#include "fake_account.hpp"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

static discord::Snapshot now;
static bool wait_for(discord::Client &client, const char *what, const std::function<bool()> &ok)
{
    for (int i = 0; i < 100; ++i)
    {
        client.take(now);
        if (ok())
            return std::printf("OK   %s\n", what), true;
        usleep(100000);
    }
    std::printf("FAIL %s\n", what);
    return false;
}
static bool has_message(const char *text)
{
    for (const auto &[channel, messages] : now.messages)
        for (const auto &m : *messages)
            if (m.content.find(text) != std::string::npos)
                return true;
    return false;
}

static int raw_status(int port, const char *request)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<std::uint16_t>(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    char buf[64] = "";
    if (connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0 && send(fd, request, std::strlen(request), 0) > 0)
        recv(fd, buf, sizeof buf - 1, 0);
    close(fd);
    return std::atoi(buf + (std::strlen(buf) > 9 ? 9 : 0));
}

// The direct audio link, as in voice_audio.cpp: with the right key the engine answers with a
// microphone command, with a wrong one it closes.
static bool audio_link(bool good)
{
    const int fd = app_core_dial_audio();
    std::string hello = std::string("@") + char(VOICE_RELAY_VERSION) + core_key_text();
    if (!good)
        hello.back() = hello.back() == '0' ? '1' : '0';
    timeval wait{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    unsigned char head[4] = {};
    const bool sent = fd >= 0 && send(fd, hello.data(), hello.size(), 0) == static_cast<ssize_t>(hello.size());
    const ssize_t got = sent ? recv(fd, head, sizeof head, 0) : -1;
    close(fd);
    return good ? got == 4 && head[0] == 'C' : got == 0;
}

int main(int argc, char **)
{
    const bool direct = argc < 2; // with an argument: through the port, the fallback
    constexpr int kPort = 19041;
    prefs_load("build", 1);
    if (app_core_tls() != 0 || app_core_key() != 0 || app_core_serve(app_core_listen(kPort), kPort) != 0)
        return std::printf("FAIL start\n"), 1;
    voice_init("build");
    fake_account();

    if (direct)
        discord::g_core_dial = app_core_dial;
    // On the direct path the client's port is one nobody listens on.
    discord::Client client(direct ? kPort + 1 : kPort);
    client.start();
    bool ok = wait_for(client, "connected", [] { return now.connection == discord::Connection::ready; });
    ok &= wait_for(client, "server and conversation", [] { return !now.guilds.empty() && !now.recent.empty(); });
    discord::Request open;
    open.kind = discord::Request::Kind::open_channel;
    open.account = now.account;
    open.channel_id = "30";
    client.submit(open);
    ok &= wait_for(client, "history read", [] { return has_message("old message: café"); });
    discord::Request send;
    send.kind = discord::Request::Kind::send;
    send.account = now.account;
    send.channel_id = "30";
    send.content = "hello";
    client.submit(send);
    ok &= wait_for(client, "message sent", [] {
        const std::lock_guard<std::mutex> guard(lock);
        return sent.find("\"content\":\"hello\"") != std::string::npos;
    });
    cJSON *live = cJSON_Parse("{\"id\":\"1190000000000000020\",\"channel_id\":\"30\",\"type\":0,\"content\":\"live message\","
                              "\"timestamp\":\"2026-12-22T20:05:00.0+00:00\",\"author\":{\"id\":\"2\",\"username\":\"ana\"}}");
    chat_dispatch("MESSAGE_CREATE", live);
    cJSON_Delete(live);
    ok &= wait_for(client, "live message received", [] { return has_message("live message"); });
    // ---- embeds, invites, members, profile, files: from Discord to the screen and back
    const auto dispatch = [](const char *type, const char *text)
    {
        cJSON *d = cJSON_Parse(text);
        chat_dispatch(type, d);
        cJSON_Delete(d);
    };
    const auto last = []() -> const discord::Message & { return now.messages["30"]->back(); };
    dispatch("MESSAGE_CREATE", "{\"id\":\"1190000000000000021\",\"channel_id\":\"30\",\"type\":0,\"content\":\"discord.gg/good **look**\",\"author\":{\"id\":\"2\",\"username\":\"ana\"},"
                               "\"embeds\":[{\"type\":\"rich\",\"title\":\"Title\",\"color\":255,\"fields\":[{\"name\":\"a\",\"value\":\"b\",\"inline\":true}]}]}");
    ok &= wait_for(client, "a whole embed, with fields", [&] { return last().embeds.size() == 1 && last().embeds[0]->fields.size() == 1 && last().embeds[0]->color == 255 && last().rich; });
    dispatch("MESSAGE_UPDATE", "{\"id\":\"1190000000000000020\",\"channel_id\":\"30\",\"content\":\"live message\",\"edited_timestamp\":null,\"author\":{\"id\":\"2\",\"username\":\"ana\"},"
                               "\"embeds\":[{\"type\":\"image\",\"url\":\"https://x\",\"thumbnail\":{\"proxy_url\":\"https://media.discordapp.net/x\",\"width\":8,\"height\":4}}]}");
    ok &= wait_for(client, "the preview comes later, without (edited)", [] {
        for (const discord::Message &m : *now.messages["30"])
            if (m.id == "1190000000000000020")
                return m.embeds.size() == 1 && m.embeds[0]->kind == discord::Embed::Kind::picture && !m.edited;
        return false;
    });
    const auto ask = [&](discord::Request::Kind kind, const std::string &content)
    {
        discord::Request r;
        r.kind = kind, r.content = content, r.account = now.account;
        client.submit(r);
    };
    ask(discord::Request::Kind::invite, "good"), ask(discord::Request::Kind::invite, "old");
    ok &= wait_for(client, "the invite: the server, how many people", [] { return now.invites["good"].name == "The Community" && now.invites["good"].members == 50 && now.invites["old"].state == discord::Invite::State::invalid; });
    ask(discord::Request::Kind::join, "good");
    ok &= wait_for(client, "captcha on joining: said, not bypassed", [] { return now.invites["good"].state == discord::Invite::State::refused && now.invites["good"].why.find("captcha") != std::string::npos && now.invites["good"].name == "The Community"; });

    discord::Request r;
    r.kind = discord::Request::Kind::members, r.guild_id = "40", r.channel_id = "41";
    client.submit(r);
    usleep(400000);
    dispatch("GUILD_MEMBER_LIST_UPDATE", "{\"guild_id\":\"40\",\"id\":\"everyone\",\"member_count\":2,\"online_count\":1,\"groups\":[{\"id\":\"45\",\"count\":1}],\"ops\":[{\"op\":\"SYNC\",\"range\":[0,99],\"items\":["
                                         "{\"group\":{\"id\":\"45\",\"count\":1}},{\"member\":{\"user\":{\"id\":\"2\",\"username\":\"ana\"},\"nick\":\"Ana\",\"roles\":[\"44\",\"45\"],\"presence\":{\"status\":\"idle\"}}}]}]}");
    ok &= wait_for(client, "the member list, with roles and colours", [] {
        return now.members && now.members->rows.size() == 2 && now.members->rows[0].name == "Large" && now.members->rows[1].name == "Ana" && now.members->rows[1].color == 65280 &&
               now.members->rows[1].user.presence == discord::Presence::idle;
    });
    r = {};
    r.kind = discord::Request::Kind::profile, r.user_id = "2", r.guild_id = "40", r.account = now.account;
    client.submit(r);
    ok &= wait_for(client, "the profile: banner, nickname, roles, badges", [] {
        const auto &p = now.profile;
        return p && p->state == discord::Profile::State::ready && p->name == "Ana on the server" && p->banner_url == "https://cdn.discordapp.com/banners/2/b1.webp?size=1024" && p->roles.size() == 2 &&
               p->roles[0].name == "Large" && p->roles[1].color == 255 && p->badges.size() == 1 && p->bio && p->mutual_friends == 3 && p->joined_ms == 1704164645000;
    });

    static char disk[] = "/tmp/app-link-XXXXXX";
    const std::string at = mkdtemp(disk), shots = at + "/user/av_contents/photo/NPXS20001/DCPS00001/1c7";
    std::system(("mkdir -p '" + shots + "' '" + at + "/data' && printf 'hello world' > '" + at + "/data/note.txt'").c_str());
    files_start(disk);
    ask(discord::Request::Kind::list_files, "/data");
    ok &= wait_for(client, "the console's files", [] { return now.files && now.files->at == "/data" && now.files->items.size() == 1 && now.files->items[0].size == 11 && now.files->limit_mib == 10; });
    r = {};
    r.kind = discord::Request::Kind::upload, r.channel_id = "30", r.content = "na", r.account = now.account;
    r.files.push_back(now.files->items.empty() ? discord::FileItem{} : now.files->items[0]);
    client.submit(r);
    ok &= wait_for(client, "uploaded, then sent with the message", [] {
        const std::lock_guard<std::mutex> guard(lock);
        return put == "hello world" && sent.find("\"content\":\"na\"") != std::string::npos && sent.find("\"uploaded_filename\":\"g/a\"") != std::string::npos;
    });
    ok &= wait_for(client, "the message waits for its echo", [&] { return last().pending && last().attachments.size() == 1 && last().progress < 0.0f; });
    r.files[0].path = "/data/missing.txt";
    client.submit(r);
    ok &= wait_for(client, "a missing file says why", [&] { return last().failed && last().failed_why == "missing.txt can't be read."; });
    std::system(("printf 'picture' > '" + shots + "/20261223_220000_00000001.jpg'").c_str());
    ok &= wait_for(client, "the new screenshot reaches the app", [] { return now.shot.id == 1 && now.shot.file.name == "20261223_220000_00000001.jpg" && now.shot.left_s > 1700; });
    ask(discord::Request::Kind::shot_used, "");
    ok &= wait_for(client, "pasted: no longer waiting", [] { return now.shot.id == 0; });
    std::system((std::string("rm -r ") + disk).c_str());

    static std::vector<discord::Image> images;
    const auto picture = [&client](const std::string &name) { // how many times Discord was asked
        const auto count = [] { const std::lock_guard<std::mutex> guard(lock); return fetched; };
        const int before = count();
        client.want_image("https://cdn.discordapp.com/avatars/" + name);
        for (images.clear(); images.empty(); images = client.take_images())
            usleep(500);
        return count() - before;
    };
    ok &= wait_for(client, "a server without a picture asks for nothing", [] { return now.guilds[0].banner_url.empty(); });
    ok &= wait_for(client, "a WebP picture", [&] { return picture("0.webp") == 1 && images[0].w == 1 && images[0].rgba.size() == 4; });
    ok &= wait_for(client, "the second time it comes from the core", [&] { return picture("0.webp") == 0 && images[0].w == 1; });
    ok &= wait_for(client, "what is not a picture is refused", [&] { return picture("fake.webp") == 1 && images[0].w == 0; });
    ok &= wait_for(client, "old pictures make room", [&] { // 100 x 60 KB do not fit in 4 MB
        for (int i = 1; i <= 100; ++i)
            if (picture(std::to_string(i) + ".webp") != 1)
                return false;
        return picture("100.webp") == 0 && picture("0.webp") == 1;
    });
    ok &= wait_for(client, "a request without the key is refused", [] {
        return raw_status(kPort, "GET /api/chat HTTP/1.1\r\nHost: 127.0.0.1:19041\r\nX-Discord-Native: 1\r\n\r\n") == 403;
    });
    ok &= wait_for(client, "a wrong audio key is refused", [] { return audio_link(false); });
    ok &= wait_for(client, "the direct audio link", [] { return audio_link(true); });
    ok &= wait_for(client, "voice off, without an error", [] { return now.voice.state == discord::VoiceState::idle; });
    std::printf("%s app_link (%s)\n", ok ? "OK  " : "FAIL", direct ? "direct" : "port");
    std::fflush(stdout);
    _exit(ok ? 0 : 1);
}
