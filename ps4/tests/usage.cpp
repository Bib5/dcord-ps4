// SPDX-License-Identifier: AGPL-3.0-or-later
// What Dcord uses in each situation: the real app and background program, in their own processes,
// with a simulated Discord in a third (gateway, voice and stream, over real sockets).
// Counts the instructions, processor time, wake-ups and memory of each. Usage:
//   usage [seconds per situation [a part of its name]]     also writes build/usage/last.txt; with a name it stops after that one
// MOTION=1: with Animations on. LARGE=1: a large account, with pictures. ALL_MOVES=1: a stream that changes everywhere.
// BUSY=1: with the traffic of a large account (crowd() below). THREADS=1: how many of the instructions each thread takes.
#define USAGE_TEST
#include "app_main.cpp"

#include <cxxabi.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <libproc.h>
#include <mach/mach_time.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <csignal>
#include <fstream>
#include <new>
#include <iterator>
#include <map>

extern "C"
{
#include "../prx/game.h"
#include "http.h"
#include "voice_proto.h"
#include "voice_relay.h"
#include "ws.h"
#include <arpa/inet.h>
#include <cJSON.h>
#include <netinet/in.h>
#include <opus.h>
#include <poll.h>
#include <sys/socket.h>
int resident_main(int argc, char **argv);
int browser_auth_pending(void);
}

