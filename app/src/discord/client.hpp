// ps5-discord - The app's side of the core: a background thread that talks to
// the core payload over loopback HTTP and builds the snapshot screens draw.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The core (core payload, ROADMAP.md) owns the Discord session; the app never
// sees the token or TLS. This client polls /api/state (sign-in, connection),
// /api/chat (account, presence, voice, read state), follows /api/events
// (messages), loads history and sends on request.

#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <map>
#include <unordered_map>
#include <vector>
#include <pthread.h>

#include "core/signal.hpp"
#include "discord/model.hpp"
#include "discord/request.hpp"
#include "discord/core_connection.hpp"

namespace discord
{

// Set where the core runs in the app's own process (PS4): returns a socket already connected
// to it, or -1 to fall back to the loopback port. Set before Client::start().
extern std::atomic<int (*)()> g_core_dial;

// The core API versions this app understands (ROADMAP.md, "Core API version").
inline constexpr int kApiVersionMin = 6;
inline constexpr int kApiVersionMax = 6;

// Banner age uses only app receive time. Snowflakes order messages within a
// channel; their Discord timestamps never estimate the app's clock.
struct BannerFreshness
{
    static constexpr std::int64_t kFreshMs = 15000;
    bool have_poll = false;
    std::int64_t last_poll_ms = 0;
    struct Receive
    {
        std::string id;
        std::int64_t mono_ms = 0;
    };
    std::unordered_map<std::string, Receive> newest;

    void reset() { *this = BannerFreshness{}; }

    bool begin_poll(std::int64_t mono_ms)
    {
        const bool continuous = have_poll && mono_ms >= last_poll_ms && mono_ms - last_poll_ms < kFreshMs;
        have_poll = true;
        last_poll_ms = mono_ms;
        return continuous;
    }

    bool receive(const std::string &channel, const std::string &id, std::int64_t mono_ms)
    {
        auto &last = newest[channel];
        if (id.size() > last.id.size() || (id.size() == last.id.size() && id > last.id))
        {
            last = {id, mono_ms};
            return true;
        }
        return false;
    }

    bool is_fresh(const std::string &channel, const std::string &id, std::int64_t mono_ms) const
    {
        const auto it = newest.find(channel);
        return it != newest.end() && !id.empty() && it->second.id == id &&
               mono_ms >= it->second.mono_ms && mono_ms - it->second.mono_ms < kFreshMs;
    }
};

using hui::Signal;

// A Discord image fetched through the core, decoded to RGBA (w 0: it failed).
struct Image
{
    std::string url;
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> rgba;
    std::string movie; // the file, when it moves (discord/movie.hpp); rgba is its first frame
    int frames = 1, columns = 1; // an animated sticker: a sheet of frames (discord/stickers.hpp)
    float fps = 0.0f;
};
// As the end of its address asks (screens::fit_url): cut and made small, for a live room also darkened.
void shape_picture(Image &image);

// A message as Discord sends it, read as the client reads it (for tests and captures).
Message read_message(const std::string &json_text, const std::string &my_id);
// What the client makes of the account (/api/chat), and of one event about it (/api/events). For the tests.
void read_account(Snapshot &s, const std::string &tree);
bool read_change(Snapshot &s, const std::string &event);

// A key from the console's keyboard, as the core read it (USB HID usage code,
// modifier bits, lock lights).
class Client
{
  public:
#ifdef DCORD_TEST // the PS4 port's second app
    static constexpr int kPort = 9141;
#else
    static constexpr int kPort = 9041;
#endif
    explicit Client(int port = kPort) : port_(port) {}
    ~Client();
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;

