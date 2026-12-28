// SPDX-License-Identifier: AGPL-3.0-or-later
// The background program: the app's Discord core (live connection, local API, calls).
// It keeps running while a game freezes the app, so neither the connection nor the call drops.
//
// On screen, the call's sound goes to the app. In a game it goes to the plugin in the game
// (voice_inject.c), through two files; for the voice engine that link is dcord's "relay"
// (src/voice_relay.h), which has priority over the app while it is connected.
//
// GoldHEN runs the program on a thread of ScePartyDaemon, a system process: exit() would close
// that one and freeze the console. main returns only when a newer version comes (POST /api/leave),
// after all our threads have ended (guest.h).
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "broadcast.h"
#include "app_core.h"
#include "files.h"
#include "../app_user.h"
#include "game.h"
#include "guest.h"
#include "heap.h"
#include "keys.h"
#include "../meter.h"
#include "leaving.h"
#include "log.h"
#include "notify.h"
#include "playing.h"
#include "prefs.h"
#include "report.h"
#include "system_look.h"
#include "tls.h"
#include "voice.h"
#include "voice_audio.h"
#include "voice_relay.h"
#include "web.h"

extern void mic_upsample(const int16_t *in, size_t n, int16_t *out); // 16 -> 48 kHz

#ifdef __ORBIS__
#include <ps4/kernel.h>
#include <sys/sysctl.h>
// OpenSSL (DAVE) takes its random numbers from here.
int getentropy(void *out, size_t n)
{
    int mib[2] = {CTL_KERN, KERN_ARND};
    for (size_t at = 0; at < n;) {
        size_t part = n - at < 256 ? n - at : 256;
        if (sysctl(mib, 2, (char *)out + at, &part, NULL, 0) != 0 || part == 0)
            return -1;
        at += part;
    }
    return 0;
}
int sceUserServiceInitialize(void *);
int sceUserServiceGetForegroundUser(int *);
#endif

#define API_PORT DCORD_PORT(9041)
#ifndef RELAY_PORT // the test has another engine
#define RELAY_PORT VOICE_RELAY_PORT
#endif
#define PLUGIN "/data/voice_inject" DCORD_SPACE ".prx"
#ifdef DCORD_TEST
#define OTHER_PORT 9041 // where the first app's program answers
#endif

// As in voice_inject.c: a uint32 write position, then 64 grains.
#define RING 64
#define GRAIN 256
#define PLAY_BYTES (GRAIN * 4) // stereo, 48 kHz
#define MIC_BYTES (GRAIN * 2)  // mono, 16 kHz
#define MIC_AT_ONCE 2          // fit in one relay frame
_Static_assert(MIC_AT_ONCE * 3 * GRAIN * 2 <= VOICE_RELAY_MAX, "frame too large");

static int play_fd = -1, relay_fd = -1, mic_granted;
static uint32_t play_pos;
static int16_t accum[2 * (GRAIN - 1 + VOICE_RELAY_MAX / 4)]; // what is left of the last frame + the largest frame
static unsigned accum_pos;                                    // stereo pairs
static voice_relay_parser parser;
static unsigned stat_play, stat_mic, stat_mic_peak;
static int64_t played_ms; // the last frame from the engine
static atomic_int stop;

// ---- mute and deafen from the game
// The plugin counts the combinations that were held; here the state changes and is confirmed: two
// beeps (falling = off, rising = on) and a notification.

static int keys_fd = -1;
static keys_shared keys;
static double beep_hz[2], beep_phase;
static int beep_at = -1; // samples since the start; -1 = silent
#define BEEP_LEN 3600    // 75 ms each

static void beep(double first, double second)
{
    beep_hz[0] = first, beep_hz[1] = second;
    beep_at = 0, beep_phase = 0;
}