static char root[] = "/tmp/dcord-usage-XXXXXX";
static std::string at(const std::string &file) { return std::string(root) + "/" + file; }
static std::string file(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// A real voice, at 16 kHz as the PS4's microphone gives it and at 48 kHz as people send it: the
// encoder spends five times as much on speech as on a plain tone.
static const std::vector<std::int16_t> &voice_of(int khz)
{
    static std::vector<std::int16_t> kept[2];
    std::vector<std::int16_t> &pcm = kept[khz == 48];
    if (pcm.empty())
    {
        const std::string all = file("build/usage/speech" + std::to_string(khz) + ".pcm");
        pcm.resize(std::max<std::size_t>(all.size() / 2, 1));
        std::memcpy(pcm.data(), all.data(), all.size());
    }
    return pcm;
}

// ---- what is going on, seen by every process
struct Scene
{
    std::atomic<std::uint32_t> buttons;
    std::atomic<int> game, talking, streaming, asked; // asked: the channel whose messages the app wanted last
};
static Scene *scene;

extern "C" int scePadRead(int, void *samples, int)
{
    auto *raw = static_cast<unsigned char *>(samples);
    std::memset(raw, 0, 120);
    raw[4] = raw[5] = raw[6] = raw[7] = 128;
    raw[0x4c] = 1;
    const std::uint32_t buttons = scene->buttons;
    std::memcpy(raw, &buttons, 4);
    return 1;
}
namespace hui::ps5
{
void *linked_function(std::string_view) { return reinterpret_cast<void *>(1); }
} // namespace hui::ps5
// The microphone: someone talks while the others talk.
int ps4::mic_open(int, int, int, unsigned, unsigned, unsigned) { return 1; }
int ps4::mic_input(int, void *to)
{
    // 256 samples at 16 kHz come at once, as three pieces at 48 kHz.
    static std::size_t at, piece;
    if (piece++ % 3 == 0)
        usleep(16000);
    auto *pcm = static_cast<std::int16_t *>(to);
    const std::vector<std::int16_t> &voice = voice_of(48);
    for (int i = 0; i < 256; ++i, ++at)
        pcm[i] = scene->talking ? voice[at % voice.size()] : std::int16_t{0};
    return 256;
}
int ps4::mic_close(int) { return 0; }
int ps4::bench(const std::string &, const std::string &, const char *) { return 0; }

#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer) // they watch the memory themselves
// Memory as on the console: its malloc (musl) takes blocks of more than 224 KB, which are the pictures, straight from
// the system and gives them back at once, where macOS keeps them.
namespace
{
constexpr std::size_t kOwnPages = 0x38000, kHostPage = 16384;
struct Head // at the start of the pages, 16 bytes before the block
{
    std::uint64_t mark;
    std::size_t size;
};
constexpr std::uint64_t kMark = 0x6472636f7370734full;
} // namespace
void *operator new(std::size_t n)
{
    if (n > kOwnPages)
    {
        const std::size_t all = (n + sizeof(Head) + kHostPage - 1) / kHostPage * kHostPage;
        void *const p = mmap(nullptr, all, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p != MAP_FAILED)
            return new (p) Head{kMark, all}, static_cast<char *>(p) + sizeof(Head);
    }
    if (void *const p = std::malloc(n > 0 ? n : 1))
        return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept
{
    if (reinterpret_cast<std::uintptr_t>(p) % kHostPage == sizeof(Head)) // so the 16 bytes before it are of the same page
        if (const Head h = *(static_cast<Head *>(p) - 1); h.mark == kMark)
        {
            munmap(static_cast<Head *>(p) - 1, h.size);
            return;
        }
    std::free(p);
}
void operator delete(void *p, std::size_t) noexcept { operator delete(p); }
#endif

// THREADS=1: each thread has the name of the function that it runs.
extern "C" int pthread_create(pthread_t *id, const pthread_attr_t *attr, void *(*work)(void *), void *arg)
{
    static const auto real = reinterpret_cast<int (*)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *)>(dlsym(RTLD_NEXT, "pthread_create"));
    static const bool names = std::getenv("THREADS") != nullptr;
    if (!names)
        return real(id, attr, work, arg);
    struct Work
    {
        void *(*work)(void *);
        void *arg;
    };
    const auto named = [](void *p) -> void *
    {
        const Work w = *static_cast<Work *>(p);
        std::free(p);
        Dl_info at{};
        if (dladdr(reinterpret_cast<void *>(w.work), &at) != 0 && at.dli_sname != nullptr)
        {
            char *const plain = abi::__cxa_demangle(at.dli_sname, nullptr, nullptr, nullptr);
            std::string name = plain != nullptr ? plain : at.dli_sname;
            std::free(plain);
            if (const std::size_t lambda = name.rfind("::$_"); lambda != std::string::npos) // a lambda: the function that has it
                name.resize(lambda);
            if (const std::size_t end = name.find('('); end != std::string::npos && end > 0)
                name.resize(end);
            pthread_setname_np(name.substr(name.size() > 40 ? name.size() - 40 : 0).c_str());
        }
        return w.work(w.arg);
    };
    auto *const w = static_cast<Work *>(std::malloc(sizeof(Work)));
    *w = {work, arg};
    const int rc = real(id, attr, named, w);
    if (rc != 0)
        std::free(w);
    return rc;
}
static std::map<std::uint64_t, std::pair<std::string, double>> threads_of(pid_t pid) // millions of instructions so far
{
    std::uint64_t ids[256];
    std::map<std::uint64_t, std::pair<std::string, double>> all;
    const int n = proc_pidinfo(pid, 28 /* PROC_PIDLISTTHREADIDS */, 0, ids, sizeof ids) / 8;
    for (int i = 0; i < n; ++i)
    {
        struct // proc_threadcounts, for each kind of core
        {
            std::uint16_t kinds, reserved[3];
            struct { std::uint64_t instructions, cycles, user, system, energy; } core[4];
        } counts{};
        proc_threadinfo about{};
        if (proc_pidinfo(pid, 34 /* PROC_PIDTHREADCOUNTS */, ids[i], &counts, sizeof counts) <= 0)
            continue;
        proc_pidinfo(pid, PROC_PIDTHREADID64INFO, ids[i], &about, sizeof about);
        double sum = 0;
        for (int k = 0; k < std::min<int>(counts.kinds, 4); ++k)
            sum += static_cast<double>(counts.core[k].instructions) / 1e6;
        all[ids[i]] = {about.pth_name[0] != 0 ? about.pth_name : "main", sum};
    }
    return all;
}

// The decoder is the console's, on another chip: it costs nothing here.
static std::vector<std::uint8_t> picture(1280 * 720 * 3 / 2, 90);
bool ps4::VideoDecoder::open(const Sps &sps, std::size_t) { return sps_ = sps, decoder_ = this, true; }
void ps4::VideoDecoder::close() { decoder_ = nullptr; }
void ps4::VideoDecoder::frame_done() {}
void ps4::VideoDecoder::restart() {}
ps4::VideoDecoder::Result ps4::VideoDecoder::flush(Picture &) { return Result::later; }
ps4::VideoDecoder::Result ps4::VideoDecoder::decode(const std::uint8_t *, std::size_t, Picture &out, std::int64_t)
{
    static int n;
    static const bool all = std::getenv("ALL_MOVES") != nullptr; // as in a game; otherwise 28% of the picture
    std::memset(picture.data() + (all ? 0 : 1280 * 100), ++n, all ? 1280 * 720 : 1280 * 200);
    out = {picture.data(), picture.data() + 1280 * 720, 1280, sps_.width, sps_.height};
    return Result::picture;
}

// ---- the console, for the background program
extern "C"
{
int game_firmware_ok(void) { return 1; }
void console_look(console_state *out)
{
    std::memset(out, 0, sizeof *out);
    out->app_present = 1;
    if (scene->game)
        out->game = 1, std::strcpy(out->title, "CUSA00001");
}
std::int64_t game_last_sound(const console_state *) { return hui::sys::monotonic_us(); }
int game_load_plugin(const console_state *, const char *) { return 0; }
int sceKernelSendNotificationRequest(int, void *, std::size_t, int) { return 0; }

// ---- Discord over REST
// LARGE=1: an account as large as a real one, with pictures of the sizes that are asked for.
static const bool large = std::getenv("LARGE") != nullptr;
static http_response reply(int status, const std::string &body)
{
    http_response r = {};
    r.status = status, r.body_len = body.size();
    r.body = static_cast<char *>(std::malloc(body.size() + 1));
    std::memcpy(r.body, body.c_str(), body.size() + 1);
    return r;
}
http_response http_request(const char *, const char *path, const char *, const char *)
{
    if (!std::strstr(path, "/messages?"))
        return reply(200, "[]");
    if (const char *channel = std::strstr(path, "/channels/"))
        scene->asked = std::atoi(channel + 10);
    std::string all = "[";
    for (int i = 0; i < 50; ++i)
        all += std::string(i ? "," : "") + "{\"id\":\"11900000000000" + std::to_string(5000 - i) + "\",\"channel_id\":\"41\",\"type\":0,\"content\":\"Message" + std::to_string(i) +
               ", with **text** and a [link](https://example.com), long enough to fill its whole line on the screen.\",\"timestamp\":\"2026-12-22T20:00:00.0+00:00\",\"author\":{\"id\":\"" +
               std::to_string(100 + i % 9) + "\",\"username\":\"user" + std::to_string(100 + i % 9) + "\",\"avatar\":\"a" + std::to_string(i % 9) + "\"}" +
               (large && i % 4 == 1 ? ",\"attachments\":[{\"id\":\"" + std::to_string(7000 + i) + "\",\"filename\":\"photo.jpg\",\"content_type\":\"image/jpeg\",\"size\":300000,\"width\":1920,\"height\":1080,\"url\":\"https://cdn.discordapp.com/attachments/1/" + std::to_string(i) +
                                          "/photo.jpg\",\"proxy_url\":\"https://media.discordapp.net/attachments/1/" + std::to_string(i) + "/photo.jpg\"}]" : std::string()) + "}";
    return reply(200, all + "]");
}
http_response http_get(const char *, const char *path)
{
    if (!large)
        return reply(200, file("build/usage/avatar.webp"));
    const auto number = [&](const char *key)
    {
        const char *const at = std::strstr(path, key);
        return at != nullptr ? std::atoi(at + std::strlen(key)) : 0;
    };
    const bool wide = std::strstr(path, "/banners/") != nullptr || std::strstr(path, "/attachments/") != nullptr;
    int w = std::max(number("size="), number("width="));
    static const int have[] = {48, 128, 256, 512, 600, 1024, 1760};
    int best = 1760;
    for (const int h : have)
        if (h >= w && h < best)
            best = h;
    return reply(200, file("build/usage/" + std::string(wide ? "wide-" : "square-") + std::to_string(w > 0 ? best : 128) + ".webp"));
}
int http_get_url(const char *, int (*)(const char *), unsigned long long, http_sink, void *) { return -1; }
void http_close_idle(void) {}
int http_put_file(const char *, const char *, int, long long, int (*)(void *, long long), void *) { return 400; }
void remote_auth_restart(void) {}
unsigned remote_auth_restarts(void) { return 0; }
int remote_auth_login(char *out, std::size_t cap) { return std::snprintf(out, cap, "fake.token"), 0; }

// ---- WebSocket: whole messages over a local socket to the simulated Discord
struct Wire
{
    int fd;
};
int ws_open(ws_conn *ws, const char *url)
{
    std::memset(ws, 0, sizeof *ws);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    std::snprintf(a.sun_path, sizeof a.sun_path, "%s/discord", root);
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0)
        return -1;
    ws->rx_have = static_cast<std::size_t>(fd) + 1;
    return ws_send(ws, WS_TEXT, url, std::strlen(url));
}
int ws_open_cancel(ws_conn *ws, const char *url, tls_cancel_fn, void *) { return ws_open(ws, url); }
static bool all(int fd, void *data, std::size_t n, bool out)
{
    for (auto *p = static_cast<char *>(data); n > 0;)
    {
        const ssize_t k = out ? send(fd, p, n, 0) : recv(fd, p, n, 0);
        if (k <= 0)
            return false;
        p += k, n -= static_cast<std::size_t>(k);
    }
    return true;
}
int ws_send(ws_conn *ws, int opcode, const void *data, std::size_t len)
{
    std::uint32_t head[2] = {static_cast<std::uint32_t>(opcode), static_cast<std::uint32_t>(len)};
    const int fd = static_cast<int>(ws->rx_have) - 1;
    return all(fd, head, sizeof head, true) && all(fd, const_cast<void *>(data), len, true) ? 0 : -1;
}
int ws_recv_wake(ws_conn *ws, int timeout_ms, int wake_fd)
{
    pollfd p[2] = {{static_cast<int>(ws->rx_have) - 1, POLLIN, 0}, {wake_fd, POLLIN, 0}};
    if (poll(p, wake_fd >= 0 ? 2 : 1, timeout_ms) <= 0 || !(p[0].revents & (POLLIN | POLLHUP)))
        return 0;
    std::uint32_t head[2];
    if (!all(p[0].fd, head, sizeof head, false))
        return -1;
    if (head[1] + 1 > ws->msg_cap)
        ws->msg = static_cast<unsigned char *>(std::realloc(ws->msg, ws->msg_cap = head[1] + 1));
    ws->msg_len = head[1];
    ws->msg[head[1]] = 0;
    return all(p[0].fd, ws->msg, head[1], false) ? static_cast<int>(head[0]) : -1;
}
int ws_recv(ws_conn *ws, int timeout_ms) { return ws_recv_wake(ws, timeout_ms, -1); }
void ws_close(ws_conn *ws, std::uint16_t)
{
    close(static_cast<int>(ws->rx_have) - 1);
    std::free(ws->msg);
    ws->msg = nullptr;
}
void ws_cut(ws_conn *ws) { shutdown(static_cast<int>(ws->rx_have) - 1, SHUT_RDWR); }
}

