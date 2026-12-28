// ps5-discord - The app's side of the core (see client.hpp).
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "discord/client.hpp"
#include "discord/login_error.hpp"
#include "discord/emoji.hpp"
#include "discord/stickers.hpp"
#include "third_party/stb/stb_image.h"

#include <arpa/inet.h>
#include <csignal>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "core/thread_use.hpp"
#include "platform/ps5/sce_module.hpp"
#include "platform/ps5/system.hpp"

// A failed internal check is logged instead of aborting the app. The one seen
// (json.hpp:8661, decimals read short) came from the libc's empty decimal
// point, fixed by localeconv() in runtime_shims.c; this stays as a safety net.
static void json_assert_failed(const char *what, int line)
{
    hui::sys::log("[CLIENT] json assert at json.hpp:%d: %s", line, what);
}
#define JSON_ASSERT(x) ((x) ? (void)0 : json_assert_failed(#x, __LINE__))
#include "nlohmann/json.hpp"
#include "discord/lists.hpp"
#include "discord/movie.hpp"
#include "webp/decode.h"
#include "discord/read_state.hpp"

namespace discord
{

std::atomic<int (*)()> g_core_dial{nullptr};

namespace
{

using json = nlohmann::json;

constexpr std::int64_t kDiscordEpochMs = 1420070400000;
constexpr int kAvatarArt = 12;
constexpr int kSceneArt = 8;

std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::int64_t steady_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::uint64_t snowflake(const std::string &id)
{
    std::uint64_t v = 0;
    for (char c : id)
    {
        if (c < '0' || c > '9')
            return 0;
        v = v * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return v;
}

std::int64_t snowflake_ms(const std::string &id)
{
    const std::uint64_t v = snowflake(id);
    return v ? static_cast<std::int64_t>(v >> 22) + kDiscordEpochMs : 0;
}

// A stable placeholder scene per id.
int art_for(const std::string &id, int count)
{
    std::uint32_t h = 2166136261u;
    for (char c : id)
        h = (h ^ static_cast<std::uint8_t>(c)) * 16777619u;
    return static_cast<int>(h % static_cast<std::uint32_t>(count));
}

std::string text(const json &j, const char *key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

// Snowflakes as decimal strings: the longer one, or the larger at equal length, is newer.
bool newer_id(const std::string &a, const std::string &b)
{
    return a.size() != b.size() ? a.size() > b.size() : a > b;
}

// value() throws on null or a wrong type, and the core writes null for absent keys.
double num(const json &j, const char *key, double fallback)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<double>() : fallback;
}

// Clamps a double into [lo, hi] (defaulting to T's full range) before casting to T,
// so out-of-range JSON numbers, infinities and NaN never trigger float-cast-overflow UB.
template <typename T>
T clamp_num(double v, T fallback, T lo = std::numeric_limits<T>::min(),
            T hi = std::numeric_limits<T>::max())
{
    static_assert(std::is_integral_v<T>);
    if (std::isnan(v))
        return std::clamp(fallback, lo, hi);
    // Guard the cast against T's full range (min is exact; max rounds up to 2^N for 64-bit T),
    // then clamp to the caller's bounds as integers, so inexact custom bounds can't saturate early.
    if (v <= static_cast<double>(std::numeric_limits<T>::min()))
        return lo;
    if (v >= static_cast<double>(std::numeric_limits<T>::max()))
        return hi;
    return std::clamp(static_cast<T>(v), lo, hi);
}

bool flag(const json &j, const char *key, bool fallback)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

// An exception leaving a thread calls std::terminate: log it and carry on instead.
template <class F> void guarded(const char *where, F &&f)
{
    try
    {
        f();
    }
    catch (const std::exception &e)
    {
        hui::sys::log("[CLIENT] %s: %s", where, e.what());
    }
}

// ---- loopback HTTP -----------------------------------------------------------

struct Reply
{
    int status = -1;
    std::string body;
    bool refused = false;
    bool same = false; // Poller: what the last one was
};

std::mutex g_failed_mutex;
std::string g_failed_last;

const char *errno_text(int err, char *buf, std::size_t cap)
{
    buf[0] = '\0';
    auto pick = [&](auto rc) -> const char * {
        if constexpr (std::is_same_v<decltype(rc), char *>)
            return rc ? rc : buf;
        else
            return rc == 0 ? buf : "";
    };
    const char *msg = pick(strerror_r(err, buf, cap));
    if (!msg || !msg[0])
        std::snprintf(buf, cap, "errno %d", err);
    return msg && msg[0] ? msg : buf;
}

// Logs a failed exchange once per distinct cause, so a dead core does not flood klog.
// Called from the client, events and image HTTP worker threads.
Reply failed(Reply reply, const char *stage, int fd = -1)
{
    const int err = errno;
    if (fd >= 0)
        close(fd);
    char errbuf[128];
    const std::string cause = std::string(stage) + " " + errno_text(err, errbuf, sizeof errbuf);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_failed_mutex);
        if (cause != g_failed_last)
        {
            g_failed_last = cause;
            changed = true;
        }
    }
    if (changed)
        hui::sys::log("[CLIENT] core %s", cause.c_str());
    return reply;
}

constexpr std::size_t kCoreElfMax = 64u << 20;
constexpr std::int64_t kCoreUploadTimeoutMs = 10000;
constexpr std::int64_t kCoreStartCooldownMs = 20000;

bool read_bounded(FILE *f, std::size_t max_bytes, std::string &out)
{
    out.clear();
    if (!f || max_bytes == 0)
        return false;
    char buf[65536];
    for (;;)
    {
        const std::size_t room = max_bytes - out.size();
        const std::size_t want = room == 0 ? 1 : std::min(sizeof buf, room);
        const std::size_t r = std::fread(buf, 1, want, f);
        if (r == 0)
            return !std::ferror(f) && !out.empty();
        if (room == 0)
        {
            out.clear(); // file exceeds max_bytes
            return false;
        }
        out.append(buf, r);
    }
}

bool read_core_elf(const char *path, std::size_t max_bytes, std::string &out)
{
    FILE *f = std::fopen(path, "rb");
    if (!f)
        return false;
    const bool ok = read_bounded(f, max_bytes, out);
    std::fclose(f);
    if (!ok)
        hui::sys::log("[CLIENT] core %s rejected (empty, unreadable, or over %zu MiB)", path, max_bytes >> 20);
    return ok;
}

template <class Ops>
std::size_t upload_core_bytes(const char *data, std::size_t size, std::int64_t deadline_ms, Ops &&ops)
{
    if (!data || size == 0 || ops.now_ms() >= deadline_ms)
        return 0;
    int err = 0;
    const int conn = ops.connect_nb(err);
    if (conn < 0)
    {
        if (err != EINPROGRESS && err != EWOULDBLOCK && err != EAGAIN)
            return 0;
        for (;;)
        {
            const std::int64_t remaining = deadline_ms - ops.now_ms();
            if (remaining <= 0)
                return 0;
            short revents = 0;
            err = 0;
            const int ready = ops.poll_out(remaining, revents, err);
            if (ready < 0)
            {
                if (err == EINTR)
                    continue;
                return 0;
            }
            if (ready == 0 || (revents & (POLLERR | POLLHUP | POLLNVAL)))
                return 0;
            if (ops.socket_error() != 0)
                return 0;
            break;
        }
    }
    std::size_t sent = 0;
    while (sent < size)
    {
        const std::int64_t remaining = deadline_ms - ops.now_ms();
        if (remaining <= 0)
            break;
        short revents = 0;
        err = 0;
        const int ready = ops.poll_out(remaining, revents, err);
        if (ready < 0)
        {
            if (err == EINTR)
                continue;
            break;
        }
        if (ready == 0 || (revents & (POLLERR | POLLHUP | POLLNVAL)))
            break;
        if (ops.now_ms() >= deadline_ms)
            break;
        err = 0;
        const ssize_t w = ops.send_nb(data + sent, size - sent, err);
        if (w > 0)
            sent += static_cast<std::size_t>(w);
        else if (w < 0 && (err == EAGAIN || err == EWOULDBLOCK || err == EINTR))
            continue;
        else
            break;
    }
    return sent;
}

std::size_t upload_core_elf(const std::string &elf, std::int64_t deadline_ms)
{
    const std::int64_t initial_remaining = deadline_ms - steady_ms();
    if (elf.empty() || initial_remaining <= 0)
        return 0;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return 0;
    const int flags = fcntl(fd, F_GETFL, 0);
    // Best effort: O_NONBLOCK from fcntl does not take on the console (2026-12-02, R19-2);
    // the send timeout below bounds a blocking socket.
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    timeval tv{static_cast<decltype(timeval::tv_sec)>(initial_remaining / 1000),
               static_cast<decltype(timeval::tv_usec)>((initial_remaining % 1000) * 1000)};
    if (tv.tv_sec == 0 && tv.tv_usec == 0)
        tv.tv_usec = 1000;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    sockaddr_in to{};
#ifndef __linux__
    to.sin_len = sizeof to;
#endif
    to.sin_family = AF_INET;
    to.sin_port = htons(9021); // elfldr
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct PosixOps
    {
        int fd;
        const sockaddr_in &to;
        std::int64_t now_ms() const { return steady_ms(); }
        int connect_nb(int &err) const
        {
            const int rc = connect(fd, reinterpret_cast<const sockaddr *>(&to), sizeof to);
            err = rc < 0 ? errno : 0;
            return rc;
        }
        int poll_out(std::int64_t remaining_ms, short &revents, int &err) const
        {
            pollfd pfd{fd, POLLOUT, 0};
            const int wait_ms = static_cast<int>(std::min<std::int64_t>(remaining_ms, std::numeric_limits<int>::max()));
            const int rc = poll(&pfd, 1, wait_ms);
            revents = pfd.revents;
            err = rc < 0 ? errno : 0;
            return rc;
        }
        int socket_error() const
        {
            int err = 0;
            socklen_t len = sizeof err;
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0)
                return errno ? errno : EIO;
            return err;
        }
        ssize_t send_nb(const char *p, std::size_t n, int &err) const
        {
            int send_flags = MSG_DONTWAIT;
#ifdef MSG_NOSIGNAL
            send_flags |= MSG_NOSIGNAL;
#endif
            const ssize_t w = send(fd, p, n, send_flags);
            err = w < 0 ? errno : 0;
            return w;
        }
    };
    const std::size_t sent = upload_core_bytes(elf.data(), elf.size(), deadline_ms, PosixOps{fd, to});
    close(fd);
    return sent;
}

struct CoreCandidate
{
    const char *path;
    bool fallback;
};

constexpr CoreCandidate kPrimaryCoreCandidates[] = {
    {"/app0/assets/dcord.elf", false},
    {"/app0/assets/ps5-discord.elf", false}, // an older package or partially swapped assets dir
};
constexpr CoreCandidate kFallbackCoreCandidates[] = {
    {"/app0/assets/dcord.prev.elf", true},
    // shortcut: a pre-Dcord fallback core runs without overlay or Go Live (it asks for the old
    // asset names); it only has to get the user back in to update or roll back.
    {"/app0/assets/ps5-discord.prev.elf", true}, // updaters through v0.6.0-alpha.2
    {"/app0/assets/dcord.elf", false},
    {"/app0/assets/ps5-discord.elf", false},
};

struct CoreLauncher
{
    int sends = 0; // consecutive sends since a compatible core last answered
    std::size_t fallback_cursor = 0; // rotates among fallback/legacy/bundled candidates on failure
    bool unconfirmed_candidate = false; // a complete upload has not produced compatible state
    bool has_last_start = false;
    std::int64_t last_start_ms = 0;
    std::string pending_fallback_path; // a complete fallback upload awaiting a usable compatible state
    std::string confirmed_fallback_path; // compatible fallback retained for this launch
    std::string confirmed_fallback_version;

    void reset() { *this = CoreLauncher{}; }
    void note_core_answered() { sends = 0; }

    bool observe_state(bool api_ok, const std::string &theirs, const std::string &bundled)
    {
        if (!pending_fallback_path.empty() && api_ok && !theirs.empty() && theirs != bundled)
        {
            confirmed_fallback_path = pending_fallback_path;
            confirmed_fallback_version = theirs;
        }
        pending_fallback_path.clear();
        if (api_ok)
            unconfirmed_candidate = false;
        if (!confirmed_fallback_path.empty() && (!api_ok || theirs != confirmed_fallback_version))
        {
            confirmed_fallback_path.clear();
            confirmed_fallback_version.clear();
        }
        return !confirmed_fallback_path.empty() && api_ok && theirs == confirmed_fallback_version;
    }

    template <class Clock, class ReadElf, class Upload>
    bool launch(std::int64_t budget_ms, Clock &&now_fn, ReadElf &&read_elf, Upload &&upload,
                std::string *chosen_path = nullptr, bool *chosen_fallback = nullptr,
                std::size_t *sent_bytes = nullptr, std::size_t *total_bytes = nullptr)
    {
        const std::int64_t start_now = now_fn();
        if (has_last_start && start_now - last_start_ms < kCoreStartCooldownMs)
            return false;
        const std::int64_t budget_deadline = start_now + std::max<std::int64_t>(0, budget_ms);
        if (budget_deadline <= start_now)
            return false;
        has_last_start = true;
        last_start_ms = start_now;
        const int attempt = ++sends;
        std::string elf;
        std::string path;
        bool is_fallback = false;
        bool loaded = false;

        if (!confirmed_fallback_path.empty() && read_elf(confirmed_fallback_path.c_str(), kCoreElfMax, elf))
        {
            path = confirmed_fallback_path;
            is_fallback = true;
            loaded = true;
        }
        if (!loaded && (attempt >= 4 || !confirmed_fallback_path.empty()))
        {
            constexpr std::size_t kCount = sizeof kFallbackCoreCandidates / sizeof *kFallbackCoreCandidates;
            for (std::size_t step = 0; step < kCount; ++step)
            {
                const std::size_t idx = (fallback_cursor + step) % kCount;
                const CoreCandidate &c = kFallbackCoreCandidates[idx];
                if (read_elf(c.path, kCoreElfMax, elf))
                {
                    path = c.path;
                    is_fallback = c.fallback;
                    fallback_cursor = (idx + 1) % kCount;
                    loaded = true;
                    break;
                }
            }
        }
        if (!loaded)
        {
            for (const CoreCandidate &c : kPrimaryCoreCandidates)
            {
                if (read_elf(c.path, kCoreElfMax, elf))
                {
                    path = c.path;
                    is_fallback = false;
                    loaded = true;
                    break;
                }
            }
        }
        if (!loaded)
            return false;

        const std::int64_t upload_deadline = std::min(budget_deadline, now_fn() + kCoreUploadTimeoutMs);
        const std::size_t sent = upload_deadline > now_fn() ? upload(elf, upload_deadline) : 0;
        const bool complete = !elf.empty() && sent == elf.size();
        if (complete)
        {
            unconfirmed_candidate = true;
            pending_fallback_path = is_fallback ? path : std::string();
        }
        if (chosen_path)
            *chosen_path = path;
        if (chosen_fallback)
            *chosen_fallback = is_fallback;
        if (sent_bytes)
            *sent_bytes = sent;
        if (total_bytes)
            *total_bytes = elf.size();
        return sent == elf.size() && !elf.empty();
    }
};

CoreLauncher g_core_launcher;

// Own the pre-display probe and ELF reads; the client consumes launcher state only
// after completion, so a stalled filesystem never holds up display startup.
class CoreStartup
{
  public:
    ~CoreStartup()
    {
        if (started_)
            pthread_join(thread_, nullptr);
    }
    void start(void (*work)())
    {
        if (started_)
            return;
        work_ = work;
        // Explicit stack: a payload thread's default can be 64 KiB, and the ELF read
        // (read_bounded) alone keeps a 64 KiB buffer on it (console crash 2026-12-03).
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 1u << 20);
        started_ = pthread_create(&thread_, &attr, [](void *arg) -> void * {
            auto &self = *static_cast<CoreStartup *>(arg);
            guarded("core startup", [&] { self.work_(); });
            self.done_.store(true, std::memory_order_release);
            return nullptr;
        }, this) == 0;
        pthread_attr_destroy(&attr);
    }
    bool pending() const { return started_ && !done_.load(std::memory_order_acquire); }

  private:
    pthread_t thread_{};
    bool started_ = false;
    std::atomic<bool> done_{false};
    void (*work_)() = nullptr;
};

CoreStartup g_core_startup;

// The core ships inside the app: when nothing answers on its port, hand the
// bundled payload to elfldr on this console. A core that finds the port taken
// exits, so a retry while one is starting does no harm. The fourth send in a row with
// no answer between rotates through fallback and bundled candidates. Once a fallback
// is confirmed compatible, keep using it for this launch, including retries after a
// disconnect. An explicit update restarts the app.
void start_core(std::int64_t budget_ms = kCoreUploadTimeoutMs)
{
    std::string chosen;
    bool fallback = false;
    std::size_t sent = 0, total = 0;
    g_core_launcher.launch(budget_ms, steady_ms, read_core_elf, upload_core_elf, &chosen, &fallback, &sent, &total);
    if (!chosen.empty())
        hui::sys::log("[CLIENT] core not answering: sent %s (%s core) to elfldr (%zu of %zu bytes)",
                      chosen.c_str(), fallback ? "previous (fallback)" : "bundled", sent, total);
}

// The version the app and its bundled core were built as (tools/build.sh); "" on the host.
const std::string &bundled_version()
{
    static const std::string version = [] {
        std::string v;
        if (FILE *f = std::fopen("/app0/version.txt", "rb"))
        {
            char buf[64];
            v.assign(buf, std::fread(buf, 1, sizeof buf, f));
            std::fclose(f);
        }
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' '))
            v.pop_back();
        return v;
    }();
    return version;
}

std::atomic<bool> g_front{true}; // Client::set_front; every request tells the core

// Replies are capped (16 MiB: pictures from strangers pass through the core); the chat tree,
// which grows with the account, gets more room (kChatMax).
constexpr std::size_t kReplyMax = 16u << 20, kChatMax = 256u << 20;
constexpr int kMovieSide = 512; // the longest side of a moving picture: each frame is decoded as it plays

// Opens a connection to the core; -1, with reply saying why, when it did not.
int open_core(int port, int timeout_ms, Reply &reply)
{
    int (*const dial)() = g_core_dial;
    int fd = dial != nullptr ? dial() : -1;
    const bool dialled = fd >= 0;
    if (!dialled)
        fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return reply = failed(reply, "socket"), -1;
    timeval timeout{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    sockaddr_in to{};
#ifndef __linux__ // the console's BSD sockets have sin_len; the host build has not
    to.sin_len = sizeof to; // as spot5 does for its loopback helper
#endif
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<std::uint16_t>(port));
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (!dialled && connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) != 0)
    {
        reply.refused = errno == ECONNREFUSED;
        return reply = failed(reply, "connect", fd), -1;
    }
    return fd;
}

// Sends a request to the core on a connection of its own (or on fd, a kept one); -1, with reply saying why, when
// it did not go.
int ask(int port, const char *method, const std::string &path, const std::string &body, int timeout_ms, Reply &reply,
        int fd = -1, const std::string &extra = {})
{
    if (fd < 0 && (fd = open_core(port, timeout_ms, reply)) < 0)
        return -1;
    std::string request = std::string(method) + " " + path +
                          " HTTP/1.0\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n"
                          "X-Discord-Native: 1\r\nX-Core-Key: " + hui::ps5::core_key() +
                          "\r\nX-App-Front: " + (g_front ? "1" : "0") +
                          "\r\n" + extra + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    for (std::size_t sent = 0; sent < request.size();)
    {
        const ssize_t w = send(fd, request.data() + sent, request.size() - sent, 0);
        if (w <= 0)
            return reply = failed(reply, "send", fd), -1;
        sent += static_cast<std::size_t>(w);
    }
    return fd;
}

Reply http(int port, const char *method, const std::string &path, const std::string &body = {},
           std::size_t max = kReplyMax, int timeout_ms = 8000)
{
    Reply reply;
    const int fd = ask(port, method, path, body, timeout_ms, reply);
    if (fd < 0)
        return reply;
    std::string raw;
    char buf[16384];
    for (ssize_t r; (r = recv(fd, buf, sizeof buf, 0)) > 0;)
    {
        raw.append(buf, static_cast<std::size_t>(r));
        if (raw.size() > max)
            return failed(reply, max == kReplyMax ? "recv (over 16 MiB)" : "recv (over 256 MiB)", fd);
    }
    close(fd);
    const std::size_t split = raw.find("\r\n\r\n");
    if (split == std::string::npos || std::sscanf(raw.c_str(), "HTTP/%*s %d", &reply.status) != 1)
        return failed(reply, raw.empty() ? "recv (empty)" : "recv (no HTTP head)");
    reply.body = raw.substr(split + 4);
    return reply;
}