    // Where the account's last Home is kept from one start to the next: load gives it back (empty: there
    // is none), save keeps it (empty: deletes it). With it the first frame shows the account at once,
    // marked Snapshot::remembered; what the user asks for meanwhile waits for the core. Before start().
    struct Memory
    {
        std::function<std::string()> load;
        std::function<void(const std::string &)> save;
    };
    void recall(Memory memory);
    void start();
    // Queues a screen's request for the client thread.
    void submit(const Request &request);
    // Copies the latest snapshot into out when it changed since the last call.
    bool take(Snapshot &out);
    // Whether take() has something new.
    bool pending();
    // Queues a CDN image (avatar, icon) for download; take_images hands back the results.
    void want_image(const std::string &url);
    std::vector<Image> take_images();
    // A file from Discord's CDN (a voice message), now: for a thread that can wait. Empty on failure.
    std::string fetch(const std::string &url) const;
    // A GET whose answer never ends (a stream being watched): the connection, past the reply's
    // head, for the caller to read and close; -1 when the core did not answer 200.
    int open(const std::string &path) const;
    int clip(const std::string &url) const; // the same, for a video from a message
    // Keys typed on the console's keyboard since the last call, oldest first.
    // Development: raises a notice as if a DM had arrived (the toast's path, from the PC).
    void test_notice(const std::string &text);
    // PS4: which background program came with this app, to tell when an older one still runs.
    void expect_program(const std::string &build) { program_ = build; }
    // The app is the one on screen (not minimised to the home screen, not under the PS
    // menu). The core shows the PS5's own alert while it is not.
    void set_front(bool front);
    bool front() const;
    // Since the last call: how often the whole account was read, and how many changes came by themselves.
    std::pair<int, int> take_reads() { return {whole_reads_.exchange(0), changes_.exchange(0)}; }
    bool quit_wanted() const { return quit_; }

  private:
    friend struct ClientTestAccess;
    void run();
    void poll_state();
    void poll_chat();
    void poll_voice();
    bool poll_events(); // false: the core did not answer
    void poll_mentions();
    void poll_uploads(); // the files on their way, and a new screenshot
    void poll_members();
    Request members_wanted_; // guild_id "" when no list is on screen
    long members_version_ = 0;
    std::int64_t last_members_ms_ = 0;
    std::int64_t last_uploads_ms_ = 0;
    bool system_wanted_ = false; // Settings, Developer is open
    std::int64_t last_system_ms_ = 0;
    void poll_system();
    bool uploading_ = false;
    std::string program_;
    void handle(const Request &request);
    void enqueue(const Request &request); // lock held by caller
    void fetch_images();
    void run_images();
    void remember();             // keeps home_ and its pictures in memory_ (client thread)
    bool from_memory() const;    // the remembered Home still stands in for the live one (lock held)
    bool waits(const Request &request) const; // for the core, while Home is remembered (lock held)
    Memory memory_;
    std::map<std::string, std::string> kept_pictures_; // of the remembered Home, by address (guarded by mutex_)
    std::int64_t recalled_ms_ = 0;                     // when it came up
    std::string home_;                                 // Home as it is now, to be kept; its pictures' addresses
    std::vector<std::string> home_pictures_;
    std::int64_t home_ms_ = 0, remember_ms_ = 0;       // when to make it again; when to keep it
    bool forget_ = false, was_front_ = true;           // signed out: delete it
    void run_events();
    void publish(); // marks the snapshot changed (lock held by caller)
    std::int64_t monotonic_ms() const;
    const std::string &expected_version() const;