// ---- the simulated Discord (in the measuring process)
static std::uint8_t secret[32];
struct Peer
{
    int fd = -1;
    std::mutex lock;
    void say(const std::string &json)
    {
        const std::lock_guard<std::mutex> guard(lock);
        std::uint32_t head[2] = {WS_TEXT, static_cast<std::uint32_t>(json.size())};
        std::string copy = json;
        all(fd, head, sizeof head, true) && all(fd, copy.data(), copy.size(), true);
    }
};
static Peer *gateway;
static void dispatch(const std::string &type, const std::string &d)
{
    static std::atomic<int> s{1};
    if (gateway != nullptr)
        gateway->say("{\"op\":0,\"s\":" + std::to_string(++s) + ",\"t\":\"" + type + "\",\"d\":" + d + "}");
}

// An ordinary account: 12 servers with 60 channels each, 120 friends, 30 conversations. A large one: 27
// servers with a picture, 40 roles and 50 emoji each, 129 conversations.
static std::string ready()
{
    std::string users, guilds, dms, friends;
    for (int i = 0; i < (large ? 260 : 160); ++i)
        users += std::string(i ? "," : "") + "{\"id\":\"" + std::to_string(100 + i) + "\",\"username\":\"user" + std::to_string(100 + i) + "\",\"global_name\":\"User " + std::to_string(100 + i) + "\",\"avatar\":\"a" + std::to_string(i) + "\"}";
    for (int i = 0; i < 120; ++i)
        friends += std::string(i ? "," : "") + "{\"id\":\"" + std::to_string(100 + i) + "\",\"type\":1}";
    for (int i = 0; i < (large ? 129 : 30); ++i)
        dms += std::string(i ? "," : "") + "{\"id\":\"" + std::to_string(3000 + i) + "\",\"type\":1,\"recipient_ids\":[\"" + std::to_string(100 + i) + "\"],\"last_message_id\":\"11900000000000" + std::to_string(1000 + i) + "\"}";
    for (int g = 0; g < (large ? 27 : 12); ++g)
    {
        std::string more, roles;
        for (int e = 0; large && e < 50; ++e)
            more += std::string(e ? "," : "") + "{\"id\":\"" + std::to_string(900000 + g * 100 + e) + "\",\"name\":\"emoji" + std::to_string(e) + "\",\"available\":true,\"animated\":false,\"roles\":[]}";
        for (int e = 1; large && e < 40; ++e)
            roles += ",{\"id\":\"" + std::to_string(800000 + g * 100 + e) + "\",\"name\":\"Role " + std::to_string(e) + "\",\"color\":" + std::to_string(e * 60000) + ",\"permissions\":\"3214336\",\"position\":" + std::to_string(e) + "}";
        const std::string id = g == 0 ? "40" : std::to_string(5000 + g * 100);
        std::string channels = g == 0 ? "{\"id\":\"41\",\"type\":0,\"name\":\"general\",\"last_message_id\":\"1190000000000005000\"},{\"id\":\"42\",\"type\":2,\"name\":\"Voice\"}" : "";
        for (int c = 0; c < 60; ++c)
            channels += std::string(channels.empty() ? "" : ",") + "{\"id\":\"" + std::to_string(5000 + g * 100 + 1 + c) + "\",\"type\":" + (c % 6 == 5 ? "2" : "0") + ",\"name\":\"channel-" + std::to_string(c) + "\",\"last_message_id\":\"11900000000000" + std::to_string(2000 + c) + "\"}";
        guilds += std::string(g ? "," : "") + "{\"id\":\"" + id + "\",\"properties\":{\"name\":\"Server" + std::to_string(g) + "\",\"owner_id\":\"1\"" + (large ? ",\"icon\":\"i" + std::to_string(g) + "\",\"banner\":\"b" + std::to_string(g) + "\"" : std::string()) + "},\"emojis\":[" + more + "],\"roles\":[{\"id\":\"" + id + "\",\"permissions\":\"3214336\",\"position\":0}" + roles + "],\"channels\":[" + channels + "]}";
    }
    return "{\"session_id\":\"s\",\"resume_gateway_url\":\"wss://gateway.sim\",\"user\":{\"id\":\"1\",\"username\":\"me\"},\"users\":[" + users + "],\"relationships\":[" + friends + "],\"private_channels\":[" + dms + "],\"guilds\":[" + guilds + "]}";
}
static void voice_state(const std::string &user, const char *channel, bool stream = false)
{
    dispatch("VOICE_STATE_UPDATE", "{\"user_id\":\"" + user + "\",\"session_id\":\"s\",\"guild_id\":\"40\",\"channel_id\":" + (channel ? "\"" + std::string(channel) + "\"" : "null") + ",\"self_stream\":" + (stream ? "true" : "false") + "}");
}