// The questions repeated all the time share one kept connection, and a reply that is still the
// same comes back empty (src/web.c reply_poll): this gives the last one again, marked.
class Poller
{
  public:
    ~Poller()
    {
        drop();
    }
    void forget() // another Client: it has seen none of the replies
    {
        drop();
        held_.clear();
    }
    Reply get(int port, const std::string &path)
    {
        Held &held = held_[path];
        for (;;)
        {
            Reply reply;
            const bool kept = fd_ >= 0;
            const int fd = ask(port, "GET", path, {}, 8000, reply, fd_, "X-Have: " + held.mark + "\r\n");
            std::string raw;
            if (fd >= 0)
            {
                fd_ = fd;
                std::size_t head = std::string::npos, want = 0;
                char buf[16384];
                while (head == std::string::npos || raw.size() < want)
                {
                    const ssize_t r = recv(fd_, buf, sizeof buf, 0);
                    if (r <= 0)
                        break;
                    raw.append(buf, static_cast<std::size_t>(r));
                    if (raw.size() > kReplyMax)
                        break;
                    if (head == std::string::npos && (head = raw.find("\r\n\r\n")) != std::string::npos)
                        want = head + 4 + std::strtoul(value(raw, head, "Content-Length: ").c_str(), nullptr, 10);
                }
                if (head != std::string::npos && raw.size() == want &&
                    std::sscanf(raw.c_str(), "HTTP/%*s %d", &reply.status) == 1)
                {
                    const std::string mark = value(raw, head, "X-Have: ");
                    if (value(raw, head, "Connection: ") != "keep-alive")
                        drop();
                    if (reply.status == 304)
                    {
                        reply.status = 200;
                        reply.body = held.body;
                        reply.same = true;
                    }
                    else
                    {
                        reply.body = raw.substr(head + 4);
                        held = {mark, reply.body};
                    }
                    return reply;
                }
                reply = failed(reply, raw.empty() ? "recv (empty)" : "recv (cut short)");
            }
            else
                fd_ = -1; // ask closed it
            drop();
            if (!kept) // a kept one may have been closed since (the app stood still in a game): once more, afresh
                return reply;
        }
    }

  private:
    struct Held
    {
        std::string mark, body;
    };
    static std::string value(const std::string &raw, std::size_t head, const char *name)
    {
        const std::size_t at = raw.find(name);
        if (at == std::string::npos || at > head)
            return {};
        const std::size_t from = at + std::strlen(name);
        return raw.substr(from, raw.find("\r\n", from) - from);
    }
    void drop()
    {
        if (fd_ >= 0)
            close(fd_);
        fd_ = -1;
    }
    int fd_ = -1;
    std::unordered_map<std::string, Held> held_;
};
Poller g_poller; // the client thread's

CoreConnection::Reply core_reply(const Reply &reply, const json &state)
{
    using CoreReply = CoreConnection::Reply;
    if (state.is_object() && flag(state, "quitting", false))
        return CoreReply::quitting;
    if (reply.refused)
        return CoreReply::refused;
    if (reply.status < 0)
        return CoreReply::failed;
    if (reply.status == 200 && state.is_object() && !text(state, "state").empty())
        return CoreReply::state;
    return CoreReply::responding;
}

// ---- JSON to the model ---------------------------------------------------------

Presence presence_of(const std::string &status)
{
    if (status == "online")
        return Presence::online;
    if (status == "idle")
        return Presence::idle;
    if (status == "dnd")
        return Presence::dnd;
    return Presence::offline;
}

User user_from(const json &u)
{
    User user;
    user.id = text(u, "id");
    user.name = text(u, "global_name");
    if (user.name.empty())
        user.name = text(u, "username");
    const std::string avatar = text(u, "avatar");
    if (!avatar.empty())
        user.avatar_url = "https://cdn.discordapp.com/avatars/" + user.id + "/" + avatar + ".webp?size=128";
    else if (!user.id.empty())
    {
        // No picture of their own: Discord's default for the account, as the official client shows.
        const unsigned long long id = std::strtoull(user.id.c_str(), nullptr, 10);
        user.avatar_url = "https://cdn.discordapp.com/embed/avatars/" + std::to_string((id >> 22) % 6) + ".png";
    }
    user.art = art_for(user.id, kAvatarArt);
    return user;
}

// Role and channel names by id for readable(), refreshed with each /api/chat.
// shortcut: one global map behind a mutex; readable() runs on two threads.
std::mutex g_names_mutex;
std::unordered_map<std::string, std::string> g_names;

std::string name_of(const std::string &id, const std::string &fallback)
{
    std::lock_guard<std::mutex> lock(g_names_mutex);
    const auto it = g_names.find(id);
    return it == g_names.end() ? fallback : it->second;
}

// The people a message mentions, and every role and channel we know.
NameOf names_in(const json &m)
{
    std::map<std::string, std::string> people;
    if (m.contains("mentions") && m["mentions"].is_array())
        for (const json &u : m["mentions"])
            people[text(u, "id")] = user_from(u).name;
    return [people = std::move(people)](char kind, const std::string &id)
    {
        const auto at = people.find(id);
        return kind == '@' && at != people.end() ? at->second : name_of(id, "");
    };
}

// "2026-12-23T18:25:08.123000+00:00", as Discord sends it (always UTC); 0 when it is not one.
std::int64_t iso_ms(const std::string &iso)
{
    int y, mo, d, h, mi, se;
    if (std::sscanf(iso.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &se) != 6 || mo < 1 || mo > 12)
        return 0;
    const std::int64_t yy = mo <= 2 ? y - 1 : y, era = yy / 400, yoe = yy - era * 400;
    const std::int64_t doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return ((days * 24 + h) * 60 + mi) * 60000 + se * 1000;
}

// Discord markup as people read it: <:name:id> and <a:name:id> become :name:,
// <@id> becomes @name (from the message's mentions), <@&id> @role, <#id> #channel.
// emojis: when given, server emoji become kEmojiMark (drawn as pictures) and
// are listed there in order; else they read as :name:.
std::string readable(const std::string &content, const json &m, std::vector<Emoji> *emojis = nullptr)
{
    std::string out;
    out.reserve(content.size());
    for (std::size_t i = 0; i < content.size();)
    {
        // A Unicode emoji: a mark too, drawn in colour from the baked set or Twemoji.
        if (const std::size_t n = emojis ? emoji_length(content, i) : 0)
        {
            emojis->push_back({std::string(), content.substr(i, n)});
            out += kEmojiMark;
            i += n;
            continue;
        }
        const std::size_t close = content[i] == '<' ? content.find('>', i) : std::string::npos;
        if (close == std::string::npos || close - i > 96)
        {
            out += content[i++];
            continue;
        }
        const std::string tag = content.substr(i + 1, close - i - 1);
        std::string shown;
        if (tag.rfind(":", 0) == 0 || tag.rfind("a:", 0) == 0)
        {
            const std::size_t start = tag.find(':') + 1;
            const std::size_t end = tag.find(':', start);
            if (end != std::string::npos)
            {
                shown = ":" + tag.substr(start, end - start) + ":";
                if (emojis && end + 1 < tag.size())
                {
                    emojis->push_back({tag.substr(end + 1), tag.substr(start, end - start), tag[0] == 'a'});
                    shown = kEmojiMark;
                }
            }
        }
        else if (tag.rfind("@&", 0) == 0)
            shown = "@" + name_of(tag.substr(2), "role");
        else if (tag.rfind("@", 0) == 0)
        {
            const std::string id = tag.substr(tag.rfind("@!", 0) == 0 ? 2 : 1);
            shown = "@user";
            if (m.contains("mentions") && m["mentions"].is_array())
                for (const json &u : m["mentions"])
                    if (text(u, "id") == id)
                        shown = "@" + user_from(u).name;
        }
        else if (tag.rfind("#", 0) == 0)
            shown = "#" + name_of(tag.substr(1), "channel");
        if (shown.empty())
        {
            out += content[i++];
            continue;
        }
        out += shown;
        i = close + 1;
    }
    // [text](https://...) reads as its text; "# ", "## ", "### " and "-# " open headings and small print.
    // R20-3: this loop is quadratic. Discord caps messages at 4000 characters, so only
    // fuzzed or absurd mention expansions get this big; leave those unstripped.
    // shortcut: size guard, not a linear rewrite; revisit if real messages ever hit it.
    constexpr std::size_t kLinkScanMax = 16384;
    for (std::size_t open = out.size() <= kLinkScanMax ? out.find('[') : std::string::npos;
         open != std::string::npos; open = out.find('[', open + 1))
    {
        const std::size_t mid = out.find("](", open);
        const std::size_t end = mid == std::string::npos ? mid : out.find(')', mid);
        if (end == std::string::npos || out.find('\n', open) < mid || out.compare(mid + 2, 4, "http") != 0)
            continue;
        out.erase(mid, end + 1 - mid);
        out.erase(open, 1);
    }
    for (std::size_t line = 0; line < out.size();)
    {
        for (const char *marker : {"### ", "## ", "# ", "-# "})
            if (out.compare(line, std::strlen(marker), marker) == 0)
            {
                out.erase(line, std::strlen(marker));
                break;
            }
        const std::size_t next = out.find('\n', line);
        line = next == std::string::npos ? out.size() : next + 1;
    }
    // \* \` \# ...: escaped, shown as typed. Mark them so the passes below keep them.
    for (std::size_t i = 0; i + 1 < out.size(); ++i)
        if (out[i] == '\\' && std::ispunct(static_cast<unsigned char>(out[i + 1])))
        {
            out[i++] = '\x01';
            out[i] = static_cast<char>(out[i] | 0x80); // hidden from the marker passes until restored
        }
    // Markdown markers read as noise without styling: drop the paired ones.
    // shortcut: no bold/italic/code styling yet; draw runs with the semibold and mono faces later.
    for (const char *marker : {"**", "__", "~~", "||", "```", "`"})
    {
        const std::string mk = marker;
        std::size_t first = out.find(mk);
        while (first != std::string::npos)
        {
            const std::size_t second = out.find(mk, first + mk.size());
            if (second == std::string::npos)
                break;
            out.erase(second, mk.size());
            out.erase(first, mk.size());
            first = out.find(mk, second - mk.size());
        }
    }
    // *italic* and _italic_: only hugging a word, so 2*3*4 and snake_case stay.
    for (const char mk : {'*', '_'})
        for (std::size_t first = out.find(mk); first != std::string::npos; first = out.find(mk, first + 1))
        {
            const std::size_t second = out.find(mk, first + 1);
            if (second == std::string::npos)
                break;
            const bool hugs = second > first + 1 && out[first + 1] != ' ' && out[second - 1] != ' ' &&
                              (first == 0 || !std::isalnum(static_cast<unsigned char>(out[first - 1]))) &&
                              (second + 1 >= out.size() || !std::isalnum(static_cast<unsigned char>(out[second + 1])));
            if (!hugs)
                continue;
            out.erase(second, 1);
            out.erase(first, 1);
        }
    for (std::size_t i = 0; i + 1 < out.size(); ++i)
        if (out[i] == '\x01')
            out[i + 1] = static_cast<char>(out[i + 1] & 0x7f);
    out.erase(std::remove(out.begin(), out.end(), '\x01'), out.end());
    return out;
}

std::string size_text(double size)
{
    char out[32];
    std::snprintf(out, sizeof out, size >= 1048576 ? "%.1f MB" : "%.0f KB", size >= 1048576 ? size / 1048576 : size / 1024);
    return out;
}

constexpr const char *kBase64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64(const std::vector<std::uint8_t> &data)
{
    std::string out;
    for (std::size_t i = 0; i < data.size(); i += 3)
    {
        const std::uint32_t v = static_cast<std::uint32_t>(data[i]) << 16 |
                                (i + 1 < data.size() ? static_cast<std::uint32_t>(data[i + 1]) << 8 : 0) |
                                (i + 2 < data.size() ? data[i + 2] : 0u);
        for (std::size_t k = 0; k < 4; ++k)
            out += k <= data.size() - i ? kBase64[v >> (18 - 6 * k) & 63u] : '=';
    }
    return out;
}

std::vector<std::uint8_t> unbase64(const std::string &data)
{
    std::vector<std::uint8_t> out;
    std::uint32_t v = 0;
    int bits = 0;
    for (const char c : data)
    {
        const char *at = c != '\0' ? std::strchr(kBase64, c) : nullptr;
        if (at == nullptr)
            break;
        v = v << 6 | static_cast<std::uint32_t>(at - kBase64);
        if ((bits += 6) >= 8)
            out.push_back(static_cast<std::uint8_t>(v >> (bits -= 8)));
    }
    return out;
}

// Discord's mark for an animated picture (flag 1 << 5), or a GIF by its name.
bool moves(const json &media, const std::string &url)
{
    const std::string path = url.substr(0, url.find_first_of("?#"));
    return (clamp_num(num(media, "flags", 0.0), 0) & 32) != 0 || (path.size() > 4 && path.compare(path.size() - 4, 4, ".gif") == 0);
}

// A GIF from Tenor or GIPHY comes with a still picture and a video. The same address with another
// ending is the picture that moves: "<id>AAAAD/name.png" is "<id>AAAA1/name.webp" (Tenor), and
// ".../media/<id>/giphy_s.gif" is "/media/<id>/200w.webp" (GIPHY).
std::string film_of(const std::string &still)
{
    const std::string tenor = "https://media.tenor.com/";
    if (still.rfind(tenor, 0) == 0)
    {
        const std::size_t slash = still.find('/', tenor.size()), dot = still.rfind('.');
        if (slash == std::string::npos || dot == std::string::npos || dot < slash || slash < tenor.size() + 6 || still.compare(slash - 5, 4, "AAAA") != 0)
            return {};
        return still.substr(0, slash - 1) + "1" + still.substr(slash, dot - slash) + ".webp";
    }
    const std::size_t host = still.find(".giphy.com/media/");
    if (still.rfind("https://media", 0) != 0 || host == std::string::npos || host > 14)
        return {};
    // With or without a "v1.<token>" before the id.
    const std::size_t end = still.rfind('/'), start = still.rfind('/', end - 1);
    const std::string id = still.substr(start + 1, end - start - 1);
    return id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos
               ? std::string()
               : "https://media.giphy.com/media/" + id + "/200w.webp";
}

void attachments_from(const json &m, Message &out)
{
    if (m.contains("attachments") && m["attachments"].is_array())
        for (const json &a : m["attachments"])
        {
            Attachment att;
            att.name = text(a, "filename");
            att.url = text(a, "proxy_url");
            if (att.url.empty())
                att.url = text(a, "url");
            att.image = text(a, "content_type").rfind("image/", 0) == 0;
            att.video = text(a, "content_type").rfind("video/", 0) == 0;
            if (att.video)
                att.clip_url = text(a, "url"), att.bytes = static_cast<std::uint64_t>(std::clamp(num(a, "size", 0.0), 0.0, 1e12));
            att.moving = att.image && (text(a, "content_type") == "image/gif" || moves(a, att.url));
            att.size_text = size_text(num(a, "size", 0.0));
            att.w = clamp_num(num(a, "width", 0.0), 0), att.h = clamp_num(num(a, "height", 0.0), 0);
            if (!text(a, "waveform").empty())
            {
                att.waveform = unbase64(text(a, "waveform"));
                att.seconds = static_cast<float>(clamp_num(num(a, "duration_secs", 0.0) * 10.0, 0, 0, 360000)) / 10.0f;
                att.sound_url = text(a, "url");
            }
            att.art = art_for(att.name, kSceneArt);
            out.attachments.push_back(att);
        }
}

// ---- embeds

std::shared_ptr<const Rich> rich_of(const std::string &raw, const NameOf &names, const std::string &me_id = {})
{
    return raw.empty() ? nullptr : std::make_shared<const Rich>(parse_markdown(raw, names, me_id));
}

EmbedPicture picture_from(const json &e, const char *key)
{
    EmbedPicture p;
    const auto at = e.find(key);
    if (at == e.end() || !at->is_object())
        return p;
    p.url = text(*at, "proxy_url");
    if (p.url.empty())
        p.url = text(*at, "url"); // refused by the core unless it is Discord's
    p.w = clamp_num(num(*at, "width", 0.0), 0, 0, 1 << 20), p.h = clamp_num(num(*at, "height", 0.0), 0, 0, 1 << 20);
    p.film = film_of(text(*at, "url"));
    p.moving = p.film.empty() && moves(*at, text(*at, "url"));
    return p;
}

Embed embed_from(const json &e, const NameOf &names)
{
    Embed out;
    const std::string type = text(e, "type");
    const auto part = [&](const char *key) -> json { const auto at = e.find(key); return at != e.end() && at->is_object() ? *at : json::object(); };
    const json author = part("author"), footer = part("footer");
    out.has_color = e.contains("color") && e["color"].is_number();
    out.color = static_cast<std::uint32_t>(clamp_num(num(e, "color", 0.0), 0, 0, 0xffffff));
    out.provider = text(part("provider"), "name");
    out.author = text(author, "name"), out.author_icon = text(author, "proxy_icon_url");
    out.footer = text(footer, "text"), out.footer_icon = text(footer, "proxy_icon_url");
    out.title = rich_of(text(e, "title"), names);
    out.title_link = !text(e, "url").empty();
    out.time_ms = iso_ms(text(e, "timestamp"));
    if (e.contains("fields") && e["fields"].is_array())
        for (const json &f : e["fields"])
            if (out.fields.size() < 25)
                out.fields.push_back({rich_of(text(f, "name"), names), rich_of(text(f, "value"), names), flag(f, "inline", false)});
    if (type == "video")
        out.clip = text(part("video"), "proxy_url");
    EmbedPicture image = picture_from(e, "image");
    out.thumbnail = picture_from(e, "thumbnail");
    if (type == "image" || type == "gifv" || type == "video" || type == "article")
    {
        out.kind = type == "image"  ? Embed::Kind::picture
                   : type == "gifv" ? Embed::Kind::gif
                   : type == "video" ? Embed::Kind::video
                                     : Embed::Kind::article;
        if (image.url.empty())
            image = out.thumbnail;
        out.thumbnail = {};
    }
    if (out.kind != Embed::Kind::video) // Discord's page leaves a video's text out
        out.text = rich_of(text(e, "description"), names);
    if (!image.url.empty())
        out.pictures.push_back(image);
    return out;
}

void embeds_from(const json &m, const NameOf &names, Message &out)
{
    if (!m.contains("embeds") || !m["embeds"].is_array())
        return;
    std::string post; // the address of the last one: a post with several pictures comes as several embeds
    std::shared_ptr<Embed> last;
    for (const json &e : m["embeds"])
    {
        if (!e.is_object() || out.embeds.size() >= 10)
            continue;
        Embed embed = embed_from(e, names);
        const std::string url = text(e, "url");
        if (last && !url.empty() && url == post && !embed.title && !embed.text && !embed.pictures.empty())
        {
            if (last->pictures.size() < 4)
                last->pictures.push_back(embed.pictures[0]);
            continue;
        }
        // A link that is all the message says gives way to its picture.
        if ((embed.kind == Embed::Kind::picture || embed.kind == Embed::Kind::gif) && text(m, "content") == url && !embed.pictures.empty())
            out.rich = nullptr, out.content.clear();
        post = url;
        last = std::make_shared<Embed>(std::move(embed));
        out.embeds.push_back(last);
    }
}

// What bots build from parts (Discord's components): their text and pictures become a card like
// an embed's; buttons and menus are named, as they only work in Discord's own app.
void parts_from(const json &parts, const NameOf &names, std::string &words, std::string &buttons, Embed &card, int depth)
{
    if (!parts.is_array() || depth > 4)
        return;
    const auto picture = [&](const json &of, const char *key)
    {
        const EmbedPicture p = picture_from(of, key);
        return p;
    };
    for (const json &c : parts)
    {
        if (!c.is_object())
            continue;
        const int type = clamp_num(num(c, "type", 0.0), 0);
        if (type == 10 && !text(c, "content").empty()) // text
            words += (words.empty() ? "" : "\n") + text(c, "content");
        else if (type == 2 && !text(c, "label").empty()) // a button
            buttons += (buttons.empty() ? "" : ", ") + text(c, "label");
        else if (type >= 3 && type <= 8)
            buttons += (buttons.empty() ? "" : ", ") + (text(c, "placeholder").empty() ? std::string("a menu") : text(c, "placeholder"));
        else if (type == 12 && c.contains("items") && c["items"].is_array()) // a gallery
            for (const json &item : c["items"])
                if (EmbedPicture p = item.is_object() ? picture(item, "media") : EmbedPicture{}; !p.url.empty() && card.pictures.size() < 10)
                    card.pictures.push_back(std::move(p));
        if (c.contains("components"))
            parts_from(c["components"], names, words, buttons, card, depth + 1);
        if (c.contains("accessory") && c["accessory"].is_object())
        {
            if (EmbedPicture p = picture(c["accessory"], "media"); !p.url.empty())
                card.thumbnail = std::move(p);
            else
                parts_from(json::array({c["accessory"]}), names, words, buttons, card, depth + 1);
        }
    }
}