// Adds the beep over n stereo pairs.
static void beep_into(int16_t *pcm, unsigned n)
{
    for (unsigned i = 0; i < n && beep_at >= 0; i++) {
        const int in = beep_at % BEEP_LEN;
        const double edge = fmin(1.0, fmin(in, BEEP_LEN - in) / 240.0); // no click at the ends
        beep_phase += beep_hz[beep_at / BEEP_LEN] * 6.283185307179586 / 48000.0;
        const int add = (int)(sin(beep_phase) * edge * 4200.0);
        for (int c = 0; c < 2; c++) {
            const int v = pcm[2 * i + c] + add;
            pcm[2 * i + c] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        if (++beep_at == 2 * BEEP_LEN) beep_at = -1;
    }
}

// The combinations from Settings reach the plugin through the file; written only when they change.
static void keys_config(void)
{
    const keys_shared now = {{(uint32_t)prefs_get("mute_combo"), (uint32_t)prefs_get("deafen_combo")},
                             (uint32_t)prefs_get("combo_hold") * 100, {0, 0}};
    if (keys_fd < 0 || memcmp(&now, &keys, offsetof(keys_shared, presses)) == 0) return;
    memcpy(&keys, &now, offsetof(keys_shared, presses));
    pwrite(keys_fd, &keys, offsetof(keys_shared, presses), 0);
}

static void keys_poll(void)
{
    uint32_t presses[2];
    if (keys_fd < 0 || pread(keys_fd, presses, sizeof presses, offsetof(keys_shared, presses)) != sizeof presses) return;
    const int mute_key = presses[0] != keys.presses[0], deaf_key = presses[1] != keys.presses[1];
    if (!mute_key && !deaf_key) return;
    memcpy(keys.presses, presses, sizeof presses);
    int mute, deaf;
    voice_flags(&mute, &deaf);
    if (deaf_key) deaf = !deaf;
    else mute = !mute;
    if (voice_set_flags(deaf_key ? -1 : mute, deaf_key ? deaf : -1) != 0) return;
    LOG("game: from the controller, %s", deaf_key ? (deaf ? "deafen" : "undeafen") : mute ? "mute" : "unmute");
    if (deaf_key) beep(deaf ? 440 : 330, deaf ? 330 : 440);
    else beep(mute ? 620 : 440, mute ? 440 : 620);
    notify_system("Dcord", deaf_key ? (deaf ? "Deafened: you don't hear the call" : "You hear the call again")
                                    : mute ? "Microphone muted" : "Microphone on", NULL);
}

// ---- the sound, between the engine and the plugin

static void play_grains(const void *pcm, unsigned n)
{
    const uint32_t before = play_pos;
    while (n) { // up to the end of the ring, then the rest
        const unsigned room = RING - play_pos % RING, k = n < room ? n : room;
        if (pwrite(play_fd, pcm, k * PLAY_BYTES, 4 + (off_t)(play_pos % RING) * PLAY_BYTES) != (ssize_t)(k * PLAY_BYTES)) break;
        pcm = (const char *)pcm + k * PLAY_BYTES;
        play_pos += k, n -= k;
    }
    if (play_pos != before) pwrite(play_fd, &play_pos, 4, 0);
}

static void mic_grains(const int16_t *pcm, unsigned n)
{
    for (unsigned i = 0; i < n * GRAIN; i++) {
        unsigned v = (unsigned)abs(pcm[i]);
        if (v > stat_mic_peak) stat_mic_peak = v;
    }
    struct { uint8_t header[4]; int16_t pcm[MIC_AT_ONCE * 3 * GRAIN]; } out;
    mic_upsample(pcm, n * GRAIN, out.pcm);
    const unsigned size = n * 3 * GRAIN * 2;
    voice_relay_header(out.header, 'M', 0, size);
    send(relay_fd, &out, sizeof out.header + size, MSG_NOSIGNAL);
}

static void mic_pump(const char *path)
{
    static int fd = -1;
    static uint32_t pos;
    static unsigned tries;
    if (fd < 0) { // the plugin creates it
        if (tries++ % 20 || (fd = open(path, O_RDONLY)) < 0)
            return;
        if (pread(fd, &pos, 4, 0) != 4) pos = 0;
    }
    uint32_t end;
    if (pread(fd, &end, 4, 0) != 4) return;
    if (end - pos > RING / 2) pos = end; // fell behind, or the plugin restarted
    stat_mic += end - pos;
    if (!mic_granted) pos = end; // muted: no need to read it
    while (pos != end) {
        int16_t pcm[MIC_AT_ONCE * GRAIN];
        unsigned n = end - pos, room = RING - pos % RING;
        if (n > room) n = room;
        if (n > MIC_AT_ONCE) n = MIC_AT_ONCE;
        if (pread(fd, pcm, n * MIC_BYTES, 4 + (off_t)(pos % RING) * MIC_BYTES) == (ssize_t)(n * MIC_BYTES))
            mic_grains(pcm, n);
        pos += n;
    }
}

// Frames from the engine: P (playback) and C (who may send the microphone).
static int on_frame(void *ctx, uint8_t type, uint8_t flags, const uint8_t *data, unsigned n)
{
    (void)ctx;
    if (type == 'C' && n == 4) {
        mic_granted = !!(flags & 2);
        if (!mic_granted) { // the engine waits for the confirmation before it gives the microphone again
            uint8_t ack[8];
            voice_relay_header(ack, 'A', 0, 4);
            memcpy(ack + 4, data, 4);
            send(relay_fd, ack, sizeof ack, MSG_NOSIGNAL);
        }
    } else if (type == 'P' && !(n & 3)) {
        memcpy(accum + accum_pos * 2, data, n);
        beep_into(accum + accum_pos * 2, n / 4);
        played_ms = tls_now_ms();
        accum_pos += n / 4;
        const unsigned whole = accum_pos / GRAIN, at = whole * GRAIN;
        play_grains(accum, whole);
        stat_play += whole;
        accum_pos -= at;
        memmove(accum, accum + at * 2, accum_pos * 4);
    }
    return 1;
}

static void relay_close(void)
{
    if (relay_fd >= 0) close(relay_fd), bc_call_moved();
    relay_fd = -1;
    mic_granted = 0;
    accum_pos = 0;
    parser = (voice_relay_parser){0};
}

static int relay_open(void)
{
    char hello[66] = {'@', VOICE_RELAY_VERSION}, ok[2] = "";
    memcpy(hello + 2, core_key_text(), 64);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(RELAY_PORT)};
    a.sin_len = sizeof a;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct timeval tv = {.tv_sec = 1};
    relay_close();
    relay_fd = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(relay_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (relay_fd >= 0 && connect(relay_fd, (struct sockaddr *)&a, sizeof a) == 0 &&
        send(relay_fd, hello, sizeof hello, MSG_NOSIGNAL) == sizeof hello &&
        recv(relay_fd, ok, 2, MSG_WAITALL) == 2 && memcmp(ok, "OK", 2) == 0)
        return 0;
    LOG("game: the voice engine refuses the link (%d)", errno);
    relay_close();
    return -1;
}

// ---- where the user is

typedef struct {
    console_state console;
    int64_t looked;      // when we last looked
    int64_t since, last; // since when the game runs, when we last saw it
    int plugin;          // 0 not yet, 1 in the game, -1 it did not load
    int64_t loaded, wait; // when it loaded, how long we wait before
    int64_t sound, listened, steady; // the game's last sound, when we listened, since when it plays without a break
    int explained;       // the log says why the plugin waits
    int reports;         // the game's older crash reports; -1 if already noted
    int carrying;        // the call was heard in the game since the app left the screen
} game_state;

#ifndef GAME_LOADING_MS
#define GAME_LOADING_MS 5000 // at least this long; see also sounding()
#endif
#ifndef GAME_DIED_MS
#define GAME_DIED_MS 60000
#endif
#ifndef SOUND_STEADY_MS
#define SOUND_STEADY_MS 2000
#endif
#ifndef SILENT_GAME_MS
#define SILENT_GAME_MS 45000 // the game may play nothing in its menu
#endif

// While the game sets up its memory the plugin can bring it down: GTA V crashed with it loaded at 5 s.
// Once it plays sound it is past that (12 starts out of 12).
static int sounding(game_state *g, int64_t t)
{
    if (t - g->listened < 250) return 0;
    g->listened = t;
    const int64_t last = game_last_sound(&g->console);
    if (last < 0) {
        if (!g->explained && t - g->since >= 20000)
            LOG("game: %s (%s, %d with this title) %s after 20 s: the plugin waits for that", g->console.title, g->console.name, g->console.processes,
                last == -2 ? "has not loaded the sound library" : "has not started its sound"), g->explained = 1;
        return 0;
    }
    if (last == 0 || last == g->sound || !g->sound) g->steady = t; // silent
    g->sound = last;
    return t - g->steady >= SOUND_STEADY_MS || t - g->since >= SILENT_GAME_MS;
}

// How many crash reports the game has: the console creates <title>_<time> while the game is still listed.
// A game closed by the user has none.
static char reports_path[256];
static char titles_path[256]; // the games' names (src/playing.c)
static int reports(const char *title)
{
    int n = 0;
    DIR *d = opendir(reports_path);
    for (struct dirent *e; d && (e = readdir(d));) n += strncmp(e->d_name, title, strlen(title)) == 0;
    if (d) closedir(d);
    return n;
}

// Games that crashed after the plugin, one line each time: next time we wait longer for them.
static char careful_path[256];
static int strikes(const char *title)
{
    char line[32];
    int n = 0;
    FILE *f = fopen(careful_path, "r");
    while (f && fgets(line, sizeof line, f)) n += strncmp(line, title, strlen(title)) == 0;
    if (f) fclose(f);
    return n;
}
static void strike(const char *title)
{
    FILE *f = fopen(careful_path, "a");
    if (f) fprintf(f, "%s\n", title), fclose(f);
    LOG("game: %s crashed after the plugin; waiting longer next time", title);
}

static void look_at_game(game_state *g, int64_t t)
{
    const console_state before = g->console;
    console_look(&g->console);
    g->looked = t;
    if (g->console.game != before.game) {
        g->since = g->steady = t;
        g->plugin = 0;
        g->sound = 0;
        g->explained = 0;
        const int bad = g->console.game ? strikes(g->console.title) : 0;
        g->wait = bad ? (bad > 1 ? 60000 : 20000) : GAME_LOADING_MS;
        LOG("game: %s", g->console.game ? g->console.title : "none");
        files_title(g->console.game ? g->console.title : ""); // its screenshots appear there
        playing_set(g->console.game ? g->console.title : "", titles_path);
        if (g->console.game) web_forget_images(); // the app is frozen, and the game wants the memory
    }
    if (!g->console.game) return;
    g->last = t;
    if (g->plugin > 0 && g->reports >= 0 && t - g->loaded < GAME_DIED_MS && reports(g->console.title) > g->reports) {
        strike(g->console.title);
        g->reports = -1;
    }
}

#define APP_SILENT_MS 600    // on screen, in a call, the app asks the core every 100 ms
#define APP_IDLE_MS 3000     // and outside a call about twice a second
#define APP_CLOSED_MS 20000  // gone together with the game's start: the console closed it, not the user
#define NO_GAME_MS 60000     // between two games the call stays

// Does anyone still hear the call? app_seen: when the app last asked for something.
static int keep_call(const game_state *g, int64_t app_seen, int64_t t)
{
    if (t - app_seen < APP_SILENT_MS) return 1;
    if (g->console.game)
        return g->carrying || g->console.app_present || llabs(g->since - app_seen) < (g->console.launcher_present ? NO_GAME_MS : APP_CLOSED_MS);
    // With another home screen the PS button closes our app instead of putting it aside: the user is on the way
    // to a game, the same as between two games.
    return (g->carrying || g->console.app_present || g->console.launcher_present) && t - (g->last > app_seen ? g->last : app_seen) < NO_GAME_MS;
}

static void step(game_state *g, int64_t t)
{
    static int64_t asleep_at;
    static int was_on_screen;
    const int64_t silent = web_app_silent_ms();
    const int on_screen = silent < (voice_wanted() ? APP_SILENT_MS : APP_IDLE_MS);
    const int64_t app_seen = silent < t ? t - silent : 0;
    if (app_core_asleep()) { // "Quit": until the app starts again
        if (!asleep_at) asleep_at = t;
        relay_close();
        if (app_seen > asleep_at + 2000) app_core_wake();
        return;
    }
    asleep_at = 0;
    if (on_screen != was_on_screen) {
        LOG("game: the app %s", on_screen ? "is on the screen" : "left the screen");
        was_on_screen = on_screen;
        if (on_screen) g->carrying = 0;
        else vau_app_gone();
    }
    // Often right after the app disappears: a game starts then, or the user goes back to one.
    const int soon = !on_screen && silent < 20000;
    if (t - g->looked >= (soon ? 300 : 2000)) look_at_game(g, t);
    if (!voice_wanted() || on_screen) {
        relay_close();
        return;
    }
    if (g->looked < app_seen + APP_SILENT_MS) return; // we have not looked since it disappeared
    if (!keep_call(g, app_seen, t)) {
        LOG("game: nobody hears the call any more, leaving");
        if (!game_firmware_ok()) notify_system("Dcord", "Call ended: calls in games work only on firmware " GAME_FIRMWARE, NULL);
        relay_close();
        voice_leave();
        return;
    }
    if (g->console.game && !g->plugin && sounding(g, t) && t - g->since >= g->wait) {
        g->reports = reports(g->console.title);
        g->plugin = game_load_plugin(&g->console, PLUGIN) == 0 ? 1 : -1;
        g->loaded = t;
    }
    if (g->console.game && g->plugin > 0) {
        if (relay_fd < 0 && relay_open() == 0) {
            LOG("game: the call is heard in the game");
            bc_call_moved();
            g->carrying = 1;
        }
    } else {
        relay_close();
    }
}

// The console goes to sleep: 1000, then 500, then 300 some 15 s later, and within a second we stand still.
// After a session with calls, a stream and a game it did not (25 Dec 2026, white light for 15 minutes,
// this program still running); why is not known, and it was not the connection: that was still open when
// it did sleep. We let go of it all the same, and connect again when the console is back. Every state goes
// to the log, so the next time shows how far it came.
#ifndef POWER_MS
#define POWER_MS 1000
#endif
static void power_step(int64_t t)
{
    static int64_t looked;
    static int last = -1, working, resting;
    if (looked && t - looked < POWER_MS) return;
    looked = t;
    const int state = system_state(), before = last;
    if (state == before || state < 0) return;
    last = state;
    LOG("power: the console's state is %d", state);
    if (before < 0) { // someone just opened the app: whatever the number is, the console is on
        working = state;
        return;
    }
    if ((state == SYSTEM_SUSPENDING || state == SYSTEM_TURNING_OFF) && state != working && !app_core_asleep()) {
        resting = 1;
        app_core_rest();
        LOG("power: asked to disconnect"); // the console often stands still before it is done
    } else if (resting && state == working) {
        resting = 0;
        if (app_core_asleep()) app_core_wake();
    }
}

#ifdef OTHER_PORT
// The test app's program and the first app's are two on one account: both would show every message. Without its
// app and without a call this one makes room, but only when the other is there: alone it stays, like the first
// app's, or Discord would no longer show the game that is played (26 Dec 2026).
#ifndef ALONE_MS
#define ALONE_MS 180000
#define OTHER_LOOK_MS 30000
#endif
static int make_room(int64_t t)
{
    static int64_t born, looked;
    if (!born) born = t;
    if (voice_wanted() || t - born < ALONE_MS || web_app_silent_ms() < ALONE_MS || t - looked < OTHER_LOOK_MS) return 0;
    looked = t;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(OTHER_PORT)};
    a.sin_len = sizeof a;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int fd = socket(AF_INET, SOCK_STREAM, 0), there = fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof a) == 0;
    if (fd >= 0) close(fd);
    if (there) LOG("game: the test app is gone and the first app's program runs: leaving");
    return there;
}
#endif