struct Udp // one end of voice or of a stream
{
    int fd = -1;
    sockaddr_in to{};
    std::atomic<bool> known{false};
    std::uint32_t counter = 0;
    std::mutex lock;
    void open()
    {
        fd = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(fd, reinterpret_cast<sockaddr *>(&a), sizeof a);
    }
    int port() const
    {
        sockaddr_in a{};
        socklen_t n = sizeof a;
        getsockname(fd, reinterpret_cast<sockaddr *>(&a), &n);
        return ntohs(a.sin_port);
    }
    void hear() // asks who it is; the rest (our sound, the reports) is dropped
    {
        std::uint8_t in[2000];
        socklen_t n = sizeof to;
        sockaddr_in from{};
        for (ssize_t k; (k = recvfrom(fd, in, sizeof in, 0, reinterpret_cast<sockaddr *>(&from), &n)) >= 0; n = sizeof from)
            if (k == 74 && in[0] == 0 && in[1] == 1)
            {
                std::uint8_t rep[74] = {0, 2, 0, 70};
                std::memcpy(rep + 4, in + 4, 4), std::strcpy(reinterpret_cast<char *>(rep) + 8, "127.0.0.1");
                std::memcpy(rep + 72, &from.sin_port, 2);
                sendto(fd, rep, 74, 0, reinterpret_cast<sockaddr *>(&from), sizeof from);
                to = from, known = true;
            }
    }
    void rtp(int pt, std::uint32_t ssrc, std::uint16_t seq, std::uint32_t ts, bool marker, const std::uint8_t *data, std::size_t size)
    {
        std::uint8_t p[1600] = {0x80, static_cast<std::uint8_t>((marker ? 0x80 : 0) | pt), static_cast<std::uint8_t>(seq >> 8), static_cast<std::uint8_t>(seq)}, out[1700];
        for (int i = 0; i < 4; ++i)
            p[4 + i] = static_cast<std::uint8_t>(ts >> (24 - 8 * i)), p[8 + i] = static_cast<std::uint8_t>(ssrc >> (24 - 8 * i));
        std::memcpy(p + 12, data, size);
        const std::lock_guard<std::mutex> guard(lock);
        const std::size_t n = voice_gcm_seal(secret, ++counter, p, 12 + size, out, sizeof out);
        sendto(fd, out, n, 0, reinterpret_cast<sockaddr *>(&to), sizeof to);
    }
};
static Udp voice_udp, stream_udp;
static void on_thread(std::function<void()> work)
{
    pthread_t t;
    pthread_create(&t, nullptr, [](void *p) -> void * { return (*static_cast<std::function<void()> *>(p))(), nullptr; }, new std::function<void()>(std::move(work)));
    pthread_detach(t);
}