void components_from(const json &m, const NameOf &names, Message &out)
{
    if (!m.contains("components") || !m["components"].is_array())
        return;
    std::string buttons;
    for (const json &c : m["components"])
    {
        if (!c.is_object() || out.embeds.size() >= 10)
            continue;
        Embed card;
        std::string words;
        parts_from(json::array({c}), names, words, buttons, card, 0);
        card.has_color = c.contains("accent_color") && c["accent_color"].is_number();
        card.color = static_cast<std::uint32_t>(clamp_num(num(c, "accent_color", 0.0), 0, 0, 0xffffff));
        card.text = rich_of(words, names);
        if (card.text || !card.pictures.empty())
            out.embeds.push_back(std::make_shared<const Embed>(std::move(card)));
    }
    if (!buttons.empty())
    {
        Embed note;
        note.text = rich_of("-# On your phone or PC: " + buttons, names);
        out.embeds.push_back(std::make_shared<const Embed>(std::move(note)));
    }
}

Message message_from(const json &m, const std::string &me_id)
{
    Message out;
    out.id = text(m, "id");
    out.channel_id = text(m, "channel_id");
    const NameOf names = names_in(m);
    out.content = readable(text(m, "content"), m, &out.emojis);
    out.rich = rich_of(text(m, "content"), names, me_id);
    out.invites = invite_codes(text(m, "content"));
    out.time_ms = snowflake_ms(out.id);
    // Messages without text of their own: say what they are.
    const int type = clamp_num(num(m, "type", 0.0), 0);
    if (type == 7)
        out.content = "joined the server. \xF0\x9F\x91\x8B";
    else if (type == 6)
        out.content = "pinned a message.";
    else if (type >= 8 && type <= 11)
        out.content = "boosted the server.";
    else if (type == 3)
        out.content = "started a call. \xF0\x9F\x93\x9E";
    else if (type == 1 || type == 2)
        out.content = type == 1 ? "added someone to the group." : "left the group.";
    else if (type == 4 || type == 5)
        out.content = "changed the name or icon.";
    else if (type == 18)
        out.content = "started a thread.";
    else if (type == 12)
        out.content = "follows " + text(m, "content") + " here now.";
    else if (type >= 14 && type <= 17)
        out.content = "The server's place in Server Discovery changed.";
    else if (type == 21)
        out.content = "started this thread.";
    else if (type == 22)
        out.content = "Invite your friends to this server.";
    else if (type == 24)
        out.content = "AutoMod blocked a message here.";
    else if (type == 25)
        out.content = "joined with a server subscription.";
    else if (type >= 27 && type <= 31)
        out.content = type == 27 ? "started a Stage." : type == 28 ? "ended the Stage." : type == 31 ? "changed the Stage's topic." : "is a speaker on the Stage.";
    else if (type >= 36 && type <= 39)
        out.content = type == 36 ? "turned on security actions." : type == 37 ? "turned off security actions." : type == 38 ? "reported a raid." : "reported a false alarm.";
    else if (type == 44)
        out.content = "bought something in the server's shop.";
    else if (type == 46)
        out.content = "The poll has ended.";
    if (m.contains("sticker_items") && m["sticker_items"].is_array())
        for (const json &st : m["sticker_items"])
            if (st.is_object() && !text(st, "id").empty())
                out.stickers.push_back({text(st, "id"), text(st, "name"),
                                        clamp_num(num(st, "format_type", 1.0), 1)});
    // A forwarded message carries the original in a snapshot.
    const json *forwarded = nullptr;
    if (out.content.empty() && m.contains("message_snapshots") && m["message_snapshots"].is_array() &&
        !m["message_snapshots"].empty() && m["message_snapshots"][0].contains("message") && m["message_snapshots"][0]["message"].is_object())
    {
        forwarded = &m["message_snapshots"][0]["message"];
        const std::string text_of = readable(text(*forwarded, "content"), *forwarded);
        out.content = "\xE2\x86\xAA Forwarded" + (text_of.empty() ? std::string() : ": " + text_of);
        out.rich = rich_of("-# *\xE2\x86\xAA Forwarded*\n>>> " + text(*forwarded, "content"), names_in(*forwarded), me_id);
        out.invites = invite_codes(text(*forwarded, "content"));
    }
    const auto some = [&](const char *key) { return m.contains(key) && m[key].is_array() && !m[key].empty(); };
    if (out.content.empty() && out.stickers.empty() && !some("attachments") && !some("embeds") && !some("components"))
        out.content = type != 0 && type != 19 && type != 20 && type != 23 ? "[Discord notice " + std::to_string(type) + "]" : "[A message this app cannot show yet]";
    if (!out.content.empty() && forwarded == nullptr && (text(m, "content").empty() || (type != 0 && type != 19 && type != 20 && type != 23)))
        out.rich = nullptr; // what Discord says itself: plain
    if (m.contains("author") && m["author"].is_object())
    {
        out.author_id = text(m["author"], "id");
        const User author = user_from(m["author"]);
        out.author_name = author.name;
        out.author_avatar_url = author.avatar_url;
    }
    out.edited = m.contains("edited_timestamp") && m["edited_timestamp"].is_string();
    if (m.contains("mentions") && m["mentions"].is_array())
        for (const json &u : m["mentions"])
            out.mentions_me |= text(u, "id") == me_id && out.author_id != me_id;
    if (m.contains("referenced_message") && m["referenced_message"].is_object())
    {
        const json &r = m["referenced_message"];
        out.reply_text = readable(text(r, "content"), r);
        if (r.contains("author") && r["author"].is_object())
            out.reply_author = user_from(r["author"]).name;
    }
    attachments_from(m, out);
    embeds_from(m, names, out);
    components_from(m, names, out);
    if (forwarded != nullptr)
    {
        attachments_from(*forwarded, out);
        embeds_from(*forwarded, names, out);
    }
    if (m.contains("reactions") && m["reactions"].is_array())
        for (const json &r : m["reactions"])
        {
            Reaction reaction;
            if (r.contains("emoji") && r["emoji"].is_object())
            {
                reaction.emoji_id = text(r["emoji"], "id");
                reaction.emoji = reaction.emoji_id.empty() ? text(r["emoji"], "name") : ":" + text(r["emoji"], "name") + ":";
            }
            reaction.count = clamp_num(num(r, "count", 0.0), 0);
            reaction.me = flag(r, "me", false);
            if (reaction.count > 0 && !reaction.emoji.empty())
                out.reactions.push_back(reaction);
        }
    return out;
}

} // namespace

Message read_message(const std::string &json_text, const std::string &my_id)
{
    const json m = json::parse(json_text, nullptr, false);
    return m.is_object() ? message_from(m, my_id) : Message{};
}

namespace
{

VoiceState voice_state_of(const std::string &state)
{
    if (state == "joining")
        return VoiceState::joining;
    if (state == "connecting")
        return VoiceState::connecting;
    if (state == "securing")
        return VoiceState::securing;
    if (state == "connected")
        return VoiceState::connected;
    if (state == "error")
        return VoiceState::error;
    return VoiceState::idle;
}

// The room's name, server and member count for the voice screens: a guild room
// by its channel id, a DM call by the other person's name.
void resolve_voice(Snapshot &s)
{
    Voice &v = s.voice;
    // Speaking rings: on the seats in our room, and on the account and friends (Home rows).
    if (const auto room = s.seats.find(v.channel_id); room != s.seats.end())
        for (VoiceSeat &seat : room->second)
            seat.speaking = v.speaking.count(seat.user_id) > 0;
    s.me.speaking = v.speaking.count(s.me.id) > 0;
    for (User &u : s.friends)
        u.speaking = v.speaking.count(u.id) > 0;
    v.room_name.clear();
    v.guild_name.clear();
    v.member_count = 0;
    if (!v.active())
        return;
    const auto seats = s.seats.find(v.channel_id);
    v.member_count = seats == s.seats.end() ? 0 : static_cast<int>(seats->second.size());
    for (const Guild &g : s.guilds)
        for (const Room &r : g.rooms)
            if (r.id == v.channel_id)
            {
                v.room_name = r.name;
                v.guild_name = g.name;
            }
    if (v.room_name.empty())
        for (const auto &[user_id, channel] : s.dm_by_user)
            if (channel == v.channel_id)
                if (const User *u = find_user(s, user_id))
                    v.room_name = u->name;
}

// What a server (or "@me", the DMs) is set to: its own entry, then what its categories and channels say.
struct Quiet
{
    Quiet(const json &notify, const std::string &guild, int usual) : usual_(usual)
    {
        const auto at = notify.find(guild);
        if (at == notify.end() || !at->is_object())
            return;
        all_ = &*at;
        if (at->contains("channel_overrides") && (*at)["channel_overrides"].is_array())
            for (const json &o : (*at)["channel_overrides"])
                if (o.is_object())
                    of_[text(o, "channel_id")] = &o;
    }
    bool muted(const std::string &channel, const std::string &parent) const { return off(own(channel)) || off(own(parent)) || off(all_); }
    bool every(const std::string &channel, const std::string &parent) const
    {
        for (const json *o : {own(channel), own(parent), all_})
            if (const int level = o != nullptr ? clamp_num(num(*o, "message_notifications", 3.0), 3) : 3; level != 3) // 3: as the next one up says
                return level == 0;
        return usual_ == 0;
    }

  private:
    const json *own(const std::string &id) const
    {
        const auto at = id.empty() ? of_.end() : of_.find(id);
        return at == of_.end() ? nullptr : at->second;
    }
    // Muted, and the mute has not run out.
    static bool off(const json *o)
    {
        if (o == nullptr || !flag(*o, "muted", false))
            return false;
        const std::int64_t end = o->contains("mute_config") && (*o)["mute_config"].is_object() ? iso_ms(text((*o)["mute_config"], "end_time")) : 0;
        return end == 0 || end > now_ms();
    }
    const json *all_ = nullptr;
    std::map<std::string, const json *> of_;
    int usual_;
};

// Rebuilds the account part of s from /api/chat, keeping loaded messages and mentions.
void apply_tree(Snapshot &s, const json &t)
{
    std::map<std::string, User> users;
    if (t.contains("users") && t["users"].is_object())
        for (const auto &[id, u] : t["users"].items())
            users[id] = user_from(u);
    const json &me = t.contains("me") ? t["me"] : json::object();
    s.me = user_from(me);
    s.me.presence = Presence::online;
    s.nitro = me.contains("premium_type") && me["premium_type"].is_number() && me["premium_type"].get<double>() > 0;
    const json &presence = t.contains("presence") ? t["presence"] : json::object();
    const json &voice = t.contains("voice") ? t["voice"] : json::object();
    const json &reads = t.contains("reads") ? t["reads"] : json::object();

    // Rooms by channel id, to name a friend's room and to list live rooms.
    struct RoomRef
    {
        std::string guild_id, guild_name, name;
    };
    std::map<std::string, RoomRef> rooms;
    std::map<std::string, std::int64_t> pinged; // when each channel last called for us: only the messages say it
    for (const Guild &g : s.guilds)
        for (const Channel &c : g.channels)
            if (c.ping_ms != 0)
                pinged[c.id] = c.ping_ms;
    s.guilds.clear();
    const json &notify = t.contains("notify") && t["notify"].is_object() ? t["notify"] : json::object();
    auto read_of = [&reads](const std::string &channel, const std::string &last_message) {
        std::pair<bool, int> out{false, 0};
        const auto r = reads.find(channel);
        if (r == reads.end())
            return out;
        out.second = mention_count(*r);
        const std::string last_read = text(*r, "last_read");
        out.first = !last_message.empty() && snowflake(last_message) > snowflake(last_read);
        return out;
    };

    if (t.contains("guilds") && t["guilds"].is_array())
        for (const json &g : t["guilds"])
        {
            Guild guild;
            guild.id = text(g, "id");
            guild.name = text(g, "name");
            const std::string icon = text(g, "icon");
            const std::string icon_file = "https://cdn.discordapp.com/icons/" + guild.id + "/" + icon + ".webp?size=";
            if (!icon.empty())
                guild.icon_url = icon_file + "128";
            if (const std::string banner = text(g, "banner"); !banner.empty())
                guild.banner_url = "https://cdn.discordapp.com/banners/" + guild.id + "/" + banner + ".webp?size=600";
            else if (const std::string splash = text(g, "splash"); !splash.empty())
                guild.banner_url = "https://cdn.discordapp.com/splashes/" + guild.id + "/" + splash + ".webp?size=600";
            else if (!icon.empty())
                guild.banner_url = icon_file + "512";
            guild.art = art_for(guild.id, kSceneArt);
            guild.members = clamp_num(num(g, "member_count", 0.0), 0);
            if (g.contains("emojis") && g["emojis"].is_array())
                for (const json &e : g["emojis"])
                    if (e.is_object() && !text(e, "id").empty())
                        guild.emojis.push_back({text(e, "id"), text(e, "name"),
                                                e.contains("animated") && e["animated"].is_boolean() && e["animated"].get<bool>(),
                                                !(e.contains("available") && e["available"].is_boolean()) ||
                                                    e["available"].get<bool>()}); // null: the core had none
            if (g.contains("stickers") && g["stickers"].is_array())
                for (const json &st : g["stickers"])
                    if (st.is_object() && !text(st, "id").empty())
                        guild.stickers.push_back(
                            {text(st, "id"), text(st, "name"),
                             clamp_num(num(st, "format_type", 1.0), 1),
                             !(st.contains("available") && st["available"].is_boolean()) ||
                                 st["available"].get<bool>()});
            {
                std::lock_guard<std::mutex> lock(g_names_mutex);
                if (g.contains("roles") && g["roles"].is_object())
                    for (const auto &[id, name] : g["roles"].items())
                        if (name.is_string())
                            g_names[id] = name.get<std::string>();
                if (g.contains("channels") && g["channels"].is_array())
                    for (const json &c : g["channels"])
                        g_names[text(c, "id")] = text(c, "name");
            }
            if (g.contains("channels"))
            {
                // Discord's order: channels without a category first, then each
                // category by its position, channels by theirs within it.
                std::map<std::string, std::pair<double, std::string>> categories;
                for (const json &c : g["channels"])
                    if (clamp_num(num(c, "type", 0.0), 0) == 4)
                        categories[text(c, "id")] = {num(c, "position", 0.0), text(c, "name")};
                std::vector<std::pair<std::pair<double, double>, Channel>> ordered;
                const Quiet quiet(notify, guild.id, clamp_num(num(g, "default_message_notifications", 1.0), 1));
                for (const json &c : g["channels"])
                {
                    const int type = clamp_num(num(c, "type", 0.0), 0);
                    if (type == 4) // categories only group channels
                        continue;
                    Channel ch;
                    ch.id = text(c, "id");
                    ch.name = text(c, "name");
                    ch.topic = text(c, "topic");
                    ch.can_send = flag(c, "can_send", true);
                    ch.kind = type == 5 ? ChannelKind::announcement : ChannelKind::text;
                    const std::string last = text(c, "last_message_id");
                    ch.last_ms = snowflake_ms(last);
                    const auto parent = categories.find(text(c, "parent_id"));
                    const double category_pos = parent == categories.end() ? -1.0 : parent->second.first;
                    if (parent != categories.end())
                        ch.category = parent->second.second;
                    const auto [has_unread, mentions] = read_of(ch.id, last);
                    ch.muted = quiet.muted(ch.id, text(c, "parent_id")), ch.every = quiet.every(ch.id, text(c, "parent_id"));
                    ch.has_unread = has_unread && !ch.muted; // as in Discord: a muted channel does not light up
                    ch.unread = mentions;
                    ch.mentioned = mentions > 0;
                    if (const auto at = pinged.find(ch.id); at != pinged.end())
                        ch.ping_ms = at->second;
                    ordered.emplace_back(std::make_pair(category_pos, num(c, "position", 0.0)), ch);
                }
                std::stable_sort(ordered.begin(), ordered.end(),
                                 [](const auto &a, const auto &b) { return a.first < b.first; });
                for (auto &[pos, ch] : ordered)
                    guild.channels.push_back(std::move(ch));
            }
            if (g.contains("rooms"))
                for (const json &r : g["rooms"])
                {
                    Room room;
                    room.id = text(r, "id");
                    room.name = text(r, "name");
                    room.guild_id = guild.id;
                    room.guild_name = guild.name;
                    room.art_url = guild.banner_url;
                    room.art = art_for(room.id, kSceneArt);
                    rooms[room.id] = {guild.id, guild.name, room.name};
                    const auto states = voice.find(room.id);
                    if (states != voice.end() && states->is_array() && !states->empty())
                    {
                        for (const json &st : *states)
                            room.member_ids.push_back(text(st, "user_id"));
                        room.member_count = static_cast<int>(room.member_ids.size());
                    }
                    guild.rooms.push_back(room);
                }
            s.guilds.push_back(std::move(guild));
        }
    list_live(s);

    // Friends with presence and the room they are in.
    std::map<std::string, std::string> in_room;
    for (const auto &[channel, states] : voice.items())
        if (states.is_array())
            for (const json &st : states)
                in_room[text(st, "user_id")] = channel;
    s.friends.clear();
    s.friends_online = 0;
    if (t.contains("friends") && t["friends"].is_array())
        for (const json &id_json : t["friends"])
        {
            const std::string id = id_json.is_string() ? id_json.get<std::string>() : std::string();
            User u = users.count(id) ? users[id] : User{};
            u.id = id;
            u.is_friend = true;
            u.art = art_for(id, kAvatarArt);
            const auto p = presence.find(id);
            if (p != presence.end())
            {
                u.presence = presence_of(text(*p, "status"));
                u.activity = text(*p, "activity");
                if (!u.activity.empty())
                    u.activity = "Playing " + u.activity;
            }
            const auto room = in_room.find(id);
            if (room != in_room.end() && rooms.count(room->second))
                u.voice_room = rooms[room->second].name;
            if (u.presence != Presence::offline)
                ++s.friends_online;
            s.friends.push_back(u);
        }
    // Other people seen in rooms or DMs, so avatars and names resolve.
    for (const auto &[id, u] : users)
    {
        const bool known = id == s.me.id || std::any_of(s.friends.begin(), s.friends.end(),
                                                         [&](const User &f) { return f.id == id; });
        if (!known)
        {
            User other = u;
            other.presence = Presence::offline;
            s.friends.push_back(other); // offline: Home rows skip them, lookups find them
        }
    }

    for (const auto &[key, list] : {std::pair{"asked_us", &s.asked_us}, std::pair{"asked", &s.asked}, std::pair{"blocked", &s.blocked}})
    {
        list->clear();
        if (t.contains(key) && t[key].is_array())
            for (const json &id : t[key])
                if (id.is_string())
                    list->push_back(id.get<std::string>());
    }

    // Direct messages: by recency, unread ones counted.
    std::vector<Conversation> dms;
    const Quiet quiet(notify, "@me", 0);
    if (t.contains("dms") && t["dms"].is_array())
        for (const json &d : t["dms"])
        {
            Conversation conv;
            conv.channel_id = text(d, "id");
            const std::string last = text(d, "last_message_id");
            conv.time_ms = snowflake_ms(last);
            std::string name = text(d, "name");
            if (d.contains("recipient_ids") && d["recipient_ids"].is_array() && !d["recipient_ids"].empty())
            {
                conv.user_id = d["recipient_ids"][0].is_string() ? d["recipient_ids"][0].get<std::string>() : "";
                if (name.empty())
                    for (const json &rid : d["recipient_ids"])
                        if (rid.is_string() && users.count(rid.get<std::string>()))
                            name += (name.empty() ? "" : ", ") + users[rid.get<std::string>()].name;
            }
            conv.title = name.empty() ? std::string("Direct message") : name;
            if (clamp_num(num(d, "type", 1.0), 1) == 1 && !conv.user_id.empty())
                s.dm_by_user[conv.user_id] = conv.channel_id;
            const auto [has_unread, mentions] = read_of(conv.channel_id, last);
            conv.unread = has_unread ? std::max(1, mentions) : 0;
            conv.muted = quiet.muted(conv.channel_id, {});
            dms.push_back(conv);
        }
    s.dms = std::move(dms);
    list_recent(s);

    // Who is in each voice channel and DM call, for the voice screens.
    s.seats.clear();
    for (const auto &[channel, states] : voice.items())
    {
        std::vector<VoiceSeat> &seats = s.seats[channel];
        if (states.is_array())
            for (const json &st : states)
                seats.push_back({text(st, "user_id"), flag(st, "self_mute", false), flag(st, "self_deaf", false),
                                 false, flag(st, "self_stream", false)});
    }
    // DM calls going on or ringing; a ring lists the people it still rings.
    s.calls.clear();
    if (t.contains("calls") && t["calls"].is_object())
        for (const auto &[channel, c] : t["calls"].items())
        {
            Call call;
            call.channel_id = channel;
            for (const auto &[user_id, dm] : s.dm_by_user)
                if (dm == channel)
                    call.peer_id = user_id;
            if (c.contains("ringing") && c["ringing"].is_array())
                for (const json &id : c["ringing"])
                    if (id.is_string())
                        call.ringing.push_back(id.get<std::string>());
            s.calls.push_back(call);
        }
    // The voice state itself comes from /api/voice (poll_voice); here only its names.
    resolve_voice(s);
}

// What an event changes in the lists, where it changes it. False: only the whole account says it.
bool apply_change(Snapshot &s, const json &ev)
{
    const std::string type = text(ev, "t"), channel = text(ev, "channel_id"), who = text(ev, "user_id");
    if (ev.contains("user") && ev["user"].is_object())
        note_person(s, user_from(ev["user"]));
    if (type == "VOICE")
    {
        note_voice(s, {who, channel, flag(ev, "self_mute", false), flag(ev, "self_deaf", false), flag(ev, "self_stream", false)});
        resolve_voice(s);
    }
    else if (type == "PRESENCE")
        note_presence(s, who, presence_of(text(ev, "status")), text(ev, "activity"));
    else if (type == "ACK") // read, here or on another device
    {
        const std::string up_to = text(ev, "message_id");
        note_read(s, channel, up_to.empty() ? now_ms() : snowflake_ms(up_to));
    }
    else if (type == "MESSAGE_CREATE")
    {
        const std::string author = ev.contains("author") && ev["author"].is_object() ? text(ev["author"], "id") : std::string();
        return note_message(s, {text(ev, "guild_id"), channel, snowflake_ms(text(ev, "id")), author == s.me.id,
                                clamp_num(num(ev, "ping", num(ev, "notify", 0.0)), 0, -1, 3), clamp_num(num(ev, "unread", -1.0), -1, -1, 1 << 20)});
    }
    return true;
}

} // namespace