    const int port_;
    pthread_t thread_{};
    // Download images apart from polling, so neither waits; several, as each picture is
    // a TLS fetch of its own in the core (a picker full of server emoji).
    pthread_t image_threads_[4]{};
    pthread_t events_thread_{}; // holds a long poll open: messages arrive as they are sent
    bool events_started_ = false;
    bool started_ = false;
    int images_started_ = 0;
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    Snapshot snapshot_;    // guarded by mutex_
    std::atomic<std::uint64_t> version_{0};
    std::uint64_t taken_ = 0; // of the interface's thread
    std::deque<Request> queue_; // what the core answers itself
    Signal wake_;               // the client thread: a request, or a poll due now
    Signal events_wake_, images_wake_;
    // What waits for Discord, apart from the polling and from each other: the history on
    // screen, what the user sends (in order), and history fetched ahead (with the mentions).
    enum { kHistory, kSends, kAhead, kLanes };
    struct Lane
    {
        Client *self = nullptr;
        std::deque<Request> queue; // guarded by mutex_
        Signal wake;
        pthread_t thread{};
        bool started = false;
    } lanes_[kLanes];
    void run_lane(Lane &lane);
    Request open_; // the last open_channel: the chat on screen (guarded by mutex_)
    std::uint64_t core_session_ = 0; // last /api/state account/sign-in generation
    bool core_session_known_ = false;
    std::atomic<unsigned> account_{0}; // grows when the account's data is reset
    std::deque<std::string> image_queue_; // guarded by mutex_
    std::vector<Image> images_;           // guarded by mutex_
    std::atomic<long> events_next_{-1}; // -1: skip the backlog on first contact
    std::atomic<std::int64_t> last_chat_ms_{0}; // zeroed for a refresh now
    std::atomic<bool> chat_dirty_{false};        // an event changed the tree: refresh within a second
    // The tree's version the snapshot was built from (/api/chat?v=, 304 while it holds); -1
    // whenever the snapshot's account part was dropped, so the next poll gets it whole.
    std::atomic<long long> chat_version_{-1};
    std::int64_t chat_cost_ms_ = 0; // what the last tree took: a big account is asked for less often
    std::int64_t whole_ms_ = 0;     // when the whole account is read again, also with nothing new
    std::atomic<int> whole_reads_{0}, changes_{0}; // of the account, for the log
    std::atomic<bool> chat_behind_{false}; // the tree changed without an event: refresh within half a second
    long events_tree_ = -1;                // the tree's version the events thread knows of
    std::int64_t handled_ms_ = 0;          // when the last request was carried out
    std::int64_t voice_applied_ms_ = 0;
    std::atomic<std::int64_t> last_mentions_ms_{0};
    std::int64_t last_voice_ms_ = 0; // a voice command zeroes it: the state comes back at once
    std::uint64_t notice_seq_ = 0; // Notice::seq, under mutex_
    std::uint64_t voice_seq_ = 0;  // Snapshot::voice_seq, under mutex_
    std::uint64_t bt_connect_seq_ = 0; // Snapshot::bt_connect.seq, under mutex_
    BannerFreshness banner_freshness_; // guarded by mutex_
    std::int64_t (*steady_clock_)() = nullptr; // test hook; null uses steady_ms()
    std::string bundled_version_override_;     // test hook; empty uses bundled_version()
    std::atomic<bool> quit_{false}; // a quit request went through: the app closes
    std::string browser_error_;
    std::string key_error_; // client thread only; retained across state polls
    CoreConnection core_connection_; // startup handoff and established-core failures (client thread)
    bool been_ready_ = false;  // signed in and connected once this launch (same account)
    bool signing_out_ = false; // signed out: "Signing out..." until the next core is at the QR
    std::string start_error_;     // why /api/update/start was refused (client thread)
    bool update_checked_ = false; // the launch-time check was queued (once)
    bool replaced_core_ = false; // an older running core accepted quit (once per launch)
    bool replacing_core_ = false; // core replacement quit retries in progress (client thread)
    std::string replaced_version_; // the version it reported (client thread)
    std::int64_t replaced_ms_ = 0;
    std::int64_t replacement_retry_ms_ = 0;
    std::string replacement_candidate_;
    bool replacement_abandoned_ = false; // stop automatic quit retries for this launch
    bool voice_known_ = false;   // /api/voice answered once: "not in a call" is the core's word
    bool prefetched_ = false; // recent conversations' history asked for once after sign-in
    std::atomic<bool> ready_{false}; // read by the image thread too
};

// Queues an owned worker to start the bundled core if nothing answers. Before the display and
// fonts open: a half-updated folder whose UI cannot load must still start the core that finishes
// the swap.
void ensure_core();

} // namespace discord