// Two people who talk in turn, then both, with breaks: Opus at 64 kbps, 20 ms each.
static void talkers()
{
    std::vector<std::vector<std::uint8_t>> packets; // of Discord's own clients: mono (build/usage/talk.ogg)
    const std::string ogg = file("build/usage/talk.ogg");
    const auto *const all = reinterpret_cast<const std::uint8_t *>(ogg.data());
    for (std::size_t at = 0; at + 27 < ogg.size();)
    {
        const std::uint8_t *const lace = all + at + 27, *start = lace + all[at + 26], *end = start;
        for (int i = 0; i < all[at + 26]; ++i)
        {
            end += lace[i];
            if (lace[i] == 255)
                continue;
            if (std::memcmp(start, "Opus", 4) != 0) // not one of the two headers
                packets.emplace_back(start, end);
            start = end;
        }
        at = static_cast<std::size_t>(end - all);
    }
    if (packets.empty())
        return;
    std::uint16_t seq = 0;
    for (std::int64_t due = us();; due += 20000)
    {
        while (us() < due)
            usleep(1000);
        ++seq;
        if (!voice_udp.known || !scene->talking)
            continue;
        for (int who = 0; who < 2; ++who)
            if ((seq / 100 + who) % 3 != 2) // four seconds yes, two no
                voice_udp.rtp(120, 2000 + static_cast<std::uint32_t>(who), seq, seq * 960u, false, packets[seq % packets.size()].data(), packets[seq % packets.size()].size());
    }
}
static void film()
{
    const std::string movie = file("build/ui-mac/movie.h264");
    std::vector<std::size_t> starts;
    for (std::size_t i = 0; i + 5 < movie.size(); ++i)
        if (movie[i] == 0 && movie[i + 1] == 0 && movie[i + 2] == 0 && movie[i + 3] == 1 && (movie[i + 4] & 31) == 9)
            starts.push_back(i);
    starts.push_back(movie.size());
    static std::uint16_t seq;
    static std::uint32_t ts;
    std::size_t next = 0;
    for (std::int64_t due = us();; due += 33333)
    {
        while (us() < due)
            usleep(1000);
        if (!stream_udp.known || !scene->streaming)
        {
            next = 0;
            continue;
        }
        ts += 3000;
        h264_packetize(reinterpret_cast<const std::uint8_t *>(movie.data()) + starts[next], starts[next + 1] - starts[next], VOICE_VIDEO_MTU,
                       [](void *, const std::uint8_t *p, std::size_t n, int marker) { stream_udp.rtp(101, 3001, seq++, ts, marker != 0, p, n); }, nullptr);
        next = (next + 1) % (starts.size() - 1);
    }
}