void read_account(Snapshot &s, const std::string &tree) { apply_tree(s, json::parse(tree)); }
bool read_change(Snapshot &s, const std::string &event) { return apply_change(s, json::parse(event)); }

static bool account_owned(Request::Kind kind);

// ---- the last Home
// One text: the size of the tree (4 bytes), the tree as /api/chat gave it, then the pictures, each with
// the sizes of its address (2 bytes) and of its data (4 bytes) before them.

namespace
{
constexpr std::size_t kPicturesMax = 400 * 1024, kPictureMax = 120 * 1024;

void put_size(std::string &to, std::size_t n, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        to += static_cast<char>(n >> (8 * i));
}

// The next size and what it counts, taken off the front of `from`; false when it does not add up.
bool take_size(std::string_view &from, std::size_t &n, std::size_t bytes)
{
    if (from.size() < bytes)
        return false;
    n = 0;
    for (std::size_t i = 0; i < bytes; ++i)
        n |= static_cast<std::size_t>(static_cast<unsigned char>(from[i])) << (8 * i);
    from.remove_prefix(bytes);
    return true;
}

// Only what Home shows: no emoji, stickers and roles, and of the channels those with something new for us.
void lighten(json &tree, const Snapshot &home)
{
    const json reads = tree.contains("reads") ? tree["reads"] : json::object();
    std::set<std::string> channels_kept;
    const auto shows = [&](const json &c)
    {
        const std::string id = text(c, "id");
        const auto read = reads.find(id);
        return (read != reads.end() && mention_count(*read) > 0) ||
               std::any_of(home.recent.begin(), home.recent.end(), [&](const Conversation &r) { return r.channel_id == id; });
    };
    if (tree.contains("guilds") && tree["guilds"].is_array())
        for (json &g : tree["guilds"])
        {
            for (const char *key : {"emojis", "stickers", "roles"})
                g.erase(key);
            json channels = json::array();
            if (g.contains("channels") && g["channels"].is_array())
                for (json &c : g["channels"])
                    if (shows(c))
                        channels.push_back(std::move(c));
            for (const json &c : channels)
                channels_kept.insert(text(c, "id"));
            g["channels"] = std::move(channels);
        }
    // The people and read marks of what is left.
    std::set<std::string> people;
    const auto add = [&people](const json &ids)
    {
        for (const json &id : ids)
            if (id.is_string())
                people.insert(id.get<std::string>());
    };
    if (tree.contains("friends"))
        add(tree["friends"]);
    if (tree.contains("dms"))
        for (const json &d : tree["dms"])
        {
            channels_kept.insert(text(d, "id"));
            if (d.contains("recipient_ids"))
                add(d["recipient_ids"]);
        }
    if (tree.contains("voice"))
        for (const json &states : tree["voice"])
            for (const json &st : states)
                people.insert(text(st, "user_id"));
    const auto only = [&tree](const char *key, const std::set<std::string> &kept)
    {
        if (!tree.contains(key) || !tree[key].is_object())
            return;
        json out = json::object();
        for (auto &[id, value] : tree[key].items())
            if (kept.count(id))
                out[id] = std::move(value);
        tree[key] = std::move(out);
    };
    only("users", people), only("reads", channels_kept);
}

// The pictures of Home and of its Servers tab, those in sight first.
std::vector<std::string> pictures_of_home(const Snapshot &s)
{
    std::vector<std::string> out;
    const auto add = [&out](const std::string &url)
    {
        if (!url.empty() && std::find(out.begin(), out.end(), url) == out.end())
            out.push_back(url);
    };
    int n = 0;
    for (const User &u : s.friends)
        if (u.presence != Presence::offline && ++n <= 10)
            add(u.avatar_url);
    for (std::size_t i = 0; i < std::min<std::size_t>(s.live_rooms.size(), 4); ++i)
    {
        add(s.live_rooms[i].art_url);
        for (std::size_t k = 0; k < std::min<std::size_t>(s.live_rooms[i].member_ids.size(), 5); ++k)
            if (const User *u = find_user(s, s.live_rooms[i].member_ids[k]))
                add(u->avatar_url);
    }
    for (const Conversation &c : s.recent)
        if (const User *u = c.user_id.empty() ? nullptr : find_user(s, c.user_id))
            add(u->avatar_url);
    for (std::size_t i = 0; i < std::min<std::size_t>(s.guilds.size(), 6); ++i)
        add(s.guilds[i].icon_url);
    return out;
}
} // namespace

void Client::recall(Memory memory)
{
    memory_ = std::move(memory);
    const std::string kept = memory_.load();
    std::string_view rest = kept;
    std::size_t n = 0;
    if (!take_size(rest, n, 4) || n > rest.size())
        return;
    guarded("recall", [&] {
        const json tree = json::parse(rest.substr(0, n), nullptr, false);
        if (!tree.is_object() || !tree.contains("me"))
            return;
        rest.remove_prefix(n);
        std::lock_guard<std::mutex> lock(mutex_);
        apply_tree(snapshot_, tree);
        snapshot_.remembered = true;
        recalled_ms_ = monotonic_ms();
        for (std::size_t url = 0, size = 0; take_size(rest, url, 2) && take_size(rest, size, 4) && url + size <= rest.size();)
        {
            kept_pictures_[std::string(rest.substr(0, url))] = rest.substr(url, size);
            rest.remove_prefix(url + size);
        }
        publish();
    });
}

void Client::remember()
{
    std::string out;
    put_size(out, home_.size(), 4);
    out += std::exchange(home_, {});
    const std::size_t pictures = out.size();
    for (const std::string &url : home_pictures_)
    {
        const std::string data = stop_ ? std::string() : fetch(url);
        if (data.empty() || data.size() > kPictureMax || url.size() > 2000 || out.size() + data.size() > pictures + kPicturesMax)
            continue;
        put_size(out, url.size(), 2);
        put_size(out, data.size(), 4);
        out += url + data;
    }
    memory_.save(out);
}

bool Client::from_memory() const
{
    return snapshot_.remembered && snapshot_.reconnect_attempt == 0 && snapshot_.waiting_title.empty() &&
           (snapshot_.connection == Connection::starting || snapshot_.connection == Connection::connecting) &&
           monotonic_ms() - recalled_ms_ < 25000;
}

bool Client::waits(const Request &request) const
{
    return snapshot_.remembered && !ready_ && account_owned(request.kind);
}

// ---- client thread -------------------------------------------------------------

Client::~Client()
{
    stop_ = true;
    wake_.set();
    events_wake_.set();
    images_wake_.set();
    for (Lane &lane : lanes_)
        lane.wake.set();
    for (Lane &lane : lanes_)
        if (lane.started)
            pthread_join(lane.thread, nullptr);
    if (started_)
        pthread_join(thread_, nullptr);
    for (int i = 0; i < images_started_; ++i)
        pthread_join(image_threads_[i], nullptr);
    if (events_started_)
        pthread_join(events_thread_, nullptr);
}

// pthread rather than std::thread, as spot5 does on the console.
void Client::start()
{
    // The core may close a connection mid-request; that is an error to retry, not SIGPIPE.
    std::signal(SIGPIPE, SIG_IGN);
    g_poller.forget();
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1u << 20); // JSON parsing of a large account
    started_ = pthread_create(
                   &thread_, &attr,
                   [](void *self) -> void * {
                       static_cast<Client *>(self)->run();
                       return nullptr;
                   },
                   this) == 0;
    events_started_ = pthread_create(
                          &events_thread_, &attr,
                          [](void *self) -> void * {
                              static_cast<Client *>(self)->run_events();
                              return nullptr;
                          },
                          this) == 0;
    for (Lane &lane : lanes_)
    {
        lane.self = this;
        lane.started = pthread_create(
                           &lane.thread, &attr,
                           [](void *arg) -> void * {
                               Lane &mine = *static_cast<Lane *>(arg);
                               mine.self->run_lane(mine);
                               return nullptr;
                           },
                           &lane) == 0;
    }
    for (pthread_t &t : image_threads_)
        images_started_ += pthread_create(
                               &t, &attr,
                               [](void *self) -> void * {
                                   static_cast<Client *>(self)->run_images();
                                   return nullptr;
                               },
                               this) == 0;
    pthread_attr_destroy(&attr);
    if (!started_ || !images_started_ || !events_started_ ||
        !std::all_of(std::begin(lanes_), std::end(lanes_), [](const Lane &l) { return l.started; }))
        hui::sys::log("[CLIENT] could not start its threads");
}

static bool account_owned(Request::Kind kind)
{
    using K = Request::Kind;
    switch (kind)
    {
    case K::open_channel: case K::load_older: case K::send: case K::react: case K::open_dm:
    case K::prefetch: case K::edit: case K::remove: case K::voice_join: case K::voice_call: case K::upload:
    case K::invite: case K::join:
    case K::voice_answer: case K::voice_decline: case K::voice_broadcast: case K::sign_out:
        return true;
    default:
        return false; // console-side work (headset, prefs, updates, quit) stays
    }
}

void Client::enqueue(const Request &request)
{
    using K = Request::Kind;
    int lane = kLanes;
    switch (request.kind)
    {
    case K::open_channel: case K::load_older:
        lane = kHistory;
        break;
    case K::send: case K::react: case K::edit: case K::remove: case K::open_dm: case K::load_sticker_packs:
        lane = kSends;
        break;
    case K::prefetch: case K::invite:
        lane = kAhead;
        break;
    case K::join: case K::profile: case K::friend_add: case K::friend_remove: case K::block:
        lane = kHistory; // the user waits for it
        break;
    default:
        queue_.push_back(request);
        wake_.set();
        return;
    }
    lanes_[lane].queue.push_back(request);
    lanes_[lane].wake.set();
}

void Client::run_lane(Lane &lane)
{
    hui::ThreadUse use("requests");
    while (!stop_)
    {
        use.note();
        for (;;)
        {
            Request request;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (lane.queue.empty() || waits(lane.queue.front()))
                    break;
                request = lane.queue.front();
                lane.queue.pop_front();
            }
            guarded("request", [&] { handle(request); });
        }
        if (&lane == &lanes_[kAhead] && ready_ && monotonic_ms() - last_mentions_ms_ >= 30000)
            guarded("mentions", [&] { poll_mentions(); });
        lane.wake.wait(&lane == &lanes_[kAhead] ? 5000 : 60000);
    }
}

void Client::submit(const Request &incoming)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (account_owned(incoming.kind) && incoming.account != account_)
        return;
    Request request = incoming;
    // Show a sent message at once; the gateway's echo (same nonce) replaces it.
    if (request.kind == Request::Kind::send || request.kind == Request::Kind::upload)
    {
        static std::uint64_t sequence = 0;
        // A snowflake-shaped nonce, as the official client sends.
        request.nonce = std::to_string(((static_cast<std::uint64_t>(now_ms()) - 1420070400000ull) << 22) +
                                       (++sequence & 0x3fffff));
        Message m;
        m.id = "pending-" + request.nonce;
        m.nonce = request.nonce;
        m.channel_id = request.channel_id;
        m.author_id = snapshot_.me.id;
        m.content = readable(request.content, json::object(), &m.emojis); // drawn as the echo will be
        m.rich = rich_of(request.content, names_in(json::object()), snapshot_.me.id);
        if (!request.sticker_id.empty())
            m.stickers.push_back({request.sticker_id, request.sticker_name, request.sticker_format});
        m.time_ms = now_ms();
        m.pending = true;
        for (const FileItem &f : request.files) // as they are on the console, until the echo brings Discord's
        {
            Attachment a;
            a.name = f.name;
            a.image = f.kind == FileItem::Kind::image && request.waveform.empty();
            a.url = f.thumb;
            a.size_text = size_text(static_cast<double>(f.size));
            a.seconds = request.seconds;
            a.waveform = request.waveform;
            m.attachments.push_back(a);
            m.progress = 0.0f;
        }
        std::vector<Message> &ms = edit_messages(snapshot_, request.channel_id);
        for (const Message &original : ms)
            if (!request.reply_to.empty() && original.id == request.reply_to)
            {
                m.reply_author = original.author_name;
                m.reply_text = original.content;
                if (const User *u = find_user(snapshot_, original.author_id))
                    m.reply_author = u->name;
            }
        ms.push_back(m);
        publish();
    }
    enqueue(request);
}

bool Client::pending() { return taken_ != version_; }

bool Client::take(Snapshot &out)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (taken_ == version_)
        return false;
    out = snapshot_;
    if (from_memory())
        out.connection = Connection::ready; // Home and its pages, with a note that we are connecting
    taken_ = version_;
    return true;
}

void Client::publish()
{
    snapshot_.account = account_;
    snapshot_.now_ms = now_ms();
    ++version_;
}

std::int64_t Client::monotonic_ms() const
{
    return steady_clock_ ? steady_clock_() : steady_ms();
}

const std::string &Client::expected_version() const
{
    return bundled_version_override_.empty() ? bundled_version() : bundled_version_override_;
}

void Client::set_front(bool front)
{
    g_front = front;
}

bool Client::front() const
{
    return g_front;
}

void Client::test_notice(const std::string &text)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Notice n;
    n.seq = ++notice_seq_;
    n.channel_id = "test";
    n.author = snapshot_.me;
    n.title = snapshot_.me.name + " (test)";
    n.text = text;
    n.kind = 3;
    n.for_me = true;
    snapshot_.notices.push_back(std::move(n));
    if (snapshot_.notices.size() > 8)
        snapshot_.notices.erase(snapshot_.notices.begin());
    publish();
}

void Client::want_image(const std::string &url)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        image_queue_.push_back(url);
    }
    images_wake_.set();
}


std::vector<Image> Client::take_images()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Image> out;
    out.swap(images_);
    return out;
}

// A picture's pixels; image keeps w 0 when the data is not one. They come from other users:
// nothing over 4096 a side (as image.c caps stb) is allocated.
static void decode_picture(const std::string &body, Image &image)
{
    const auto *data = reinterpret_cast<const std::uint8_t *>(body.data());
    int w = 0, h = 0, n = 0;
    if (WebPGetInfo(data, body.size(), &w, &h))
    {
        if (w > 4096 || h > 4096)
            return;
        image.rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        if (!WebPDecodeRGBAInto(data, body.size(), image.rgba.data(), image.rgba.size(), w * 4))
            return image.rgba.clear();
    }
    else if (std::uint8_t *px = stbi_load_from_memory(data, static_cast<int>(body.size()), &w, &h, &n, 4))
    {
        image.rgba.assign(px, px + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        stbi_image_free(px);
    }
    else
        return;
    image.w = w, image.h = h;
}

// "...#fit=577x215": cut in the middle to that shape and made that small, each pixel from all those it covers.
static bool fit_of(const std::string &url, int &w, int &h, std::string &from)
{
    const std::size_t at = url.rfind("#fit=");
    from = url.substr(0, at);
    return at != std::string::npos && std::sscanf(url.c_str() + at, "#fit=%dx%d", &w, &h) == 2 && w > 0 && h > 0;
}
static void fit(Image &image, int w, int h)
{
    if (image.w <= 0 || image.h <= 0 || image.rgba.empty())
        return;
    const double k = std::min(static_cast<double>(image.w) / w, static_cast<double>(image.h) / h); // pixels of the picture for one of ours
    const double cut_w = w * k, cut_h = h * k, x0 = (image.w - cut_w) * 0.5, y0 = (image.h - cut_h) * 0.5;
    const double step = std::max(1.0, k); // a smaller picture stays as it is
    const int ow = std::max(1, static_cast<int>(std::lround(cut_w / step))), oh = std::max(1, static_cast<int>(std::lround(cut_h / step)));
    if (ow == image.w && oh == image.h)
        return;
    struct Share
    {
        int at, count;
        std::vector<float> part;
    };
    const auto shares = [](int out, double from, double size, int most)
    {
        std::vector<Share> all(static_cast<std::size_t>(out));
        for (int i = 0; i < out; ++i)
        {
            const double a = from + size * i / out, b = from + size * (i + 1) / out;
            Share &s = all[static_cast<std::size_t>(i)];
            s.at = std::clamp(static_cast<int>(a), 0, most - 1);
            s.count = std::clamp(static_cast<int>(std::ceil(b - 1e-6)) - s.at, 1, most - s.at);
            double sum = 0.0;
            for (int j = 0; j < s.count; ++j)
            {
                const double part = std::max(0.0, std::min(b, s.at + j + 1.0) - std::max(a, static_cast<double>(s.at + j)));
                s.part.push_back(static_cast<float>(part)), sum += part;
            }
            for (float &p : s.part)
                p = sum > 0.0 ? static_cast<float>(p / sum) : 1.0f / static_cast<float>(s.count);
        }
        return all;
    };
    const std::vector<Share> across = shares(ow, x0, cut_w, image.w), down = shares(oh, y0, cut_h, image.h);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(ow) * static_cast<std::size_t>(oh) * 4);
    std::vector<float> row(static_cast<std::size_t>(ow) * 4);
    for (int y = 0; y < oh; ++y)
    {
        std::fill(row.begin(), row.end(), 0.0f);
        const Share &v = down[static_cast<std::size_t>(y)];
        for (int j = 0; j < v.count; ++j)
        {
            const std::uint8_t *const in = image.rgba.data() + static_cast<std::size_t>(v.at + j) * static_cast<std::size_t>(image.w) * 4;
            for (int x = 0; x < ow; ++x)
            {
                const Share &u = across[static_cast<std::size_t>(x)];
                float c[4] = {};
                for (int i = 0; i < u.count; ++i)
                {
                    const std::uint8_t *const p = in + static_cast<std::size_t>(u.at + i) * 4;
                    const float a = u.part[static_cast<std::size_t>(i)] * static_cast<float>(p[3]);
                    c[0] += a * static_cast<float>(p[0]), c[1] += a * static_cast<float>(p[1]), c[2] += a * static_cast<float>(p[2]), c[3] += a;
                }
                for (int i = 0; i < 4; ++i)
                    row[static_cast<std::size_t>(x) * 4 + static_cast<std::size_t>(i)] += v.part[static_cast<std::size_t>(j)] * c[i];
            }
        }
        std::uint8_t *to = out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(ow) * 4;
        for (int x = 0; x < ow; ++x, to += 4)
        {
            const float *const c = &row[static_cast<std::size_t>(x) * 4], a = c[3];
            for (int i = 0; i < 3; ++i)
                to[i] = a > 0.0f ? static_cast<std::uint8_t>(std::min(255.0f, c[i] / a + 0.5f)) : 0;
            to[3] = static_cast<std::uint8_t>(std::min(255.0f, a + 0.5f));
        }
    }
    image.rgba = std::move(out), image.w = ow, image.h = oh;
}

static void shade_room(Image &image)
{
    const auto dark = [](std::uint8_t *p, float a)
    {
        for (int i = 0; i < 3; ++i)
            p[i] = static_cast<std::uint8_t>(static_cast<float>(p[i]) * (1.0f - a) + static_cast<float>(kRoomShade >> (16 - 8 * i) & 255) * a + 0.5f);
    };
    for (int y = 0; y < image.h; ++y)
        for (int x = 0; x < image.w; ++x)
        {
            std::uint8_t *const p = image.rgba.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.w) + static_cast<std::size_t>(x)) * 4;
            const float across = (static_cast<float>(x) + 0.5f) / (static_cast<float>(image.w) * kRoomLeft), down = 2.0f * (static_cast<float>(y) + 0.5f) / static_cast<float>(image.h) - 1.0f;
            if (across < 1.0f)
                dark(p, kRoomLeftDark * (1.0f - across));
            if (down > 0.0f)
                dark(p, kRoomLowDark * down);
        }
}

void shape_picture(Image &image)
{
    int w = 0, h = 0;
    if (std::string from; !fit_of(image.url, w, h, from))
        return;
    fit(image, w, h);
    if (image.url.ends_with("&room"))
        shade_room(image);
}

static std::string url_encode(const std::string &url)
{
    std::string out;
    for (const unsigned char c : url)
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
            out += static_cast<char>(c);
        else
        {
            char hex[4];
            std::snprintf(hex, sizeof hex, "%%%02X", c);
            out += hex;
        }
    return out;
}