static void run(const char *mic_path)
{
    static game_state game;
    static const char silence[PLAY_BYTES];
    int64_t stepped = 0, keys_at = 0, pump_at = 0, pumped_for = 0, stats = tls_now_ms();
    while (!stop && !core_leaving) {
        const int64_t t = tls_now_ms();
        power_step(t);
        if (t - stepped >= 100) {
            stepped = t;
            step(&game, t);
            static meter used;
            double percent, wakes;
            long peak;
            const heap_state heap = heap_look();
            if (meter_step(&used, t, 60000, &percent, &wakes, &peak)) {
                // The process is the console's, with threads of its own: what is ours is told apart.
                static int64_t cpu_before, wakes_before, at_before;
                int64_t cpu = 0, woke = 0;
                char own[64] = "not known";
                const int known = guest_use(&cpu, &woke);
                const double seconds = (double)(t - at_before) / 1000.0;
                if (known && at_before) snprintf(own, sizeof own, "%.2f%% and %.0f", (double)(cpu - cpu_before) / seconds / 10000.0, (double)(woke - wakes_before) / seconds);
                cpu_before = cpu, wakes_before = woke, at_before = t;
                LOG("use: %.2f%% of one core, %.0f wake-ups/s, of them ours %s; memory at most %ld MB, of it ours %.1f now, %.1f at most, %u refused; %s, call %s", percent, wakes, own,
                    peak / 1024, (double)heap.held / (1 << 20), (double)heap.most / (1 << 20), heap.refused,
                    game.console.game ? game.console.title : web_app_silent_ms() < APP_IDLE_MS ? "in the app" : "nothing on screen", voice_wanted() ? "yes" : "no");
            }
            keys_config();
#ifdef OTHER_PORT
            if (make_room(t)) app_core_leave(-1);
#endif
        }
        if (relay_fd < 0) {
            usleep(voice_wanted() ? 50000 : 250000); // without a call nothing here is urgent
            continue;
        }
        struct pollfd p = {.fd = relay_fd, .events = POLLIN};
        // The engine sends, and takes the microphone, every 20 ms. We read it once, right before: 15 ms
        // after it sent.
        const int64_t wait = pump_at - t;
        if (poll(&p, 1, wait < 0 ? 0 : wait > 20 ? 20 : (int)wait) > 0) {
            uint8_t buf[4096];
            ssize_t n = recv(relay_fd, buf, sizeof buf, MSG_DONTWAIT);
            if (n <= 0 || !voice_relay_feed(&parser, buf, (size_t)n, on_frame, NULL)) {
                LOG("game: lost the link to the engine");
                relay_close();
                continue;
            }
            if (played_ms > pumped_for) { // a new frame from the engine
                pumped_for = played_ms;
                pump_at = played_ms + 15;
            }
        }
        if (tls_now_ms() < pump_at) continue;
        pump_at = t + 25; // if the engine stops sending
        mic_pump(mic_path);
        if (t - keys_at >= 35) keys_at = t, keys_poll();
        if (beep_at >= 0 && t - played_ms > 60) { // when deafened the engine is silent: the beep goes alone, all at once
            enum { WHOLE = 2 * BEEP_LEN / GRAIN + 1 };
            _Static_assert(WHOLE <= RING / 2, "the plugin would skip over it");
            static int16_t alone[WHOLE * 2 * GRAIN];
            const unsigned left = (unsigned)(2 * BEEP_LEN - beep_at + GRAIN - 1) / GRAIN;
            memset(alone, 0, sizeof alone);
            beep_into(alone, left * GRAIN);
            play_grains(alone, left);
        }
        if (t - stats >= 5000) {
            stats = t;
            LOG("game: 5 s: %u grains played, microphone %u, peak %u", stat_play, stat_mic, stat_mic_peak);
            if (!stat_play) play_grains(silence, 1); // the plugin keeps the microphone open only while we write
            stat_play = stat_mic = stat_mic_peak = 0;
        }
    }
}