static void serve(int fd)
{
    auto *peer = new Peer;
    peer->fd = fd;
    std::string url;
    const std::string key = [] { std::string k; for (int i = 0; i < 32; ++i) k += (i ? "," : "") + std::to_string(secret[i]); return k; }();
    for (;;)
    {
        std::uint32_t head[2];
        if (!all(fd, head, sizeof head, false))
            return;
        std::string text(head[1], 0);
        all(fd, text.data(), head[1], false);
        if (url.empty())
        {
            url = text;
            if (url.find("gateway") != std::string::npos)
                gateway = peer, peer->say("{\"op\":10,\"d\":{\"heartbeat_interval\":41250}}");
            else
                peer->say("{\"op\":8,\"d\":{\"v\":8,\"heartbeat_interval\":13750}}");
            continue;
        }
        cJSON *m = cJSON_Parse(text.c_str()), *d = cJSON_GetObjectItem(m, "d");
        const int op = m ? cJSON_GetObjectItem(m, "op")->valueint : -1;
        if (peer == gateway)
        {
            const char *channel = cJSON_GetStringValue(cJSON_GetObjectItem(d, "channel_id")), *stream = cJSON_GetStringValue(cJSON_GetObjectItem(d, "stream_key"));
            if (op == 1)
                peer->say("{\"op\":11}");
            else if (op == 2 || op == 6)
            {
                dispatch("READY", ready());
                dispatch("READY_SUPPLEMENTAL", "{\"guilds\":[],\"merged_presences\":{\"friends\":[]}}");
                for (int i = 0; i < 60; ++i)
                    dispatch("PRESENCE_UPDATE", "{\"user\":{\"id\":\"" + std::to_string(100 + i) + "\"},\"status\":\"online\",\"activities\":[]}");
                voice_state("100", "42"), voice_state("101", "42", true);
            }
            else if (op == 4)
            {
                voice_state("1", channel);
                if (channel)
                    dispatch("VOICE_SERVER_UPDATE", "{\"token\":\"t\",\"guild_id\":\"40\",\"endpoint\":\"voice.sim\"}");
            }
            else if (op == 20 && stream)
            {
                const std::string k = stream;
                dispatch("STREAM_CREATE", "{\"stream_key\":\"" + k + "\",\"rtc_server_id\":\"900\"}");
                dispatch("STREAM_SERVER_UPDATE", "{\"stream_key\":\"" + k + "\",\"endpoint\":\"stream.sim\",\"token\":\"t\"}");
            }
        }
        else
        {
            const bool stream = url.find("stream.sim") != std::string::npos;
            Udp &udp = stream ? stream_udp : voice_udp;
            if (op == 0)
                peer->say("{\"op\":2,\"d\":{\"ssrc\":" + std::string(stream ? "78" : "77") + ",\"ip\":\"127.0.0.1\",\"port\":" + std::to_string(udp.port()) + ",\"modes\":[\"aead_aes256_gcm_rtpsize\"]}}");
            else if (op == 1)
            {
                peer->say("{\"op\":4,\"d\":{\"video_codec\":\"H264\",\"audio_codec\":\"opus\",\"dave_protocol_version\":0,\"mode\":\"aead_aes256_gcm_rtpsize\",\"secret_key\":[" + key + "]}}");
                if (stream)
                    peer->say("{\"op\":12,\"d\":{\"user_id\":\"101\",\"audio_ssrc\":3000,\"video_ssrc\":3001}}");
                else
                    for (int who = 0; who < 2; ++who)
                        peer->say("{\"op\":5,\"d\":{\"user_id\":\"" + std::to_string(100 + who) + "\",\"ssrc\":" + std::to_string(2000 + who) + ",\"speaking\":1}}");
            }
            else if (op == 3)
                peer->say("{\"op\":6,\"d\":{\"t\":0}}");
        }
        cJSON_Delete(m);
    }
}

// What a real account gets all the time: messages in other channels and status changes.
static std::atomic<int> reading{0}; // the DM that is open: the messages come there
static void noise()
{
    for (int i = 0;; ++i, usleep(500000))
    {
        dispatch("PRESENCE_UPDATE", "{\"user\":{\"id\":\"" + std::to_string(100 + i % 100) + "\"},\"guild_id\":\"40\",\"status\":\"online\",\"activities\":[]}");
        dispatch("TYPING_START", "{\"channel_id\":\"5101\",\"user_id\":\"130\",\"guild_id\":\"5100\"}");
        if (i % 4 == 0)
            dispatch("MESSAGE_CREATE", "{\"id\":\"11900000000010" + std::to_string(10000 + i) + "\"," + (reading != 0 ? "\"channel_id\":\"" + std::to_string(reading) + "\"" : R"("channel_id":"5103","guild_id":"5100")") + ",\"type\":0,\"content\":\"noise\",\"timestamp\":\"2026-12-23T20:00:00.0+00:00\",\"author\":{\"id\":\"130\",\"username\":\"user130\"}}");
    }
}

// BUSY=1: what an account in many servers hears all the time, also when nobody touches the controller. Every second
// a message somewhere, and someone who joins, mutes or leaves a voice channel; every other second a friend comes or goes.
static void crowd()
{
    for (int i = 0; std::getenv("BUSY") != nullptr; ++i, usleep(500000))
    {
        // Each with a voice channel of their own: ours stays the fullest, the first one on Home.
        const int who = i * 7 % 40, first = 5000 + (1 + who % 11) * 100 + 1;
        const std::string guild = std::to_string(first - 1), user = std::to_string(700 + who);
        if (i % 2 == 0)
            dispatch("MESSAGE_CREATE", "{\"id\":\"11900000000020" + std::to_string(10000 + i) + "\",\"channel_id\":\"" + std::to_string(first + i / 2 % 5) + "\",\"guild_id\":\"" + guild +
                                           "\",\"type\":0,\"content\":\"something that is said somewhere\",\"timestamp\":\"2026-12-23T20:00:00.0+00:00\",\"author\":{\"id\":\"" + user + "\",\"username\":\"user" + user + "\"}}");
        else
            dispatch("VOICE_STATE_UPDATE", "{\"user_id\":\"" + user + "\",\"session_id\":\"s\",\"guild_id\":\"" + guild + "\",\"channel_id\":" + (i / 2 % 3 == 2 ? "null" : "\"" + std::to_string(first + 5 + 6 * (who / 11)) + "\"") +
                                              ",\"self_mute\":" + (i / 2 % 3 == 1 ? "true" : "false") + ",\"member\":{\"user\":{\"id\":\"" + user + "\",\"username\":\"user" + user + "\"},\"roles\":[]}}");
        if (i % 4 == 1)
            dispatch("PRESENCE_UPDATE", "{\"user\":{\"id\":\"" + std::to_string(100 + i / 4 % 100) + "\"},\"status\":\"" + (i / 400 % 2 == 0 ? "idle" : "online") + "\",\"activities\":[]}");
    }
}