std::string Client::fetch(const std::string &url) const
{
    const Reply reply = http(port_, "GET", "/api/image?url=" + url_encode(url), {}, kReplyMax, 20000);
    return reply.status == 200 ? reply.body : std::string();
}

int Client::clip(const std::string &url) const { return open("/api/clip?url=" + url_encode(url)); }

int Client::open(const std::string &path) const
{
    Reply reply;
    const int fd = ask(port_, "GET", path, {}, 8000, reply);
    std::string head;
    char c;
    while (fd >= 0 && head.size() < 4096 && recv(fd, &c, 1, 0) == 1)
        if (head += c; head.ends_with("\r\n\r\n"))
        {
            if (head.starts_with("HTTP/1.1 200 "))
                return fd;
            break;
        }
    if (fd >= 0)
        close(fd);
    return -1;
}

// Everything queued, newest asks first (what is on screen now).
void Client::fetch_images()
{
    for (;;)
    {
        Image image;
        Reply reply;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto at = std::find_if(image_queue_.rbegin(), image_queue_.rend(), [&](const std::string &url) { return ready_ || kept_pictures_.count(url.substr(0, url.rfind("#fit="))); });
            if (at == image_queue_.rend())
                return;
            image.url = *at;
            image_queue_.erase(std::next(at).base());
            if (const auto kept = kept_pictures_.find(image.url.substr(0, image.url.rfind("#fit="))); kept != kept_pictures_.end())
                reply.status = 200, reply.body = kept->second;
        }
        int w = 0, h = 0;
        std::string from;
        fit_of(image.url, w, h, from);
        if (reply.status != 200)
            reply = http(port_, "GET", "/api/image?url=" + url_encode(from));
        const std::string log_url = image.url.substr(0, image.url.find_first_of("?#"));
        const bool lottie = image.url.find("/stickers/") != std::string::npos && image.url.find(".json") != std::string::npos;
        const bool gif = image.url.find("/stickers/") != std::string::npos && image.url.find(".gif") != std::string::npos;
        if (reply.status == 200 && (lottie || gif))
        {
            // A sticker: its frames, as one sheet.
            FrameSheet frames;
            const bool still = image.url.find("?still") != std::string::npos; // a picker preview: one small frame
            const std::int64_t started = now_ms();
            if (lottie ? render_lottie(reply.body, still ? 96 : kStickerPixels, frames, still ? 1 : 48)
                       : decode_gif(reply.body, frames))
            {
                hui::sys::log("[CLIENT] sticker %s: %d frames in %lld ms", log_url.c_str(), frames.frames,
                              static_cast<long long>(now_ms() - started));
                image.w = frames.w, image.h = frames.h;
                image.frames = frames.frames, image.columns = frames.columns, image.fps = frames.fps;
                image.rgba = std::move(frames.rgba);
            }
        }
        else if (reply.status == 200)
        {
            if (const std::unique_ptr<Movie> movie = Movie::open(reply.body, kMovieSide); movie != nullptr && movie->next(image.rgba) > 0)
                image.w = movie->width(), image.h = movie->height(), image.movie = std::move(reply.body);
            else
            {
                image.rgba.clear(), decode_picture(reply.body, image);
                shape_picture(image);
                // Asked for a moving one and got a still: a GIF as it is, only smaller.
                static const std::string webp = "format=webp&", asked = "&animated=true";
                const std::size_t a = image.url.find(webp), b = image.url.find(asked);
                if (log_url.ends_with(".gif") && a != std::string::npos && b != std::string::npos)
                {
                    const Reply whole = http(port_, "GET", "/api/image?url=" + url_encode(std::string(image.url).erase(b, asked.size()).erase(a, webp.size())));
                    std::vector<std::uint8_t> rgba;
                    if (const std::unique_ptr<Movie> gif = whole.status == 200 ? Movie::open(whole.body, kMovieSide) : nullptr; gif != nullptr && gif->next(rgba) > 0)
                        image.rgba = std::move(rgba), image.w = gif->width(), image.h = gif->height(), image.movie = whole.body;
                }
            }
        }
        if (image.rgba.empty()) // its stand-in shows until the app asks again (10 s on): say why
            hui::sys::log("[CLIENT] image failed (%d, %zu bytes): %s", reply.status, reply.body.size(),
                          log_url.c_str());
        std::lock_guard<std::mutex> lock(mutex_);
        images_.push_back(std::move(image));
    }
}

void Client::run_images()
{
    hui::ThreadUse use("pictures");
    while (!stop_)
    {
        guarded("images", [&] { fetch_images(); });
        use.note();
        images_wake_.wait(60000); // want_image and the first connection wake it
    }
}

void Client::run()
{
    hui::sys::log("[CLIENT] start, core on 127.0.0.1:%d", port_);
    std::int64_t last_state = 0;
    hui::ThreadUse use("account");
    while (!stop_)
    {
        use.note();
        std::int64_t next = 1000;
        guarded("client", [&] {
            // Runs poll when it is due, and leaves in next how long until the first one is.
            const auto every = [&](std::int64_t ms, auto &last, auto &&poll) {
                if (monotonic_ms() - last >= ms)
                    poll();
                next = std::min(next, last + ms - monotonic_ms());
            };
            // Quick until the account is there, for what follows on the screen.
            every(ready_ ? 1000 : core_connection_.has_state() ? 50 : 200, last_state, [&] {
                poll_state();
                last_state = monotonic_ms();
            });
            for (;;)
            {
                Request request;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    const auto at = std::find_if(queue_.begin(), queue_.end(), [&](const Request &r) { return !waits(r); });
                    if (at == queue_.end())
                        break;
                    request = *at;
                    queue_.erase(at);
                }
                handle(request);
                handled_ms_ = monotonic_ms();
                std::fill(request.secret.begin(), request.secret.end(), '\0');
            }
            if (std::exchange(forget_, false) && memory_.save)
                home_.clear(), home_ms_ = 0, memory_.save({});
            // Kept soon after the start, when the app leaves the screen, and now and then.
            const bool left = std::exchange(was_front_, g_front.load()) && !g_front;
            if (ready_ && !home_.empty() && (left || monotonic_ms() >= remember_ms_))
            {
                remember_ms_ = monotonic_ms() + 600000;
                remember();
            }
            if (ready_) // unchanged, a 304 makes it cheap
                every(chat_dirty_ ? std::clamp<std::int64_t>(8 * chat_cost_ms_, 150, 1000) : chat_behind_ ? std::clamp<std::int64_t>(8 * chat_cost_ms_, 500, 3000) : 15000,
                      last_chat_ms_, [&] { poll_chat(); });
            // Quick while connected (the core's speaking window is ~300 ms, so rings follow it),
            // quicker while joining, slower otherwise.
            const std::string &bt = snapshot_.bt.state; // a search or a connect shows soon
            const std::string &ov = snapshot_.overlay_state;
            const std::int64_t voice_every = snapshot_.voice.state == VoiceState::connected ? 100
                                             : snapshot_.voice.active()                     ? 50
                                             : bt == "scanning" || bt == "connecting" ||
                                                       snapshot_.overlay_pick.result == "pending" ||
                                                       ov == "starting" || ov == "reloading"
                                                 ? 1000
                                                 : 4000;
            if (core_connection_.has_state())
                every(voice_every, last_voice_ms_, [&] { poll_voice(); });
#ifdef DCORD_PS4
            if (core_connection_.has_state()) // at the sign-in too: an old background program may never open the account
                every(uploading_ ? 200 : 1000, last_uploads_ms_, [&] { poll_uploads(); });
            if (system_wanted_ && core_connection_.has_state())
                every(1000, last_system_ms_, [&] { poll_system(); });
            if (ready_ && !members_wanted_.guild_id.empty())
                every(members_version_ < 3 ? 150 : 700, last_members_ms_, [&] { poll_members(); });
#endif
        });
        wake_.wait(next);
    }
}

void Client::poll_state()
{
    if (g_core_startup.pending())
        return;
    // Client::start runs after main has finished its audio setup. The earlier
    // ensure_core probe must not release the core's deferred TV unmute.
    const Reply reply = g_poller.get(port_, "/api/state?audio_ready=1");
    const json state = json::parse(reply.body, nullptr, false);
    const bool quitting = state.is_object() && flag(state, "quitting", false);
    using CoreReply = CoreConnection::Reply;
    const CoreReply kind = core_reply(reply, state);
    if (static bool said; !said && reply.status > 0)
        said = true, hui::sys::log("[CLIENT] the core's first answer: %d, %s", reply.status, text(state, "state").c_str());
    const auto decision = core_connection_.observe(kind, monotonic_ms());
    if (kind == CoreReply::responding && !core_connection_.quitting())
    {
        hui::sys::log("[CLIENT] /api/state answered %d", reply.status);
        return;
    }
    // A first connection needs no failure backoff. An established core keeps the
    // three-poll grace period. Neither path launches until connect is refused.
    if (decision.launch)
        start_core();
    std::unique_lock<std::mutex> lock(mutex_);
    if (reply.same && decision.accept_state && ready_ && !signing_out_ && snapshot_.connection == Connection::ready)
        return;
    if (!decision.accept_state)
    {
        if (!quitting && decision.reconnecting && core_connection_.failures() < 3 &&
            snapshot_.connection != Connection::starting)
            return;
        // No usable state yet means startup. A core this app replaced (or is retrying
        // to replace), or the sign-out, going away is also no drop.
        const bool updating = (replaced_core_ || replacing_core_) && monotonic_ms() - replaced_ms_ < 60000;
        snapshot_.connection = decision.reconnecting && !signing_out_ && !updating ? Connection::reconnecting
                                                                                      : Connection::starting;
        snapshot_.waiting_title = signing_out_ ? "Signing out…" : updating ? "Updating…" : "";
        snapshot_.status_message = signing_out_ ? "Back to the QR code in a moment."
                                   : updating    ? "Starting the new Dcord core."
                                   : been_ready_ ? "Restarting the Dcord core."
                                                 : "Starting the Dcord core...";
        ready_ = false;
        publish();
        return;
    }
    snapshot_.reinstall_needed = flag(state, "reinstall_needed", false);
    // A missing object is an older core (no update UI). Dev builds never look for an update
    // themselves; the launch check shows only an offer, never a failure.
    Update update;
    if (state.contains("update") && state["update"].is_object())
    {
        const json &u = state["update"];
        update.state = text(u, "state");
        update.version = text(u, "version");
        update.installed = text(u, "installed");
        update.notes = text(u, "notes");
        update.error = text(u, "error");
        update.check_error = text(u, "check_error");
        update.previous = text(u, "previous");
        update.done = clamp_num<std::int64_t>(num(u, "done", 0.0), 0);
        update.total = clamp_num<std::int64_t>(num(u, "total", 0.0), 0);
    }
    if (update.state != "available")
        start_error_.clear();
    else if (update.error.empty())
        update.error = start_error_; // the last Update press was refused
    if (!(update == snapshot_.update))
    {
        snapshot_.update = update;
        publish();
    }
    const std::string &mine = expected_version();
    const int api = clamp_num(num(state, "api_version", 0.0), 0);
    const bool api_ok = api >= kApiVersionMin && api <= kApiVersionMax;
    if (api_ok)
        g_core_launcher.note_core_answered();
    if (api_ok && !update.state.empty() && !update_checked_)
    {
        update_checked_ = true;
        if (!mine.empty() && mine.find("-dev") == std::string::npos)
        {
            Request check;
            check.kind = Request::Kind::update_check;
            queue_.push_back(check); // under the lock; the client thread sends it this round
        }
    }
    // The core outlives the app, so after an update the old one is still running: stop it,
    // and the bundled one starts once it is gone. Not in the middle of a call unless the old
    // core cannot serve this app at all; latch only once a quit is accepted.
    const std::string theirs = text(state, "version");
    // An attempted upload is not proof that its core started. Confirm only a usable,
    // compatible state after a complete fallback send; HTTP errors cannot bless it.
    const bool failed_candidate = !api_ok && g_core_launcher.unconfirmed_candidate;
    const bool keep_fallback = g_core_launcher.observe_state(api_ok, theirs, mine);
    // The old one on its way out (Go Live gives the controller back first: up to 30 s).
    if (!failed_candidate && !keep_fallback && replaced_core_ && theirs == replaced_version_ &&
        monotonic_ms() - replaced_ms_ < 60000)
    {
        core_connection_.restart();
        snapshot_.connection = Connection::starting;
        snapshot_.waiting_title = "Updating…";
        snapshot_.status_message = "Starting the new Dcord core.";
        ready_ = false;
        publish();
        return;
    }
    // A failed launched candidate must release the port even after the original
    // replacement was accepted, including candidates reporting the same version.
    const bool other_core = failed_candidate ||
                            (!replaced_core_ && !keep_fallback && !mine.empty() && theirs != mine);
    if (replacing_core_ && replacement_candidate_ != theirs)
        replacing_core_ = false;
    if (replacing_core_ && monotonic_ms() - replaced_ms_ >= 60000)
        replacement_abandoned_ = true;
    if (other_core && !replacement_abandoned_ && api_ok && !voice_known_)
    {
        // Whether a call keeps the old core is not known yet: wait for /api/voice rather than
        // show Home on the old core and pull it away a second later.
        snapshot_.connection = Connection::starting;
        snapshot_.waiting_title = "Updating…";
        snapshot_.status_message = "Starting the new Dcord core.";
        publish();
        return;
    }
    if (other_core && !replacement_abandoned_ && (!api_ok || !snapshot_.voice.active()))
    {
        const std::int64_t now = monotonic_ms();
        if (!replacing_core_)
        {
            replacing_core_ = true;
            replacement_candidate_ = theirs;
            replaced_ms_ = now;
            replacement_retry_ms_ = now;
            core_connection_.restart(); // enter startup once; retries must not renew fast polling
        }
        snapshot_.connection = Connection::starting;
        snapshot_.waiting_title = "Updating…";
        snapshot_.status_message = "Starting the new Dcord core.";
        ready_ = false;
        publish();
        if (now < replacement_retry_ms_)
            return;
        replacement_retry_ms_ = now + 2000;
        lock.unlock();
        hui::sys::log("[CLIENT] the running core is %s, this app bundles %s: replacing it",
                      theirs.empty() ? "an older one" : theirs.c_str(), mine.c_str());
        const Reply quit = http(port_, "POST", "/api/quit");
        if (quit.status == 200 || quit.status == 202)
        {
            g_core_launcher.unconfirmed_candidate = false;
            replaced_core_ = true;
            replacing_core_ = false;
            replaced_version_ = theirs;
        }
        else
        {
            replacement_abandoned_ = quit.status == 401 || quit.status == 403 || quit.status == 404 ||
                                     monotonic_ms() - replaced_ms_ >= 60000;
            hui::sys::log("[CLIENT] /api/quit answered %d", quit.status);
            if (replacement_abandoned_)
                lock.lock();
        }
        if (!replacement_abandoned_)
            return;
        // A refused or expired replacement falls through to normal API handling.
    }
    // A call pauses retries, not the deadline for this candidate.
    if (!other_core || replacement_abandoned_)
        replacing_core_ = false;
    if (!api_ok)
    {
        snapshot_.waiting_title.clear();
        snapshot_.remembered = false;
        snapshot_.connection = Connection::starting;
        snapshot_.status_message = "This app needs core API " + std::to_string(kApiVersionMin) + "-" +
                                   std::to_string(kApiVersionMax) + ", the running core has " +
                                   std::to_string(api) + ". Update both to the same release.";
        ready_ = false;
        publish();
        return;
    }
    const std::string s = text(state, "state");
    const Connection before = snapshot_.connection;
    // Unlike transient login states, this survives a suspended UI or a whole
    // account round-trip back to the same Discord user between state polls.
    const bool has_session = state.contains("session") && state["session"].is_number_unsigned();
    const std::uint64_t session = has_session ? state["session"].get<std::uint64_t>() : 0;
    const bool signing_in = s == "login" || s == "scanned" || s == "browser";
    // The first core of this start: what was remembered is this account's, unless it is signed out.
    const bool recalled = snapshot_.remembered && !core_session_known_ && !signing_in;
    const bool session_changed = has_session && (!core_session_known_ || session != core_session_) && !recalled;
    if (has_session)
    {
        core_session_ = session;
        core_session_known_ = true;
    }
    // Signed in before, signing in now: another console user's turn, or signed out. The
    // last account's servers, chats and DMs go.
    if (signing_in)
        forget_ = true;
    if (session_changed || (snapshot_.remembered && signing_in) || (before == Connection::ready && (signing_in || s == "starting")) ||
        (before == Connection::reconnecting && signing_in))
    {
        snapshot_ = Snapshot{};
        members_wanted_ = Request{};
        events_next_ = -1;
        banner_freshness_.reset();
        chat_version_ = -1;
        prefetched_ = false;
        last_chat_ms_ = last_mentions_ms_ = 0;
        last_voice_ms_ = 0;
        been_ready_ = false;
        open_ = Request{};
        ++account_;
        // Requests queued under the previous account must not run as the next one.
        std::erase_if(queue_, [](const Request &r) { return account_owned(r.kind); });
        for (Lane &lane : lanes_)
            std::erase_if(lane.queue, [](const Request &r) { return account_owned(r.kind); });
    }
    snapshot_.reinstall_needed = flag(state, "reinstall_needed", false);
    if (s == "stopped") // Discord ended the session for good: say why, not a spinner
    {
        snapshot_.remembered = false;
        snapshot_.connection = Connection::starting;
        snapshot_.status_message = text(state, "note").empty() ? "Discord closed the session. Quit and start the app again."
                                                                : text(state, "note");
        ready_ = false;
        publish();
        return;
    }
    if (signing_out_ && s != "login" && s != "scanned" && s != "browser")
    {
        // The old core still ending its calls; the new one not at the QR yet.
        snapshot_.connection = Connection::starting;
        snapshot_.waiting_title = "Signing out…";
        snapshot_.status_message = "Back to the QR code in a moment.";
        publish();
        return;
    }
    signing_out_ = false;
    snapshot_.waiting_title.clear();
    if (s == "ready")
        snapshot_.connection = Connection::ready;
    else if (s == "login" || s == "scanned" || s == "browser")
        snapshot_.connection = Connection::signing_in;
    else if (been_ready_ && (s == "connecting" || s == "starting"))
        snapshot_.connection = Connection::reconnecting; // after the launch: every drop looks the same
    else if (s == "connecting" && before == Connection::ready)
        snapshot_.connection = Connection::reconnecting;
    else
        snapshot_.connection = Connection::connecting;
    // Account transitions above can replace the entire snapshot.
    snapshot_.reinstall_needed = flag(state, "reinstall_needed", false);
    snapshot_.login_scanned = s == "scanned";
    snapshot_.login_browser = s == "browser";
    if (s == "browser" || s == "ready") browser_error_.clear();
    snapshot_.login_qr = text(state, "qr");
    key_error_ = text(state, "key_error");
    const bool has_key = !hui::ps5::core_key().empty();
    snapshot_.login_key_problem = s == "login" && snapshot_.login_qr.empty() &&
                                  (!has_key || !key_error_.empty());
    // A key error is stale once the key works (a QR arrived); other login errors stay.
    if (!snapshot_.login_qr.empty() && has_key && key_error_.empty() &&
        (browser_error_.rfind("No core key", 0) == 0 || browser_error_.find("core rejected app key") != std::string::npos))
        browser_error_.clear();
    std::string login_note = browser_error_.empty() ? text(state, "note") : browser_error_;
    if (snapshot_.login_key_problem)
        login_note = !has_key ? login_failure(false, key_error_, 200, "")
                              : "Core key: " + short_key_error(key_error_);
    if (login_note != snapshot_.login_note && (snapshot_.login_key_problem || !browser_error_.empty()))
        hui::sys::log("[CLIENT] login: %s", login_note.c_str());
    snapshot_.login_note = std::move(login_note);
    snapshot_.login_qr_size = clamp_num(num(state, "qr_size", 0.0), 0);
    snapshot_.status_message.clear();
    snapshot_.reconnect_attempt = clamp_num(num(state, "attempt", 0.0), 0);
    if (snapshot_.connection == Connection::ready)
    {
        if (!been_ready_)
            last_chat_ms_ = last_mentions_ms_ = 0; // first ready for this account
        been_ready_ = true;
    }
    else if (snapshot_.remembered && snapshot_.reconnect_attempt > 0 && !signing_in)
        snapshot_.connection = Connection::reconnecting; // Discord does not answer: over the remembered Home
    const bool was_ready = ready_;
    ready_ = snapshot_.connection == Connection::ready;
    if (ready_ && !was_ready)
    {
        for (Lane &lane : lanes_)
            lane.wake.set(); // what waited for the connection
        remember_ms_ = monotonic_ms() + 8000;
        chat_version_ = -1;
        last_chat_ms_ = 0; // the tree at once, then the events and pictures
        events_wake_.set();
        images_wake_.set();
    }
    publish();
}

void refresh_mentions(Snapshot &s);