// ---- the start

#ifdef __ORBIS__
// The plugin comes inside this program: always the same version, and nothing to copy by hand.
__asm__(".section .rodata.plugin,\"a\"\n.global plugin_start, plugin_end\n"
        "plugin_start: .incbin \"build/prx" DCORD_SPACE "/voice_inject.prx\"\nplugin_end:\n.previous\n");
extern const char plugin_start[], plugin_end[];
static void install_plugin(void)
{
    const size_t size = (size_t)(plugin_end - plugin_start);
    char *have = malloc(size + 1);
    int fd = open(PLUGIN, O_RDONLY);
    const ssize_t n = fd >= 0 && have ? read(fd, have, size + 1) : -1;
    if (fd >= 0) close(fd);
    const int same = n == (ssize_t)size && memcmp(have, plugin_start, size) == 0;
    free(have);
    if (same) return;
    fd = open(PLUGIN ".new", O_WRONLY | O_CREAT | O_TRUNC, 0777);
    const int ok = fd >= 0 && write(fd, plugin_start, size) == (ssize_t)size && fchmod(fd, 0777) == 0;
    if (fd >= 0) close(fd);
    LOG("game: plugin %s", ok && rename(PLUGIN ".new", PLUGIN) == 0 ? "installed" : "not installed");
}
#endif