// ---- the measurement
struct Usage
{
    double instructions = 0, cpu_ms = 0, wakes = 0, memory_mb = 0, most_mb = 0;
};
static Usage usage(pid_t pid)
{
    rusage_info_v4 r{};
    proc_pid_rusage(pid, RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t *>(&r));
    mach_timebase_info_data_t base{};
    mach_timebase_info(&base);
    const double tick = static_cast<double>(base.numer) / base.denom / 1e6;
    return {static_cast<double>(r.ri_instructions) / 1e6, static_cast<double>(r.ri_user_time + r.ri_system_time) * tick,
            static_cast<double>(r.ri_interrupt_wkups + r.ri_pkg_idle_wkups), static_cast<double>(r.ri_phys_footprint) / 1048576.0, static_cast<double>(r.ri_lifetime_max_phys_footprint) / 1048576.0};
}
static void press(std::uint32_t button, int ms = 250)
{
    scene->buttons = button;
    usleep(50000);
    scene->buttons = 0;
    usleep(static_cast<unsigned>(ms) * 1000);
}

int main(int argc, char **argv)
{
    using namespace hui::pad_bits;
    const int seconds = argc > 1 ? std::atoi(argv[1]) : 5;
    const char *const only = argc > 2 ? argv[2] : nullptr;
    const bool each = std::getenv("THREADS") != nullptr;
    if (mkdtemp(root) == nullptr)
        return 1;
    for (int i = 0; i < 32; ++i)
        secret[i] = static_cast<std::uint8_t>(i * 5 + 3);
    scene = static_cast<Scene *>(mmap(nullptr, sizeof(Scene), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0));
    mkdir("build/app-main", 0755), mkdir("build/app-main/ps4-discord-ui", 0755);
    std::remove("build/app-main/ps4-discord-ui/settings.bin");
    if (std::getenv("MOTION") != nullptr) // Settings, Appearance, Animations: on
    {
        hui::Settings moving;
        moving.reduced_motion = false;
        std::ofstream("build/app-main/ps4-discord-ui/settings.bin", std::ios::binary) << hui::save::encode(hui::save::Kind::settings, 1, hui::encode_settings(moving));
    }
    unlink("build/app-main/ps4-discord"); // of a run that was stopped
    if (symlink(at("ps4-discord").c_str(), "build/app-main/ps4-discord") != 0)
        return std::puts("build/app-main/ps4-discord is in the way"), 1;
    mkdir(at("ps4-discord-ui").c_str(), 0755), mkdir(at("CUSA00001").c_str(), 0755);
    const int server = socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    std::snprintf(a.sun_path, sizeof a.sun_path, "%s/discord", root);
    if (bind(server, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(server, 8) != 0)
        return 1;

    // IN_APP=1: nobody answers at the PayLoader, so the app runs the core itself, as on a console where it is off.
    const bool in_app = std::getenv("IN_APP") != nullptr;
    const pid_t program = fork();
    if (program == 0 && in_app)
        for (;;) pause();
    if (program == 0)
    {
        std::freopen(at("program.txt").c_str(), "w", stdout);
        dup2(1, 2);
        char *arguments[] = {const_cast<char *>("ingame"), root, nullptr};
        _exit(resident_main(2, arguments));
    }
    const pid_t application = fork();
    if (application == 0)
    {
        std::freopen(at("app.txt").c_str(), "w", stdout);
        dup2(1, 2);
        while (!in_app && core_link_ready(at("ps4-discord/core.key").c_str()) == 0)
            usleep(20000);
        _exit(app_main());
    }
    // The "game": the plugin writes the microphone to the file, as in voice_inject.c.
    const pid_t plugin = fork();
    if (plugin == 0)
    {
        const int fd = open(at("ps4-discord-mic.pcm").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        std::int16_t pcm[256];
        for (std::uint32_t n = 0;; usleep(16000))
        {
            if (!scene->game)
                continue;
            for (int i = 0; i < 256; ++i)
                pcm[i] = scene->talking ? voice_of(16)[(n * 256 + static_cast<unsigned>(i)) % voice_of(16).size()] : std::int16_t{0};
            pwrite(fd, pcm, sizeof pcm, 4 + static_cast<off_t>(n % 64) * static_cast<off_t>(sizeof pcm));
            ++n;
            pwrite(fd, &n, 4, 0);
        }
    }
    signal(SIGPIPE, SIG_IGN);
    voice_udp.open(), stream_udp.open();
    on_thread([server] { for (;;) { const int fd = accept(server, nullptr, nullptr); on_thread([fd] { serve(fd); }); } });
    on_thread([] { voice_udp.hear(); });
    on_thread([] { stream_udp.hear(); });
    on_thread(talkers), on_thread(film), on_thread(noise), on_thread(crowd);

    std::ofstream out("build/usage/last.txt");
    char line[240];
    std::snprintf(line, sizeof line, "%-34s %32s %32s", "", "the app", "background program");
    out << line << "\n", std::puts(line);
    std::snprintf(line, sizeof line, "%-34s %9s %7s %6s %7s  %9s %7s %6s %7s", "per second", "M instr", "ms cpu", "wake-ups", "MB", "M instr", "ms cpu", "wake-ups", "MB  app: most so far");
    out << line << "\n", std::puts(line);
    const auto finish = [&](int code)
    {
        for (const pid_t p : {application, program, plugin})
            kill(p, SIGKILL);
        std::remove("build/app-main/ps4-discord");
        std::exit(code);
    };
    const auto measure = [&](const char *name, const std::function<void()> &meanwhile = {})
    {
        if (only != nullptr && std::strstr(name, only) == nullptr)
            return;
        std::ofstream(at("measuring")) << name; // for a profiler
        usleep(1200000);
        const auto ta = threads_of(application), tp = threads_of(program);
        const Usage a0 = usage(application), p0 = usage(program);
        const std::int64_t from = us();
        while (us() - from < seconds * 1000000ll)
            meanwhile ? meanwhile() : (void)usleep(20000);
        const Usage a1 = usage(application), p1 = usage(program);
        const double t = static_cast<double>(us() - from) / 1e6;
        std::snprintf(line, sizeof line, "%-34s %9.1f %7.1f %6.0f %7.1f  %9.1f %7.1f %6.0f %7.1f   %6.1f", name, (a1.instructions - a0.instructions) / t, (a1.cpu_ms - a0.cpu_ms) / t,
                      (a1.wakes - a0.wakes) / t, a1.memory_mb, (p1.instructions - p0.instructions) / t, (p1.cpu_ms - p0.cpu_ms) / t, (p1.wakes - p0.wakes) / t, p1.memory_mb, a1.most_mb);
        out << line << std::endl, std::puts(line), std::fflush(stdout);
        for (const auto &[pid, before] : {std::pair{application, &ta}, std::pair{program, &tp}})
        {
            if (!each)
                break;
            std::map<std::string, double> sum;
            for (const auto &[id, now] : threads_of(pid))
                sum[now.first] += now.second - (before->count(id) != 0 ? before->at(id).second : 0.0);
            std::vector<std::pair<double, std::string>> order;
            for (const auto &[who, m] : sum)
                order.emplace_back(m / t, who);
            std::sort(order.rbegin(), order.rend());
            std::string said = pid == application ? "    app:" : "    program:";
            for (const auto &[m, who] : order)
                if (m >= 0.05)
                    std::snprintf(line, sizeof line, "  %s %.1f", who.c_str(), m), said += line;
            out << said << std::endl, std::puts(said.c_str()), std::fflush(stdout);
        }
        if (only != nullptr)
            finish(0);
    };

    // Eight seconds after the account is there Home is kept for the next start, then every ten minutes: not a part of any situation.
    for (int i = 0; i < 150 && file(at("ps4-discord/home")).empty(); ++i)
        usleep(100000);
    usleep(1500000);
    measure("Home, nothing happens");
    measure("Home, moving around all the time", [] { press(kRight, 100), press(kLeft, 100); });
    if (large) // over the pages: every server's picture, then the friends
    {
        const auto rows = [] { for (int i = 0; i < 8; ++i) press(kDown, 130); for (int i = 0; i < 8; ++i) press(kUp, 130); };
        press(kR1), press(kR1, 1500), press(kDown);
        rows();
        measure("the servers, up and down", rows);
        press(kUp), press(kL1), press(kL1, 500), press(kDown), press(kDown); // from the tabs back to the live rooms
    }
    press(kDown), press(kCross, 1500);
    reading = scene->asked.load();
    const bool dm = reading >= 3000 && reading < 3130;
    measure("a chat is open");
    reading = 0;
    if (large)
        measure("a chat, up and down", [] { for (int i = 0; i < 12; ++i) press(kUp, 100); for (int i = 0; i < 12; ++i) press(kDown, 100); });
    press(kCircle, 700), press(kUp);
    scene->talking = 1;
    press(kCross, 3000); // the voice room has the focus
    press(kSquare, 500); // a call starts muted
    measure("in a call, voice room");
    press(kRight), press(kRight);
    scene->streaming = 1;
    press(kCross, 6000);
    measure("in a call, 720p30 stream");
    press(kCircle, 800);
    scene->streaming = 0;
    // A game starts: the console freezes the app.
    scene->game = 1;
    kill(application, SIGSTOP);
    usleep(6000000);
    measure("in a game, in a call");
    scene->talking = 0;
    measure("in a game, in a call, silence");
    kill(application, SIGCONT);
    scene->game = 0;
    usleep(2500000);
    press(kRight), press(kCross, 1500); // Leave
    scene->game = 1;
    kill(application, SIGSTOP);
    usleep(3000000);
    measure("in a game, no call");

    std::snprintf(line, sizeof line, "most memory: the app %.1f MB, the background program %.1f MB", usage(application).most_mb, usage(program).most_mb);
    out << line << std::endl, std::puts(line);
    // Proof that these were the situations.
    const std::string said = file(at("ps4-discord-background.txt")), shown = file(at("app.txt"));
    const auto has = [](const std::string &text, const char *what) { return text.find(what) != std::string::npos; };
    const bool fine = dm && has(said, "the call is heard in the game") && has(said, "watch: 5 s") && has(shown, "stream: 5 s") && has(said, "grains played, microphone");
    std::printf("%s (logs: %s)\n", fine ? "the situations are the ones above" : "WARNING: a situation did not happen", root);
    finish(fine ? 0 : 1);
}