void Client::poll_chat()
{
    chat_dirty_ = chat_behind_ = false; // before asking: an event during the request asks again
    const std::int64_t asked = monotonic_ms();
    const bool all = asked >= whole_ms_; // all the same: against whatever an event might not have said
    const long long held = all ? -1 : chat_version_.load();
    const Reply reply = http(port_, "GET", held >= 0 ? "/api/chat?v=" + std::to_string(held) : "/api/chat", {},
                             kChatMax);
    last_chat_ms_ = monotonic_ms();
    if (reply.status != 200) // 304: what the snapshot holds is current
        return;
    json tree = json::parse(reply.body, nullptr, false);
    if (tree.is_discarded() || !tree.is_object())
        return;
    // Built outside the lock (the UI thread takes snapshots under it), from a
    // copy that is cheap because message lists are shared. Only this thread
    // changes the account part; submit() may add pending messages meanwhile.
    Snapshot next;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Another account than the one on screen (a console user switch the state polls
        // missed while the core was away): nothing of the last one may stay.
        const std::string me = tree.contains("me") ? text(tree["me"], "id") : std::string();
        if (!snapshot_.me.id.empty() && me != snapshot_.me.id)
        {
            Snapshot fresh;
            fresh.connection = snapshot_.connection;
            fresh.reinstall_needed = snapshot_.reinstall_needed;
            snapshot_ = std::move(fresh);
            prefetched_ = false;
            events_next_ = -1;
            banner_freshness_.reset();
            last_voice_ms_ = 0;
            open_ = Request{};
            ++account_;
        }
        next = snapshot_;
        chat_version_ = clamp_num<long long>(num(tree, "version", -1.0), -1);
        if (events_next_ < 0) // from here on, so that nothing between this and the first question for events is lost
            events_next_ = clamp_num<long>(num(tree, "next", -1.0), -1);
    }
    whole_ms_ = asked + 600000;
    ++whole_reads_;
    apply_tree(next, tree);
    next.remembered = false;
    if (memory_.save && monotonic_ms() >= home_ms_) // at most once a minute
    {
        home_ms_ = monotonic_ms() + 60000;
        lighten(tree, next);
        home_ = tree.dump(-1, ' ', false, json::error_handler_t::replace);
        home_pictures_ = pictures_of_home(next);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    kept_pictures_.clear();
    // What the events thread changed meanwhile is newer than the copy: carry it over.
    next.messages = std::move(snapshot_.messages);
    next.notices = std::move(snapshot_.notices);
    next.history_start = std::move(snapshot_.history_start);
    next.load_failed = std::move(snapshot_.load_failed);
    // And what the request lanes did.
    next.no_access = std::move(snapshot_.no_access);
    next.sticker_packs = std::move(snapshot_.sticker_packs);
    next.dm_by_user.insert(snapshot_.dm_by_user.begin(), snapshot_.dm_by_user.end());
    next.mentions = std::move(snapshot_.mentions);
    refresh_mentions(next);
    snapshot_ = std::move(next);
    chat_cost_ms_ = monotonic_ms() - asked;
    for (auto &[channel, list] : snapshot_.messages) // sends that never heard back
        if (std::any_of(list->begin(), list->end(),
                        [](const Message &m) { return m.pending && m.progress < 0.0f && now_ms() - m.time_ms > 60000; }))
            for (Message &m : edit_messages(snapshot_, channel))
                if (m.pending && m.progress < 0.0f && now_ms() - m.time_ms > 60000)
                    m.pending = false, m.failed = true;
    if (!prefetched_)
    {
        // Warm the conversations people open first, so they show at once.
        prefetched_ = true;
        int queued = 0;
        for (const Conversation &c : snapshot_.recent)
            if (queued < 6 && !snapshot_.messages.count(c.channel_id))
            {
                Request r;
                r.kind = Request::Kind::prefetch;
                r.account = account_;
                r.channel_id = c.channel_id;
                enqueue(r);
                ++queued;
            }
    }
    publish();
}

// GET /api/voice. Keep the last observation until the core answers successfully.
void Client::poll_voice()
{
    const Reply reply = g_poller.get(port_, "/api/voice");
    last_voice_ms_ = monotonic_ms();
    // The same is applied again only after a request: the screen may show what the core then refused.
    if (reply.status != 200 ||
        (reply.same && voice_applied_ms_ != 0 && (last_voice_ms_ - voice_applied_ms_ < 1000 || last_voice_ms_ - handled_ms_ > 5000)))
        return;
    voice_applied_ms_ = last_voice_ms_;
    const json v = json::parse(reply.body, nullptr, false);
    if (!v.is_object() || !v.contains("state") || !v["state"].is_string())
        return;
    std::lock_guard<std::mutex> lock(mutex_);
    voice_known_ = true;
    Voice &voice = snapshot_.voice;
    voice = Voice{};
    if (v.is_object())
    {
        voice.state = voice_state_of(text(v, "state"));
        voice.channel_id = text(v, "channel");
        voice.guild_id = text(v, "guild");
        voice.muted = flag(v, "mute", false);
        voice.system_mute = flag(v, "system_mute", false);
        voice.deafened = flag(v, "deaf", false);
        voice.ping_ms = clamp_num(num(v, "ping_ms", 0.0), 0);
        voice.secure = flag(v, "secure", false);
        voice.since_ms = clamp_num<std::int64_t>(num(v, "since_ms", 0.0), 0);
        voice.error = text(v, "error");
        voice.controller = text(v, "controller");
        voice.controller_available = flag(v, "controller_available", false);
        voice.output_tv = text(v, "output") != "controller";
        voice.effective_owner = text(v, "effective_owner");
        AudioRoute *routes[] = {&voice.speaker, &voice.microphone};
        const char *route_names[] = {"speaker", "microphone"};
        for (int i = 0; i < 2; ++i)
            if (v.contains(route_names[i]) && v[route_names[i]].is_object())
            {
                const json &route = v[route_names[i]];
                routes[i]->choice = clamp_num(num(route, "choice", 0.0), 0, 0, 4);
                routes[i]->effective = text(route, "effective");
                routes[i]->fallback = flag(route, "fallback", false);
            }
        if (v.contains("usb_devices") && v["usb_devices"].is_array())
            for (const json &d : v["usb_devices"])
                if (d.is_object())
                    voice.usb_devices.push_back({clamp_num(num(d, "vid", 0.0), 0, 0, 65535),
                                                 clamp_num(num(d, "pid", 0.0), 0, 0, 65535),
                                                 text(d, "name"), flag(d, "play", false), flag(d, "record", false),
                                                 flag(d, "ps5", false), flag(d, "active", false), text(d, "reason"),
                                                 flag(d, "active_out", false), flag(d, "active_in", false)});
        if (v.contains("broadcast") && v["broadcast"].is_object())
        {
            voice.broadcast = text(v["broadcast"], "state");
            voice.broadcast_error = text(v["broadcast"], "error");
            voice.broadcast_note = text(v["broadcast"], "note");
            voice.broadcast_lines = clamp_num(num(v["broadcast"], "lines", 0.0), 0, 0, 4320);
            voice.broadcast_fps = clamp_num(num(v["broadcast"], "fps", 0.0), 0, 0, 240);
            voice.broadcast_kbps = clamp_num(num(v["broadcast"], "kbps", 0.0), 0, 0, 1000000);
            voice.broadcast_sound = clamp_num(num(v["broadcast"], "sound", 0.0), 0, 0, 3);
            voice.viewers = clamp_num(num(v["broadcast"], "viewers", 0.0), 0, 0, 1000000);
            voice.replug = text(v["broadcast"], "controller");
            voice.backend = text(v["broadcast"], "backend");
            voice.paired = flag(v["broadcast"], "paired", false);
            voice.pair_state = text(v["broadcast"], "pair_state");
            voice.pair_error = text(v["broadcast"], "pair_error");
            voice.pair_console = text(v["broadcast"], "pair_console");
            voice.pair_user = text(v["broadcast"], "pair_user");
            voice.pair_since = clamp_num<std::int64_t>(num(v["broadcast"], "pair_since", 0.0), 0);
            voice.rp_use = text(v["broadcast"], "use");
            if (v["broadcast"].contains("users") && v["broadcast"]["users"].is_array())
                for (const json &u : v["broadcast"]["users"])
                    if (u.is_object())
                        voice.rp_users.push_back({text(u, "id"), text(u, "name"), flag(u, "account", false),
                                                  flag(u, "paired", false), flag(u, "on_screen", false),
                                                  text(u, "console"),
                                                  clamp_num<std::int64_t>(num(u, "since", 0.0), 0)});
        }
        snapshot_.volumes.clear();
        if (v.contains("volumes") && v["volumes"].is_object())
            for (const auto &[id, percent] : v["volumes"].items())
                if (percent.is_number())
                    snapshot_.volumes[id] = clamp_num(percent.get<double>(), 100, 0, 200);
        if (v.contains("report") && v["report"].is_object())
        {
            const json &r = v["report"];
            snapshot_.report = {flag(r, "available", false), text(r, "state"), clamp_num<std::int64_t>(num(r, "at", 0.0), 0), clamp_num(num(r, "kb", 0.0), 0, 0, 1000000)};
        }
        if (v.contains("prefs") && v["prefs"].is_object())
        {
            const json &p = v["prefs"];
            Prefs &prefs = snapshot_.prefs;
            prefs.golive_quality = clamp_num(num(p, "golive_quality", 0.0), 0, 0, 3);
            prefs.golive_method = clamp_num(num(p, "golive_method", 0.0), 0, 0, 1);
            prefs.golive_bitrate = clamp_num(num(p, "golive_bitrate", 0.0), 0, 0, 19);
            prefs.golive_size = clamp_num(num(p, "golive_size", 0.0), 0, 0, 3);
            prefs.golive_fps = clamp_num(num(p, "golive_fps", 0.0), 0, 0, 2);
            prefs.golive_sound = num(p, "golive_sound", 1.0) != 0.0;
            prefs.mic_gain = clamp_num(num(p, "mic_gain", 5.0), 5, 0, 10);
            prefs.mic_sensitivity = clamp_num(num(p, "mic_sensitivity", 5.0), 5, 0, 10);
            prefs.call_volume = clamp_num(num(p, "call_volume", 5.0), 5, 0, 10);
            prefs.headset_volume = clamp_num(num(p, "headset_volume", 10.0), 10, 0, 10);
            prefs.call_game_audio = clamp_num(num(p, "call_game_audio", 1.0), 1, 0, 2);
            prefs.controller_audio = num(p, "controller_audio", 0.0) != 0.0;
            prefs.mute_tv = num(p, "mute_tv", 1.0) != 0.0;
            prefs.speaker = clamp_num(num(p, "speaker", 0.0), 0, 0, 4);
            prefs.microphone = clamp_num(num(p, "microphone", 0.0), 0, 0, 4);
            prefs.usb_headset = clamp_num(num(p, "usb_headset", 0.0), 0, 0, 3);
            prefs.usb_headset_vid = clamp_num(num(p, "usb_headset_vid", 0.0), 0, 0, 65535);
            prefs.usb_headset_pid = clamp_num(num(p, "usb_headset_pid", 0.0), 0, 0, 65535);
            prefs.usb_out_vid = clamp_num(num(p, "usb_out_vid", 0.0), 0, 0, 65535);
            prefs.usb_out_pid = clamp_num(num(p, "usb_out_pid", 0.0), 0, 0, 65535);
            prefs.usb_in_vid = clamp_num(num(p, "usb_in_vid", 0.0), 0, 0, 65535);
            prefs.usb_in_pid = clamp_num(num(p, "usb_in_pid", 0.0), 0, 0, 65535);
            prefs.notify_dm = num(p, "notify_dm", 1.0) != 0.0;
            prefs.notify_server = clamp_num(num(p, "notify_server", 1.0), 1, 0, 2);
            prefs.notify_voice = num(p, "notify_voice", 1.0) != 0.0;
            prefs.notify_stream = num(p, "notify_stream", 1.0) != 0.0;
            prefs.mute_combo = clamp_num(num(p, "mute_combo", 0.0), 0, 0, 0x1fffff);
            prefs.deafen_combo = clamp_num(num(p, "deafen_combo", 0.0), 0, 0, 0x1fffff);
            prefs.combo_hold = clamp_num(num(p, "combo_hold", 3.0), 3, 0, 12);
            prefs.share_shots = num(p, "share_shots", 1.0) != 0.0;
            prefs.notify_system = num(p, "notify_system", 1.0) != 0.0;
            prefs.notify_live = num(p, "notify_live", 0.0) != 0.0;
            prefs.quiet_hours = clamp_num(num(p, "quiet_hours", 0.0), 0, 0, 4);
            prefs.share_game = num(p, "share_game", 1.0) != 0.0;
            prefs.send_logs = num(p, "send_logs", 0.0) != 0.0;
            prefs.bt_handsfree = num(p, "bt_handsfree", 0.0) != 0.0;
            prefs.overlay = num(p, "overlay", 1.0) != 0.0;
            prefs.overlay_autoload = num(p, "overlay_autoload", 0.0) != 0.0;
            prefs.overlay_glance = clamp_num(num(p, "overlay_glance", 1.0), 1, 0, 2);
            prefs.overlay_pill_corner = clamp_num(num(p, "overlay_pill_corner", 1.0), 1, 0, 3);
            prefs.overlay_card_corner = clamp_num(num(p, "overlay_card_corner", 1.0), 1, 0, 3);
            prefs.overlay_pos = clamp_num(num(p, "overlay_pos", 0.0), 0, 0, 5);
            prefs.overlay_open = clamp_num(num(p, "overlay_open", 0.0), 0, 0, 1);
            prefs.overlay_combo = clamp_num(num(p, "overlay_combo", 0.0), 0, 0, 1048575); // 20 bits: Touchpad is 0x40000
            prefs.overlay_hold = clamp_num(num(p, "overlay_hold", 3.0), 3, 0, 12);
        }
        snapshot_.overlay_state =
            v.contains("overlay") && v["overlay"].is_object() ? text(v["overlay"], "state") : std::string();
        snapshot_.overlay_relay = false;
        snapshot_.overlay_pick = {};
        if (v.contains("overlay") && v["overlay"].is_object())
        {
            const json &overlay = v["overlay"];
            snapshot_.overlay_relay = flag(overlay, "relay", false);
            if (overlay.contains("pick") && overlay["pick"].is_object())
            {
                const json &pick = overlay["pick"];
                snapshot_.overlay_pick.seq = clamp_num<std::uint64_t>(num(pick, "seq", 0.0), 0);
                snapshot_.overlay_pick.dir = text(pick, "dir");
                snapshot_.overlay_pick.result = text(pick, "result");
            }
        }
        Bluetooth &bt = snapshot_.bt;
        bt = Bluetooth{};
        if (v.contains("bt") && v["bt"].is_object())
        {
            const json &b = v["bt"];
            bt.enabled = flag(b, "enabled", false);
            bt.on = flag(b, "on", false);
            bt.state = text(b, "state");
            bt.message = text(b, "message");
            bt.adapter = text(b, "adapter");
            if (b.contains("headset") && b["headset"].is_object())
            {
                const json &h = b["headset"];
                bt.name = text(h, "name");
                bt.addr = text(h, "addr");
                bt.route = text(h, "route");
                bt.mic = text(h, "mic");
                bt.airpods = flag(h, "airpods", false);
                bt.delay_ms = clamp_num(num(h, "headset_delay_ms", -1.0), -1);
            }
            if (b.contains("devices") && b["devices"].is_array())
                for (const json &d : b["devices"])
                    if (d.is_object())
                        bt.devices.push_back({text(d, "addr"), text(d, "name"), flag(d, "paired", false)});
        }
        if (v.contains("speaking") && v["speaking"].is_array())
            for (const json &id : v["speaking"])
                if (id.is_string())
                    voice.speaking.insert(id.get<std::string>());
    }
    resolve_voice(snapshot_);
    snapshot_.voice_seq = ++voice_seq_;
    publish();
}

void Client::run_events()
{
    hui::ThreadUse use("events");
    while (!stop_)
    {
        use.note();
        bool ok = false;
        guarded("events", [&] { ok = ready_ && chat_version_ >= 0 && poll_events(); }); // the account first: it says from which event on
        if (chat_dirty_ || chat_behind_ || last_chat_ms_ == 0)
            wake_.set();
        if (!ok)
            events_wake_.wait(250); // not signed in, or the core is away: try again shortly
    }
}

// One long poll: the core answers when an event lands, or after a few seconds.
bool Client::poll_events()
{
    const std::string wait = events_next_ < 0 ? "0" : "6"; // under the 8 s socket timeout
    const unsigned account = account_; // a batch asked for by the last account is not this one's
    const std::int64_t poll_started_ms = monotonic_ms();
    const Reply reply =
        http(port_, "GET", "/api/events?since=" + std::to_string(std::max(0L, events_next_.load())) + "&wait=" + wait +
                               "&tree=" + std::to_string(events_tree_));
    if (reply.status != 200)
        return false;
    const json e = json::parse(reply.body, nullptr, false);
    if (e.is_discarded())
        return true;
    if (const long tree = clamp_num<long>(num(e, "tree", -1.0), -1); tree != events_tree_)
    {
        events_tree_ = tree;
        chat_behind_ = true;
    }
    const std::int64_t mono_ms = monotonic_ms();
    std::lock_guard<std::mutex> lock(mutex_);
    if (account != account_) // the account was reset while this poll waited or parsed
        return true;
    // A buffered reply read after suspension cannot arm the next backlog batch.
    const bool continuous = banner_freshness_.begin_poll(mono_ms) &&
                            mono_ms - poll_started_ms < BannerFreshness::kFreshMs;
    if (mono_ms - poll_started_ms >= BannerFreshness::kFreshMs)
        banner_freshness_.have_poll = false;
    const long next = clamp_num<long>(num(e, "next", 0.0), 0);
    if (events_next_ < 0) // first contact: start from now, history comes from /api/messages
    {
        events_next_ = next;
        return true;
    }
    // Events were missed (the app sat suspended in a game past the core's ring), or a new
    // core counts from 0 again: every loaded history may lack messages. Load them afresh.
    if (flag(e, "gap", false) || next < events_next_)
    {
        events_next_ = next;
        hui::sys::log("[CLIENT] events missed: reloading the chats");
        chat_version_ = -1;
        snapshot_.messages.clear();
        snapshot_.history_start.clear();
        snapshot_.load_failed.clear();
        last_chat_ms_ = 0;
        if (!open_.channel_id.empty())
        {
            Request reload = open_; // no read receipt: the chat may no longer be on screen
            reload.kind = Request::Kind::prefetch;
            enqueue(reload);
        }
        publish();
        return true;
    }
    events_next_ = next;
    if (!e.contains("events") || e["events"].empty())
        return true;
    // Record the newest receive per channel before emitting any notices. A resume
    // batch updates ordering/history but cannot turn queued backlog into live banners.
    std::unordered_map<std::string, const json *> newest_receives;
    for (const json &ev : e["events"])
        if (text(ev, "t") == "MESSAGE_CREATE" && num(ev, "notify", 0.0) > 0 &&
            banner_freshness_.receive(text(ev, "channel_id"), text(ev, "id"), mono_ms))
            newest_receives[text(ev, "channel_id")] = &ev;
    for (const json &ev : e["events"])
    {
        const std::string type = text(ev, "t");
        const std::string channel = text(ev, "channel_id");
        if (type == "TYPING")
        {
            std::vector<Typing> &here = snapshot_.typing[channel];
            const std::string who = text(ev, "user_id");
            std::erase_if(here, [&](const Typing &t) { return t.user_id == who || t.until_ms < mono_ms; });
            here.push_back({who, text(ev, "name"), mono_ms + 10000});
            continue;
        }
        if (type == "CALL") // a DM call changed: its calls come with the tree
        {
            chat_dirty_ = true;
            continue;
        }
        if (type == "VOICE" || type == "PRESENCE" || type == "PERSON")
        {
            apply_change(snapshot_, ev);
            ++changes_;
            continue;
        }
        if (type == "VOICE_NEWS" || type == "FRIEND_NEWS") // someone joined, left or shared in our call; or a friend request
        {
            const bool call = type == "VOICE_NEWS";
            if (!call) // who is in the call comes with the next event
                chat_dirty_ = true;
            if (!g_front || !continuous || (call && !snapshot_.voice.active()))
                continue;
            Notice n;
            n.seq = ++notice_seq_;
            n.guild_id = text(ev, "guild_id");
            n.channel_id = channel;
            n.kind = (call ? 3 : 0) + clamp_num(num(ev, "kind", 1.0), 1);
            n.for_me = !call;
            n.quiet = flag(ev, "quiet", false);
            n.author = ev.contains("author") && ev["author"].is_object() ? user_from(ev["author"]) : User{};
            n.title = n.author.name.empty() ? "Someone" : n.author.name;
            n.place = call ? snapshot_.voice.room_name : "Friends";
            n.text = text(ev, "text");
            snapshot_.notices.push_back(std::move(n));
            if (snapshot_.notices.size() > 8)
                snapshot_.notices.erase(snapshot_.notices.begin());
            continue;
        }
        if (type == "MESSAGE_CREATE")
        {
            // The core says what a message is worth (Discord's mutes and levels, then the
            // settings): a notice, open channel or not. Not while the app is out of sight
            // (the PS5's alert shows it), nor one older than a few seconds (a backlog).
            const Message m = message_from(ev, snapshot_.me.id);
            const std::string guild = text(ev, "guild_id");
            const int kind = clamp_num(num(ev, "notify", 0.0), 0);
            const auto newest = newest_receives.find(channel);
            const bool fresh = continuous && newest != newest_receives.end() && newest->second == &ev &&
                               banner_freshness_.is_fresh(channel, m.id, monotonic_ms());
            if (kind > 0 && g_front && fresh) // else the PS5 alert
            {
                Notice n;
                n.seq = ++notice_seq_;
                n.guild_id = guild;
                n.channel_id = channel;
                n.kind = kind;
                n.for_me = kind >= 2;
                n.quiet = flag(ev, "quiet", false);
                n.author = ev.contains("author") && ev["author"].is_object() ? user_from(ev["author"]) : User{};
                n.title = n.author.name;
                for (const Guild &g : snapshot_.guilds)
                    if (g.id == guild)
                    {
                        n.place = g.name;
                        for (const Channel &c : g.channels)
                            if (c.id == channel)
                                n.place += " · #" + c.name;
                    }
                n.text = !m.content.empty()       ? preview_text(m)
                         : !m.stickers.empty()    ? "sent a sticker: " + m.stickers.front().name
                         : !m.attachments.empty() ? "sent an attachment"
                                                  : preview_text(m);
                snapshot_.notices.push_back(std::move(n));
                if (snapshot_.notices.size() > 8)
                    snapshot_.notices.erase(snapshot_.notices.begin());
            }
        }
        if (type == "ACK") // read, here or on another device
        {
            apply_change(snapshot_, ev);
            refresh_mentions(snapshot_);
            continue;
        }
        // Only its own conversation changes; the whole account is read again for one that is new to us.
        if (type == "MESSAGE_CREATE")
        {
            const std::string author = ev.contains("author") && ev["author"].is_object() ? text(ev["author"], "id") : std::string();
            if (!apply_change(snapshot_, ev))
                chat_dirty_ = true;
            refresh_mentions(snapshot_);
            if (const auto here = snapshot_.typing.find(channel); here != snapshot_.typing.end()) // they have finished
                std::erase_if(here->second, [&](const Typing &t) { return t.user_id == author; });
        }
        if (snapshot_.messages.find(channel) == snapshot_.messages.end())
            continue; // not open: its history loads when it is
        std::vector<Message> &ms = edit_messages(snapshot_, channel);
        if (type == "MESSAGE_CREATE")
        {
            Message m = message_from(ev, snapshot_.me.id);
            // Our own echo replaces its pending copy: by nonce, else by text. By nonce also one
            // marked failed after a minute without an answer: it went out late.
            const std::string nonce = text(ev, "nonce");
            auto pending = std::find_if(ms.begin(), ms.end(), [&](const Message &p) {
                return ((p.pending || p.failed) && !nonce.empty() && p.nonce == nonce) ||
                       (p.pending && p.author_id == m.author_id && p.content == m.content);
            });
            if (pending != ms.end())
                *pending = m;
            else if (std::none_of(ms.begin(), ms.end(), [&](const Message &x) { return x.id == m.id; }))
                ms.push_back(m);
        }
        else if (type == "MESSAGE_UPDATE")
        {
            for (Message &m : ms)
                if (m.id == text(ev, "id"))
                {
                    // A link's preview comes as an update too: that is not an edit.
                    Message now = message_from(ev, snapshot_.me.id);
                    if (ev.contains("content"))
                        m.content = std::move(now.content), m.emojis = std::move(now.emojis), m.rich = std::move(now.rich), m.invites = std::move(now.invites);
                    if (ev.contains("embeds") || ev.contains("components"))
                        m.embeds = std::move(now.embeds);
                    if (ev.contains("attachments"))
                        m.attachments = std::move(now.attachments);
                    m.edited |= now.edited;
                }
        }
        else if (type == "MESSAGE_DELETE")
        {
            ms.erase(std::remove_if(ms.begin(), ms.end(), [&](const Message &m) { return m.id == text(ev, "id"); }),
                     ms.end());
        }
        else if (type == "MESSAGE_REACTION_ADD" || type == "MESSAGE_REACTION_REMOVE")
        {
            const bool add = type == "MESSAGE_REACTION_ADD";
            const json emoji = ev.contains("emoji") && ev["emoji"].is_object() ? ev["emoji"] : json::object();
            const std::string emoji_id = text(emoji, "id");
            const std::string name = emoji_id.empty() ? text(emoji, "name") : ":" + text(emoji, "name") + ":";
            const bool mine = text(ev, "user_id") == snapshot_.me.id;
            for (Message &m : ms)
            {
                if (m.id != text(ev, "message_id"))
                    continue;
                auto r = std::find_if(m.reactions.begin(), m.reactions.end(),
                                      [&](const Reaction &x) { return x.emoji == name; });
                if (add && r == m.reactions.end())
                    r = m.reactions.insert(m.reactions.end(), Reaction{name, emoji_id, 0, false});
                if (r == m.reactions.end())
                    continue;
                r->count += add ? 1 : -1;
                if (mine)
                    r->me = add;
                if (r->count <= 0)
                    m.reactions.erase(r);
            }
        }
    }
    publish();
    return true;
}

// Inbox entries are unread while their channel still counts mentions of us;
// the Mentions badge counts those, so it matches the page.
void refresh_mentions(Snapshot &s)
{
    s.mention_count = 0;
    for (Mention &mention : s.mentions)
    {
        mention.unread = false;
        for (const Guild &g : s.guilds)
            for (const Channel &c : g.channels)
                if (c.id == mention.channel_id)
                    mention.unread = c.unread > 0;
        s.mention_count += mention.unread ? 1 : 0;
    }
}

void Client::poll_mentions()
{
    const unsigned account = account_;
    const Reply reply = http(port_, "GET", "/api/mentions");
    last_mentions_ms_ = monotonic_ms();
    if (reply.status != 200)
        return;
    const json r = json::parse(reply.body, nullptr, false);
    if (r.is_discarded() || !r.contains("body") || !r["body"].is_array())
        return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (account != account_)
        return;
    snapshot_.mentions.clear();
    for (const json &m : r["body"])
    {
        Mention mention;
        mention.message_id = text(m, "id");
        mention.channel_id = text(m, "channel_id");
        mention.content = readable(text(m, "content"), m);
        mention.time_ms = snowflake_ms(mention.message_id);
        if (m.contains("author") && m["author"].is_object())
        {
            mention.author_id = text(m["author"], "id");
            mention.author = user_from(m["author"]);
        }
        std::string where;
        for (const Guild &g : snapshot_.guilds)
            for (const Channel &c : g.channels)
                if (c.id == mention.channel_id)
                {
                    where = "@you in #" + c.name + " · " + g.name;
                    mention.unread = c.unread > 0;
                }
        mention.context = where.empty() ? std::string("@you") : where;
        snapshot_.mentions.push_back(mention);
    }
    refresh_mentions(snapshot_);
    publish();
}

// Why Discord said no, from a {"status", "body"} reply; "" when it did not say.
static std::string refusal(const json &r)
{
    const json body = r.is_object() && r.contains("body") && r["body"].is_object() ? r["body"] : json::object();
    if (body.contains("captcha_key"))
        return "Discord asks for a captcha. Do this once on your phone or PC.";
    switch (clamp_num(num(body, "code", 0.0), 0))
    {
    case 40002:
        return "Discord wants this account verified first. Confirm its email or phone in the Discord app.";
    case 50007:
    case 50278:
        return "They may only take messages from friends. Send a friend request first.";
    case 40003:
        return "Too many new conversations. Wait a few minutes.";
    case 80000:
    case 80001:
        return "They don't accept friend requests from you.";
    case 80004:
        return "Nobody has that username. It is the one without spaces, not the display name.";
    case 80007:
        return "You are already friends.";
    default:
        return text(body, "message");
    }
}

static FileItem file_from(const json &f)
{
    FileItem out;
    const std::string kind = text(f, "kind");
    out.kind = kind == "folder"  ? FileItem::Kind::folder
               : kind == "image" ? FileItem::Kind::image
               : kind == "video" ? FileItem::Kind::video
               : kind == "audio" ? FileItem::Kind::audio
                                 : FileItem::Kind::other;
    out.name = text(f, "name"), out.path = text(f, "path"), out.when = text(f, "when"), out.game = text(f, "game");
    if (const std::string thumb = text(f, "thumb"); !thumb.empty())
        out.thumb = "file://" + thumb;
    out.size = clamp_num<std::int64_t>(num(f, "size", 0.0), 0);
    return out;
}

void Client::poll_members()
{
    last_members_ms_ = monotonic_ms();
    const Request &want = members_wanted_;
    const Reply reply = http(port_, "GET", "/api/members?guild=" + want.guild_id + "&channel=" + want.channel_id + "&last=" + std::to_string(want.value) +
                                               "&version=" + std::to_string(members_version_));
    const json r = json::parse(reply.body, nullptr, false);
    if (reply.status != 200 || !r.is_object())
        return;
    members_version_ = clamp_num<long>(num(r, "version", 0.0), 0);
    const auto rows = r.find("rows");
    if (rows == r.end() || !rows->is_array()) // as it was
        return;
    auto list = std::make_shared<MemberList>();
    list->guild_id = text(r, "guild"), list->channel_id = text(r, "channel");
    list->members = clamp_num(num(r, "count", 0.0), 0), list->online = clamp_num(num(r, "online", 0.0), 0);
    for (const json &m : *rows)
    {
        MemberRow row;
        if (const std::string group = text(m, "group"); !group.empty())
            row.kind = MemberRow::Kind::group, row.name = group, row.count = clamp_num(num(m, "count", 0.0), 0);
        else if (!text(m, "id").empty())
        {
            row.kind = MemberRow::Kind::member;
            row.user = user_from(m); // id and avatar; the name is the server's
            row.name = row.user.name = text(m, "name");
            row.user.presence = presence_of(text(m, "status"));
            row.user.activity = text(m, "doing");
            row.color = static_cast<std::uint32_t>(clamp_num(num(m, "color", 0.0), 0));
            row.bot = flag(m, "bot", false);
        }
        list->rows.push_back(std::move(row));
    }
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_.members = std::move(list);
    publish();
}

static Profile profile_from(const json &r, const Request &want)
{
    Profile p;
    const auto part = [&](const char *key) -> json { const auto at = r.find(key); return at != r.end() && at->is_object() ? *at : json::object(); };
    const json user = part("user"), own = part("user_profile"), here = part("guild_member"), here_too = part("guild_member_profile");
    const auto pick = [&](const char *key) { const std::string v = text(here_too, key); return v.empty() ? text(own, key) : v; };
    const User base = user_from(user);
    p.id = want.user_id, p.guild_id = want.guild_id;
    p.name = text(here, "nick").empty() ? base.name : text(here, "nick");
    p.username = text(user, "username");
    p.bot = flag(user, "bot", false);
    p.pronouns = pick("pronouns");
    std::string bio = pick("bio");
    p.bio = rich_of(bio.empty() ? text(user, "bio") : bio, names_in(json::object()));
    const std::string cdn = "https://cdn.discordapp.com/", mine = cdn + "guilds/" + want.guild_id + "/users/" + p.id;
    p.avatar_url = base.avatar_url;
    if (const std::string a = text(here, "avatar"); !a.empty())
        p.avatar_url = mine + "/avatars/" + a + ".webp?size=128";
    if (const std::string b = text(here_too, "banner"); !b.empty())
        p.banner_url = mine + "/banners/" + b + ".webp?size=" + (b.rfind("a_", 0) == 0 ? "480" : "1024"); // one that moves is decoded frame by frame
    else if (const std::string o = text(own, "banner").empty() ? text(user, "banner") : text(own, "banner"); !o.empty())
        p.banner_url = cdn + "banners/" + p.id + "/" + o + ".webp?size=" + (o.rfind("a_", 0) == 0 ? "480" : "1024");
    for (const json &from : {here_too, own, user})
        if (!p.has_accent && from.contains("accent_color") && from["accent_color"].is_number())
            p.has_accent = true, p.accent = static_cast<std::uint32_t>(clamp_num(num(from, "accent_color", 0.0), 0, 0, 0xffffff));
    // Theirs, then what they wear in this server.
    for (const char *key : {"badges", "guild_badges"})
        if (r.contains(key) && r[key].is_array())
            for (const json &b : r[key])
                if (!text(b, "icon").empty() && p.badges.size() < 12)
                    p.badges.push_back({cdn + "badge-icons/" + text(b, "icon") + ".png", text(b, "description")});
    if (r.contains("roles_here") && r["roles_here"].is_array()) // the core's: names and colours, highest first
        for (const json &role : r["roles_here"])
            p.roles.push_back({text(role, "name"), static_cast<std::uint32_t>(clamp_num(num(role, "color", 0.0), 0))});
    p.created_ms = snowflake_ms(p.id);
    p.joined_ms = iso_ms(text(here, "joined_at"));
    if (r.contains("mutual_guilds") && r["mutual_guilds"].is_array())
        for (const json &g : r["mutual_guilds"])
            p.mutual_guilds.push_back(text(g, "id"));
    p.mutual_friends = clamp_num(num(r, "mutual_friends_count", 0.0), 0);
    p.state = Profile::State::ready;
    return p;
}

void Client::poll_system()
{
    last_system_ms_ = monotonic_ms();
    const Reply reply = http(port_, "GET", "/api/system");
    const json r = json::parse(reply.body, nullptr, false);
    if (reply.status != 200 || !r.is_object())
        return;
    SystemLook look;
    look.known = true;
    look.cpu_temp = clamp_num(num(r, "cpu_temp", -1.0), -1), look.soc_temp = clamp_num(num(r, "soc_temp", -1.0), -1);
    if (r.contains("cores") && r["cores"].is_array())
        for (const json &c : r["cores"])
            if (c.is_number() && look.cores.size() < 16)
                look.cores.push_back(static_cast<float>(std::clamp(c.get<double>(), 0.0, 100.0)));
    for (const auto &[key, to] : {std::pair{"memory", &look.memory}, std::pair{"ram", &look.ram}, std::pair{"vram", &look.vram}})
        if (r.contains(key) && r[key].is_object())
            *to = {clamp_num(num(r[key], "total", 0.0), 0), clamp_num(num(r[key], "free", 0.0), 0)};
    if (r.contains("program") && r["program"].is_object())
    {
        const json &p = r["program"];
        look.program_cpu = static_cast<float>(std::clamp(num(p, "cpu", 0.0), 0.0, 800.0));
        look.program_heap = static_cast<float>(std::clamp(num(p, "ours", 0.0), 0.0, 1e6));
        look.program_mb = clamp_num(num(p, "mb", 0.0), 0), look.program_wakes = clamp_num(num(p, "wakes", 0.0), 0);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_.system = look;
    publish();
}

void Client::poll_uploads()
{
    last_uploads_ms_ = monotonic_ms();
    const Reply reply = g_poller.get(port_, "/api/uploads");
    if (reply.same && !uploading_)
        return;
    const json r = json::parse(reply.body, nullptr, false);
    if (reply.status <= 0)
        return;
    // It stays in the console's memory until a restart, also through an update of the app.
    const std::string running = r.is_object() ? text(r, "program") : std::string();
    const bool old = reply.status == 404 || (!program_.empty() && !running.empty() && running != program_);
    if (old != snapshot_.restart_needed)
    {
        hui::sys::log("[CLIENT] background program: '%s', this app's: '%s'", running.c_str(), program_.c_str());
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_.restart_needed = old;
        publish();
    }
    if (reply.status != 200 || !r.is_object())
        return;
    Shot shot;
    if (const auto s = r.find("shot"); s != r.end() && s->is_object())
    {
        shot.id = clamp_num(num(*s, "id", 0.0), 0);
        shot.file = file_from(*s);
        shot.file.kind = FileItem::Kind::image;
        shot.left_s = clamp_num(num(*s, "left", 0.0), 0);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    bool changed = shot.id != snapshot_.shot.id || shot.left_s / 60 != snapshot_.shot.left_s / 60;
    snapshot_.shot = shot;
    uploading_ = false;
    if (const auto jobs = r.find("jobs"); jobs != r.end() && jobs->is_array())
        for (const json &j : *jobs)
        {
            const std::string channel = text(j, "channel"), nonce = text(j, "nonce"), state = text(j, "state");
            const auto found = snapshot_.messages.find(channel);
            if (found == snapshot_.messages.end() || !found->second)
                continue;
            const auto &ms = *found->second;
            const auto mine = std::find_if(ms.begin(), ms.end(), [&](const Message &m)
                                           { return m.pending && m.progress >= 0.0f && m.nonce == nonce; });
            if (mine == ms.end())
                continue;
            const double total = num(j, "total", 0.0);
            // Sent: the echo is on its way, and a lost one fails after a minute, like any message.
            const float progress = state == "done" ? -1.0f : total > 0.0 ? static_cast<float>(num(j, "sent", 0.0) / total) : 0.0f;
            uploading_ |= state == "waiting" || state == "sending";
            if (state != "failed" && progress == mine->progress)
                continue;
            Message &m = edit_messages(snapshot_, channel)[static_cast<std::size_t>(mine - ms.begin())];
            m.progress = progress;
            if (state == "done")
                m.time_ms = now_ms();
            if (state == "failed")
                m.pending = false, m.failed = true, m.progress = -1.0f, m.failed_why = text(j, "error");
            changed = true;
        }
    if (changed)
        publish();
}

void Client::handle(const Request &request)
{
    switch (request.kind)
    {
    case Request::Kind::list_files: {
        const Reply reply = http(port_, "GET", "/api/files?at=" + url_encode(request.content) + "&channel=" + request.channel_id);
        const json r = json::parse(reply.body, nullptr, false);
        auto list = std::make_shared<FileList>();
        list->at = request.content;
        list->denied = reply.status != 200 || !r.is_object() || flag(r, "denied", false);
        if (r.is_object())
        {
            list->limit_mib = clamp_num(num(r, "limit", 10.0), 1);
            if (const auto items = r.find("items"); items != r.end() && items->is_array())
                for (const json &f : *items)
                    list->items.push_back(file_from(f));
        }
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_.files = std::move(list);
        publish();
        break;
    }
    case Request::Kind::upload: {
        json body{{"channel", request.channel_id}, {"content", request.content}, {"nonce", request.nonce}, {"files", json::array()}};
        for (const FileItem &f : request.files)
            body["files"].push_back(f.path);
        if (!request.reply_to.empty())
            body["reply_to"] = request.reply_to;
        if (!request.waveform.empty())
        {
            body["waveform"] = base64(request.waveform);
            body["seconds"] = request.seconds;
        }
        const Reply reply = http(port_, "POST", "/api/upload", body.dump(-1, ' ', false, json::error_handler_t::replace));
        const json r = json::parse(reply.body, nullptr, false);
        const std::string error = reply.status != 200 || !r.is_object() ? "Dcord's core did not answer." : text(r, "error");
        uploading_ = error.empty();
        last_uploads_ms_ = 0;
        if (error.empty())
            break;
        hui::sys::log("[CLIENT] upload refused (%d): %s", reply.status, error.c_str());
        std::lock_guard<std::mutex> lock(mutex_);
        for (Message &m : edit_messages(snapshot_, request.channel_id))
            if (m.pending && m.nonce == request.nonce)
                m.pending = false, m.failed = true, m.progress = -1.0f, m.failed_why = error;
        publish();
        break;
    }
    case Request::Kind::members:
        if (request.guild_id != members_wanted_.guild_id || request.channel_id != members_wanted_.channel_id)
            members_version_ = 0;
        members_wanted_ = request;
        last_members_ms_ = 0;
        break;
    case Request::Kind::profile: {
        const Reply reply = http(port_, "GET", "/api/profile?user=" + request.user_id + "&guild=" + request.guild_id, {}, kReplyMax, 20000);
        const json r = json::parse(reply.body, nullptr, false);
        const int status = r.is_object() ? clamp_num(num(r, "status", 0.0), 0) : 0;
        auto p = std::make_shared<Profile>();
        if (status == 200 && r.contains("body") && r["body"].is_object())
            *p = profile_from(r["body"], request);
        else
            p->state = Profile::State::failed, p->id = request.user_id, p->guild_id = request.guild_id, p->why = refusal(r);
        hui::sys::log("[CLIENT] profile: HTTP %d", status);
        std::lock_guard<std::mutex> lock(mutex_);
        if (request.account != account_)
            break;
        snapshot_.profile = std::move(p);
        publish();
        break;
    }
    case Request::Kind::invite:
    case Request::Kind::join: {
        const bool join = request.kind == Request::Kind::join;
        const Reply reply = join ? http(port_, "POST", "/api/invite", json{{"code", request.content}}.dump(), kReplyMax, 35000)
                                 : http(port_, "GET", "/api/invite?code=" + url_encode(request.content));
        const json r = json::parse(reply.body, nullptr, false);
        const int status = r.is_object() ? clamp_num(num(r, "status", 0.0), 0) : 0;
        const json body = r.is_object() && r.contains("body") && r["body"].is_object() ? r["body"] : json::object();
        std::lock_guard<std::mutex> lock(mutex_);
        if (request.account != account_)
            break;
        Invite &v = snapshot_.invites[request.content];
        v.code = request.content;
        if (status >= 200 && status < 300)
        {
            const json guild = body.contains("guild") && body["guild"].is_object() ? body["guild"] : json::object();
            const json channel = body.contains("channel") && body["channel"].is_object() ? body["channel"] : json::object();
            v.state = Invite::State::ready; // once joined, the server is among ours
            if (const std::string id = text(guild, "id"); !id.empty())
            {
                v.guild_id = id, v.name = text(guild, "name"), v.about = text(guild, "description");
                if (const std::string icon = text(guild, "icon"); !icon.empty())
                    v.icon_url = "https://cdn.discordapp.com/icons/" + id + "/" + icon + ".webp?size=128";
            }
            else
                v.name = text(channel, "name"); // a group's
            v.channel = text(channel, "name");
            if (body.contains("approximate_member_count"))
                v.members = clamp_num(num(body, "approximate_member_count", 0.0), 0), v.online = clamp_num(num(body, "approximate_presence_count", 0.0), 0);
        }
        else if (!join)
            v.state = status == 404 || status == 400 ? Invite::State::invalid : Invite::State::refused, v.why = "Discord did not answer. Try again later.";
        else
        {
            v.state = Invite::State::refused;
            v.why = body.contains("captcha_key") ? "Discord asks for a captcha before joining. Open the invite on your phone or PC." : refusal(r);
            if (v.why.empty())
                v.why = "Discord did not answer. Try again.";
        }
        hui::sys::log("[CLIENT] invite: %s, HTTP %d, code %d", join ? "join" : "look", status, clamp_num(num(body, "code", 0.0), 0));
        publish();
        break;
    }
    case Request::Kind::friend_add:
    case Request::Kind::friend_remove:
    case Request::Kind::block: {
        const bool add = request.kind == Request::Kind::friend_add, by_name = add && request.user_id.empty();
        const Relation before = [&]
        {
            std::lock_guard<std::mutex> lock(mutex_);
            return relation(snapshot_, request.user_id);
        }();
        json body{{"action", !add ? (request.kind == Request::Kind::block ? "block" : "remove") : before == Relation::asked_us ? "accept" : "add"}};
        if (by_name)
            body["name"] = request.content;
        else
            body["user"] = request.user_id;
        const Reply reply = http(port_, "POST", "/api/friend", body.dump(), kReplyMax, 20000);
        const json r = json::parse(reply.body, nullptr, false);
        const int status = r.is_object() ? clamp_num(num(r, "status", 0.0), 0) : 0;
        hui::sys::log("[CLIENT] friend %s: HTTP %d", body["action"].get<std::string>().c_str(), status);
        std::lock_guard<std::mutex> lock(mutex_);
        if (request.account != account_)
            break;
        const User *const u = find_user(snapshot_, request.user_id);
        const std::string who = by_name ? request.content : u != nullptr ? u->name : "Them";
        Snapshot::FriendAnswer &a = snapshot_.friend_answer;
        ++a.seq;
        a.ok = status >= 200 && status < 300;
        if (!a.ok)
        {
            a.text = refusal(r);
            if (a.text.empty())
                a.text = "Discord did not answer. Try again.";
        }
        else if (add)
            a.text = before == Relation::asked_us ? "You and " + who + " are friends now." : "Friend request sent to " + who + ".";
        else if (request.kind == Request::Kind::block)
            a.text = who + " is blocked.";
        else
            a.text = before == Relation::friends    ? who + " is no longer a friend."
                     : before == Relation::blocked  ? who + " is unblocked."
                     : before == Relation::asked_us ? "Request turned down."
                                                    : "Request taken back.";
        chat_dirty_ = true;
        publish();
        break;
    }
    case Request::Kind::volume: {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_.volumes[request.user_id] = request.value;
            publish();
        }
        http(port_, "POST", "/api/volume", json{{"user", request.user_id}, {"percent", request.value}}.dump());
        last_voice_ms_ = 0;
        break;
    }
    case Request::Kind::typing:
        http(port_, "POST", "/api/typing", json{{"channel", request.channel_id}}.dump());
        break;
    case Request::Kind::watch_system:
        system_wanted_ = request.on;
        break;
    case Request::Kind::shot_used:
        http(port_, "POST", "/api/shot/used");
        last_uploads_ms_ = 0;
        break;
    case Request::Kind::browser_login:
    case Request::Kind::qr_restart:
    case Request::Kind::browser_cancel: {
        browser_error_.clear();
        const bool cancel = request.kind == Request::Kind::browser_cancel;
        const bool restart = request.kind == Request::Kind::qr_restart;
        const Reply reply = http(port_, "POST", restart ? "/api/qr-restart" :
                                 cancel ? "/api/browser-cancel" : "/api/browser-login", "{}");
        if (reply.status != 200 && reply.status != 202)
        {
            browser_error_ = login_failure(!hui::ps5::core_key().empty(), key_error_, reply.status, reply.body);
            hui::sys::log("[CLIENT] login: %s", browser_error_.c_str());
        }
        poll_state();
        break;
    }
    case Request::Kind::login:
    case Request::Kind::login_code:
    case Request::Kind::login_sms: {
        const bool password = request.kind == Request::Kind::login;
        std::string body = password ? json{{"login", request.content}, {"password", request.secret}}.dump(
                                          -1, ' ', false, json::error_handler_t::replace)
                                    : json{{"kind", request.emoji}, {"code", request.content}}.dump(
                                          -1, ' ', false, json::error_handler_t::replace);
        const char *path = password                                       ? "/api/login"
                           : request.kind == Request::Kind::login_code ? "/api/login/code"
                                                                          : "/api/login/sms";
        const Reply reply = http(port_, "POST", path, body, kReplyMax, 35000); // Discord has 30 s to answer
        std::fill(body.begin(), body.end(), '\0');
        const json r = json::parse(reply.body, nullptr, false);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            LoginReply &a = snapshot_.login_reply;
            a = {a.seq + 1, text(r, "result"), text(r, "message"), flag(r, "totp", false), flag(r, "sms", false),
                 flag(r, "backup", false)};
            if (a.result.empty())
                a.result = "refused", a.message = "Dcord's core did not answer. Try again.";
            hui::sys::log("[CLIENT] login: %s", a.result.c_str());
            publish();
        }
        poll_state();
        break;
    }
    case Request::Kind::load_sticker_packs: {
        const Reply reply = http(port_, "GET", "/api/sticker-packs");
        const json r = json::parse(reply.body, nullptr, false);
        std::vector<StickerPack> packs;
        if (reply.status == 200 && !r.is_discarded() && r.contains("packs") && r["packs"].is_array())
            for (const json &p : r["packs"])
            {
                StickerPack pack{text(p, "id"), text(p, "name"), {}};
                if (p.contains("stickers") && p["stickers"].is_array())
                    for (const json &st : p["stickers"])
                        pack.stickers.push_back({text(st, "id"), text(st, "name"),
                                                 clamp_num(num(st, "format_type", 1.0), 1)});
                if (!pack.stickers.empty())
                    packs.push_back(std::move(pack));
            }
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_.sticker_packs = std::move(packs);
        publish();
        break;
    }
    case Request::Kind::open_channel:
    case Request::Kind::prefetch:
    case Request::Kind::load_older: {
        std::string path = "/api/messages?channel=" + request.channel_id;
        if (!request.guild_id.empty())
            path += "&guild=" + request.guild_id;
        std::string oldest;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = snapshot_.messages.find(request.channel_id);
            if (request.kind == Request::Kind::load_older && it != snapshot_.messages.end() && !it->second->empty())
                oldest = it->second->front().id;
        }
        if (request.kind == Request::Kind::load_older)
        {
            if (oldest.empty())
                return;
            path += "&before=" + oldest;
        }
        if (request.kind == Request::Kind::open_channel)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            open_ = request; // the chat on screen, reloaded when events were missed
        }
        const Reply reply = http(port_, "GET", path);
        const json r = json::parse(reply.body, nullptr, false);
        if (reply.status != 200 || r.is_discarded() || !r.contains("body") || !r["body"].is_array())
        {
            const int discord_status = r.is_discarded() ? 0 : clamp_num(num(r, "status", 0.0), 0);
            hui::sys::log("[CLIENT] history for %s failed (%d/%d)", request.channel_id.c_str(), reply.status,
                          discord_status);
            std::lock_guard<std::mutex> lock(mutex_);
            if (request.account != account_)
                return;
            if (discord_status == 403)
                snapshot_.no_access[request.channel_id] = refusal(r);
            else if (request.kind == Request::Kind::open_channel)
                snapshot_.load_failed.insert(request.channel_id);
            publish();
            return;
        }
        std::vector<Message> page;
        std::string me;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            me = snapshot_.me.id;
        }
        for (const json &m : r["body"]) // newest first from Discord
            page.push_back(message_from(m, me));
        std::reverse(page.begin(), page.end());
        std::string newest = page.empty() ? std::string() : page.back().id;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (request.account != account_) // another account took over while Discord answered
                return;
            snapshot_.load_failed.erase(request.channel_id);
            if (page.size() < 50) // Discord's page size: a short page reached the start
                snapshot_.history_start.insert(request.channel_id);
            std::vector<Message> &ms = edit_messages(snapshot_, request.channel_id);
            if (request.kind == Request::Kind::load_older)
                ms.insert(ms.begin(), page.begin(), page.end());
            else
            {
                // What arrived while the page was on its way (newer than its newest), and our
                // own sends still pending, stay after it.
                std::vector<Message> later;
                for (const Message &m : ms)
                    if (m.pending || newer_id(m.id, newest))
                        later.push_back(m);
                ms = std::move(page);
                ms.insert(ms.end(), later.begin(), later.end());
            }
            publish();
        }
        // Opening a channel reads it.
        if (request.kind == Request::Kind::open_channel && !newest.empty())
            http(port_, "POST", "/api/ack", json{{"channel", request.channel_id}, {"message", newest}}.dump());
        break;
    }
    case Request::Kind::send: {
        json body{{"channel", request.channel_id}, {"content", request.content}, {"nonce", request.nonce}};
        if (!request.reply_to.empty())
            body["reply_to"] = request.reply_to;
        if (!request.sticker_id.empty())
            body["sticker"] = request.sticker_id;
        const Reply reply = http(port_, "POST", "/api/send", body.dump());
        const json r = json::parse(reply.body, nullptr, false);
        const int discord_status = r.is_discarded() ? 0 : clamp_num(num(r, "status", 0.0), 0);
        // No answer in time (the core may be waiting out a rate limit): it may still go out,
        // and its echo replaces the row. Only a refusal is "not sent" now; a row that never
        // hears back is, after a minute (poll_chat).
        if (reply.status <= 0)
            hui::sys::log("[CLIENT] send to %s: no answer yet, waiting for the echo", request.channel_id.c_str());
        else if (reply.status != 200 || discord_status < 200 || discord_status >= 300)
        {
            hui::sys::log("[CLIENT] send to %s failed (%d/%d)", request.channel_id.c_str(), reply.status,
                          discord_status);
            const std::string why = refusal(r);
            std::lock_guard<std::mutex> lock(mutex_);
            if (request.account != account_)
                break;
            for (Message &m : edit_messages(snapshot_, request.channel_id))
                if (m.pending && m.nonce == request.nonce)
                {
                    m.pending = false;
                    m.failed = true;
                    m.failed_why = why;
                }
            publish();
        }
        break;
    }
    case Request::Kind::react: {
        json body{{"channel", request.channel_id}, {"message", request.message_id}, {"emoji", request.emoji},
                  {"remove", request.remove}};
        const Reply reply = http(port_, "POST", "/api/react", body.dump());
        if (reply.status != 200)
            hui::sys::log("[CLIENT] react failed (%d)", reply.status);
        break;
    }
    case Request::Kind::edit:
    case Request::Kind::remove: {
        if (request.message_id.rfind("pending-", 0) == 0) // never reached Discord: ours alone
        {
            if (request.kind == Request::Kind::remove)
            {
                std::lock_guard<std::mutex> lock(mutex_);
                std::vector<Message> &ms = edit_messages(snapshot_, request.channel_id);
                ms.erase(std::remove_if(ms.begin(), ms.end(),
                                        [&](const Message &m) { return m.id == request.message_id; }),
                         ms.end());
                publish();
            }
            break;
        }
        json body{{"channel", request.channel_id}, {"message", request.message_id}};
        if (request.kind == Request::Kind::edit)
            body["content"] = request.content;
        const Reply reply = http(port_, "POST", request.kind == Request::Kind::edit ? "/api/edit" : "/api/delete",
                                 body.dump());
        const json r = json::parse(reply.body, nullptr, false);
        const int discord_status = r.is_discarded() ? 0 : clamp_num(num(r, "status", 0.0), 0);
        if (reply.status != 200 || discord_status < 200 || discord_status >= 300)
            hui::sys::log("[CLIENT] %s failed (%d/%d)", request.kind == Request::Kind::edit ? "edit" : "delete",
                          reply.status, discord_status);
        break; // the gateway's MESSAGE_UPDATE / MESSAGE_DELETE changes the list
    }
    case Request::Kind::voice_join:
    case Request::Kind::voice_call:
    case Request::Kind::voice_answer:
    case Request::Kind::voice_decline:
    case Request::Kind::voice_leave:
    case Request::Kind::voice_set:
    case Request::Kind::voice_output:
    case Request::Kind::voice_broadcast: {
        const char *path = "/api/voice/leave";
        json body = json::object();
        switch (request.kind)
        {
        case Request::Kind::voice_join:
            path = "/api/voice/join";
            body = {{"guild", request.guild_id}, {"channel", request.channel_id}};
            break;
        case Request::Kind::voice_call:
        case Request::Kind::voice_answer:
        case Request::Kind::voice_decline:
            path = request.kind == Request::Kind::voice_call     ? "/api/voice/call"
                   : request.kind == Request::Kind::voice_answer ? "/api/voice/answer"
                                                                 : "/api/voice/decline";
            body = {{"channel", request.channel_id}};
            break;
        case Request::Kind::voice_set:
            path = "/api/voice/set";
            body = {{"mute", request.mute}, {"deaf", request.deaf}};
            break;
        case Request::Kind::voice_output:
            path = "/api/voice/output";
            body = {{"tv", request.tv}};
            break;
        case Request::Kind::voice_broadcast:
            path = "/api/voice/broadcast";
            body = {{"on", request.on}};
            break;
        default:
            break;
        }
        const Reply reply = http(port_, "POST", path, body.dump());
        if (reply.status != 202)
            hui::sys::log("[CLIENT] %s answered %d", path, reply.status);
        last_voice_ms_ = 0; // the new state comes on the next poll
        break;
    }
    case Request::Kind::remoteplay_pair:
    case Request::Kind::remoteplay_unpair:
    case Request::Kind::remoteplay_use: {
        const char *path = request.kind == Request::Kind::remoteplay_pair     ? "/api/remoteplay/pair"
                           : request.kind == Request::Kind::remoteplay_unpair ? "/api/remoteplay/unpair"
                                                                              : "/api/remoteplay/use";
        json body = {{"user", request.user_id}};
        if (request.kind == Request::Kind::remoteplay_pair)
            body["pin"] = request.content;
        const Reply reply = http(port_, "POST", path, body.dump());
        if (reply.status != 202)
            hui::sys::log("[CLIENT] %s answered %d", path, reply.status);
        last_voice_ms_ = 0; // the pairing state comes on the next poll
        break;
    }
    case Request::Kind::relay_pick: {
        const Reply reply = http(port_, "POST", "/api/voice/relay_pick", json{{"dir", request.content}}.dump());
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ++snapshot_.relay_pick_reply;
            snapshot_.relay_pick_error = reply.status == 202 ? "" : "Couldn’t load the overlay. Try again.";
            publish();
        }
        last_voice_ms_ = 0;
        break;
    }
    case Request::Kind::overlay_reload: {
        const Reply reply = http(port_, "POST", "/api/overlay/reload");
        if (reply.status != 202)
            hui::sys::log("[CLIENT] /api/overlay/reload answered %d", reply.status);
        last_voice_ms_ = 0;
        break;
    }
    case Request::Kind::bt: {
        const std::string path = "/api/bt/" + request.content;
        const json body = request.content == "power" ? json{{"on", request.on}} : json{{"addr", request.user_id}};
        const Reply reply = http(port_, "POST", path.c_str(), body.dump());
        if (reply.status != 202)
            hui::sys::log("[CLIENT] %s answered %d", path.c_str(), reply.status);
        if (request.content == "connect")
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_.bt_connect.seq = ++bt_connect_seq_;
            snapshot_.bt_connect.addr = request.user_id;
            snapshot_.bt_connect.accepted = reply.status == 202;
            snapshot_.bt_connect.voice_seq = snapshot_.voice_seq;
            publish();
        }
        last_voice_ms_ = 0;
        break;
    }
    case Request::Kind::set_pref: {
        {
            std::lock_guard<std::mutex> lock(mutex_); // shown at once, not at the next poll
            snapshot_.prefs.set(request.content, request.value);
            publish();
        }
        const Reply reply = http(port_, "POST", "/api/prefs", json{{request.content, request.value}}.dump());
        if (reply.status != 202)
            hui::sys::log("[CLIENT] /api/prefs answered %d", reply.status);
        last_voice_ms_ = 0;
        break;
    }
    case Request::Kind::reconnect:
        hui::sys::log("[CLIENT] /api/reconnect answered %d", http(port_, "POST", "/api/reconnect").status);
        break;
    case Request::Kind::quit: // the core stops (Go Live and the call first), then the app closes
        hui::sys::log("[CLIENT] /api/quit answered %d", http(port_, "POST", "/api/quit").status);
        quit_ = true;
        break;
    case Request::Kind::update_check: {
        const Reply reply = http(port_, "POST", "/api/update/check", request.on ? "{\"force\":true}" : "");
        hui::sys::log("[CLIENT] /api/update/check answered %d", reply.status);
        break;
    }
    case Request::Kind::update_start: {
        const Reply reply = http(port_, "POST", "/api/update/start");
        hui::sys::log("[CLIENT] /api/update/start answered %d", reply.status);
        if (reply.status != 202) // in a call, low space...: the offer shows why
        {
            const json r = json::parse(reply.body, nullptr, false);
            start_error_ = r.is_object() && !text(r, "error").empty() ? text(r, "error") : "The update did not start.";
        }
        break;
    }
    case Request::Kind::update_apply: // the app must go for the core to swap its files
    case Request::Kind::update_restore: {
        const char *path = request.kind == Request::Kind::update_apply ? "/api/update/apply" : "/api/update/restore";
        const int status = http(port_, "POST", path).status;
        hui::sys::log("[CLIENT] %s answered %d", path, status);
        quit_ = status == 200;
        break;
    }
    case Request::Kind::sign_out: {
        // The core ends the session with Discord, forgets it and quits; poll_state starts
        // it again, at the QR code.
        const Reply reply = http(port_, "POST", "/api/signout");
        hui::sys::log("[CLIENT] /api/signout answered %d", reply.status);
        std::lock_guard<std::mutex> lock(mutex_);
        if (reply.status != 200)
        {
            if (reply.status == 502)
                snapshot_.sign_out_error = "Could not reach Discord to sign out. You are still signed in; try again.";
            else if (reply.status <= 0)
                snapshot_.sign_out_error = "Dcord core is not responding. Try again.";
            else
                snapshot_.sign_out_error = "Could not sign out. Try again.";
            publish();
            break;
        }
        const bool reinstall = snapshot_.reinstall_needed;
        snapshot_ = Snapshot{};
        members_wanted_ = Request{};
        ++account_;
        snapshot_.reinstall_needed = reinstall;
        snapshot_.waiting_title = "Signing out…";
        snapshot_.status_message = "Back to the QR code in a moment.";
        ready_ = false;
        been_ready_ = false; // the core going away is the sign-out, not a drop
        signing_out_ = true;
        core_connection_.restart();
        events_next_ = -1; // the new core counts its events from the start
        banner_freshness_.reset();
        chat_version_ = -1;
        publish();
        break;
    }
    case Request::Kind::open_dm: {
        const Reply reply = http(port_, "POST", "/api/dm", json{{"user", request.user_id}}.dump());
        const json r = json::parse(reply.body, nullptr, false);
        if (reply.status == 200 && !r.is_discarded() && r.contains("body") && r["body"].is_object())
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (request.account != account_)
                break;
            snapshot_.dm_by_user[request.user_id] = text(r["body"], "id");
            publish();
        }
        else
            hui::sys::log("[CLIENT] open DM failed (%d)", reply.status);
        break;
    }
    }
}

void ensure_core()
{
    g_core_startup.start([] {
        ensure_core_started(
            [] {
                const Reply reply = http(Client::kPort, "GET", "/api/state", {}, kReplyMax, 200);
                return core_reply(reply, json::parse(reply.body, nullptr, false));
            },
            [](std::int64_t budget_ms) { start_core(budget_ms); }, [] { return steady_ms(); },
            [](std::int64_t ms) { usleep(static_cast<useconds_t>(ms * 1000)); });
    });
}

} // namespace discord