// Until it returns nothing is given up: whatever still runs keeps its memory, however long it takes.
static void leave(void)
{
    const int64_t start = tls_now_ms();
    const int told = app_core_told();
    relay_close();
    app_core_stop();
    app_core_end();
    int left = guest_wait(15000, told);
    LOG("END after %d ms, %d threads still at work", (int)(tls_now_ms() - start), left);
    log_close(); // the next program writes there
    while (left) left = guest_wait(1000, told);
    guest_forget(told);
}

#ifdef __ORBIS__
int sceKernelHasNeoMode(void);
static void describe_console(char *out, size_t cap)
{
    const uint32_t v = kernel_get_fw_version(); // 0x14020001
    snprintf(out, cap, "firmware %x.%02x, %s", v >> 24, v >> 16 & 0xff, sceKernelHasNeoMode() ? "PS4 Pro" : "PS4");
}
#endif

static uid_t host;
static char session_dir[256];
// The session belongs to the app, a different user than the host process. The rights are those of the
// whole process, so only while a file is being opened.
static void as_app(int on)
{
    if (on) app_user_enter(session_dir, "token");
    else seteuid(host);
}

#ifndef __ORBIS__
static void on_signal(int s)
{
    (void)s;
    stop = 1;
}
#endif

int main(int argc, char **argv)
{
    const char *root = argc > 1 ? argv[1] : "/data"; // another folder only in the tests on the Mac
    char log_path[256], before[256], play[256], mic[256], prefs[256], key[280];
    snprintf(log_path, sizeof log_path, "%s/ps4-discord" DCORD_SPACE "-background.txt", root);
    snprintf(before, sizeof before, "%s/ps4-discord" DCORD_SPACE "-background-before.txt", root);
    snprintf(play, sizeof play, "%s/ps4-discord" DCORD_SPACE "-voice.pcm", root);
    snprintf(mic, sizeof mic, "%s/ps4-discord" DCORD_SPACE "-mic.pcm", root);
    snprintf(prefs, sizeof prefs, "%s/ps4-discord" DCORD_SPACE "-ui", root);
    snprintf(careful_path, sizeof careful_path, "%s/ps4-discord" DCORD_SPACE "-crashed.txt", root);
    snprintf(reports_path, sizeof reports_path, "%s/sce_coredumps", root);
    snprintf(titles_path, sizeof titles_path, "%s", argc > 1 ? root : "/system_data/priv/appmeta");
    snprintf(session_dir, sizeof session_dir, "%s/ps4-discord", root);
    snprintf(key, sizeof key, "%s/core" DCORD_SPACE ".key", session_dir);
    // The port is also the lock: while another copy holds it we do not start (no threads before this).
    const int api = app_core_listen(API_PORT);
    if (api < 0) return 0;
    rename(log_path, before); // when the console hangs, what happened is in the log of the run that hung
    if (log_init(log_path, "ms") != 0) {
        close(api);
        return 1;
    }
    // At the same address as the one before it: that one's memory went back to the system.
    LOG("START core at %p%s", (void *)main, game_firmware_ok() ? "" : ", no calls in games: made for firmware " GAME_FIRMWARE);
    int user = 0;
#ifdef __ORBIS__
    install_plugin();
    sceUserServiceInitialize(NULL);
    sceUserServiceGetForegroundUser(&user);
#else
    signal(SIGINT, on_signal);
#endif
    host = geteuid();
    static const char empty[4 + RING * PLAY_BYTES];
    play_fd = open(play, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (play_fd < 0 || write(play_fd, empty, sizeof empty) != sizeof empty)
        LOG("game: cannot write the sound (%d)", errno); // no calls in games; the rest works
    char shared[256];
    snprintf(shared, sizeof shared, "%s/" KEYS_FILE, root);
    keys_fd = open(shared, O_RDWR | O_CREAT | O_TRUNC, 0666);
    if (keys_fd < 0 || fchmod(keys_fd, 0666) != 0 || write(keys_fd, &keys, sizeof keys) != sizeof keys)
        LOG("game: the combinations do not reach the plugin (%d)", errno);
    // The line under the game in Discord's status. game_firmware_ok() is this firmware and no other, so
    // on any other console we say nothing rather than guess.
    if (game_firmware_ok()) playing_set_firmware(GAME_FIRMWARE);
    app_core_resident(as_app);
    app_core_system = system_json;
#ifdef __ORBIS__
    report_console = describe_console;
#endif
    if (app_core_start(session_dir, prefs, user, key) != 0) {
        LOG("END the core does not start");
        close(api);
        return 1;
    }
    app_core_serve(api, API_PORT);
    // The app compares it with the one in its package (assets/ingame.txt, made from this string).
    static const char build[] = "DCORD-BUILD " __DATE__ " " __TIME__;
    files_program = build + sizeof "DCORD-BUILD " - 1;
    files_start(argc > 1 ? argv[1] : "");
    run(mic);
    leave();
    return 0;
}
