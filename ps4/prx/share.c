// SPDX-License-Identifier: AGPL-3.0-or-later
// What Go Live shows (src/broadcast.h), in one of two ways (Settings, "How the screen is shared"):
//   0  the console's own encoder takes the picture on its way to the television (venc.c): all that is on the screen;
//   1  the plugin copies the game's picture (voice_inject.c) and the processor compresses it with x264: only games.
// The pictures go to src/stream.c, which sends them to Discord.
// The sound comes from the console's own mix, for both (sound.c).
#include "share_file.h"
#include "venc.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <x264.h>

#include "broadcast.h"
#include "chat.h"
#include "leaving.h"
#include "log.h"
#include "prefs.h"
#include "share.h"
#include "sound.h"
#include "stream.h"
#include "tls.h"

enum { SCREEN, GAME };
enum { FPS = 30, SILENT_MS = 6000, OPEN_MS = 3000, NO_GAME_MS = 1500 };

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ended = PTHREAD_COND_INITIALIZER;
static int want, running; // running: the thread below
static char state[16] = "off", error[200];
static int width = 1280, height = 720, rate = FPS; // asked for, then what it is
static int seen_fps, seen_kbps; // counted: what really goes out
static const char *note = "";
static const bc_sink *_Atomic sink;
static atomic_int key;
static char file[256] = "/data/" SHARE_FILE;

void share_folder(const char *folder) { snprintf(file, sizeof file, "%s/" SHARE_FILE, folder); }

static int going(void)
{
    pthread_mutex_lock(&lock);
    const int on = want && !core_leaving;
    pthread_mutex_unlock(&lock);
    return on;
}
static void live(int w, int h, int fps, const char *say)
{
    pthread_mutex_lock(&lock);
    width = w, height = h, rate = fps, note = say;
    if (want) snprintf(state, sizeof state, "live");
    pthread_mutex_unlock(&lock);
}

// Every 5 s, for the log: how many pictures went out and what one costs. Every 2 s, for the user: how many, how big.
typedef struct { int64_t since, busy_us; unsigned pictures; uint64_t bytes; int64_t shown_at; unsigned shown_pictures; uint64_t shown_bytes; } tally;
static void give(tally *t, const char *way, const uint8_t *picture, size_t n, int64_t us, const share_head *h)
{
    const bc_sink *const to = sink;
    if (to) to->video(picture, n, 0);
    const int64_t now = tls_now_ms();
    if (!t->since) {
        t->since = t->shown_at = now; // the first one starts the clock and is not counted
        return;
    }
    t->pictures++, t->bytes += n, t->busy_us += us, t->shown_pictures++, t->shown_bytes += n;
    if (now - t->shown_at >= 2000) {
        const int64_t ms = now - t->shown_at;
        pthread_mutex_lock(&lock);
        seen_fps = (int)((t->shown_pictures * 1000 + ms / 2) / ms), seen_kbps = (int)((int64_t)t->shown_bytes * 8 / ms / 100 * 100);
        pthread_mutex_unlock(&lock);
        t->shown_at = now, t->shown_pictures = 0, t->shown_bytes = 0;
    }
    if (now - t->since < 5000) return;
    char more[120] = "";
    if (h) snprintf(more, sizeof more, "; in the game, the last one: copied in %.1f ms, halved %.1f, written %.1f", h->copy_us / 1000.0, h->half_us / 1000.0, h->write_us / 1000.0);
    LOG("share: %s, %.1f pictures a second, %.1f ms each, %llu kbit/s%s", way, t->pictures * 1000.0 / (double)(now - t->since),
        (double)t->busy_us / 1000.0 / t->pictures, (unsigned long long)(t->bytes * 8 / (uint64_t)(now - t->since)), more);
    t->since = now, t->pictures = 0, t->bytes = 0, t->busy_us = 0;
}
static int kbps(int lines, int fps)
{
    const int asked = prefs_get("golive_bitrate"); // 0: recommended
    if (asked) return (asked + 1) * 1000;
    return (lines >= 720 ? 4000 : lines >= 540 ? 2500 : 1200) * (fps > 30 ? 3 : 2) / 2;
}
static int wanted_lines(void)
{
    static const int lines[] = {720, 720, 540, 360}; // golive_size: 0 is Auto
    return lines[prefs_get("golive_size") & 3];
}
static int wanted_fps(void) // golive_fps: 0 is Auto, what Discord gives the account; above 30 it asks for Nitro
{
    const int asked = prefs_get("golive_fps");
    return asked ? (asked == 1 ? 30 : 60) : chat_nitro_streams() ? 60 : 30;
}

// ---- 0: the console's encoder

// Opens it and waits for the first picture. The console needs a moment to draw for it, and then the encoder has given
// up already: so again, for a while. The size of the picture, 0 to stop, -1 for no.
static int first_picture(uint8_t *picture, int lines, int fps, char *why, size_t cap)
{
    const int64_t from = tls_now_ms();
    int tries = 0;
    const int drawn = venc_screen(lines, fps); // a no is not the end: someone else may have it on
    if (drawn < 0) LOG("share: the console does not draw for the encoder: 0x%x", (unsigned)drawn);
    do {
        if (tries++) usleep(200000);
        int n = venc_open(lines, fps, kbps(lines, fps), why, cap);
        while (n >= 0 && going() && tls_now_ms() - from < OPEN_MS) {
            if ((n = venc_next(picture)) > 0) {
                LOG("share: the encoder's first picture, %d bytes, after %d ms, try %d", n, (int)(tls_now_ms() - from), tries);
                return n;
            }
            if (!n) usleep(2000);
        }
        venc_close();
    } while (going() && tls_now_ms() - from < OPEN_MS);
    venc_screen(0, 0);
    return going() ? -1 : 0;
}

static int from_screen(char *why, size_t cap)
{
    uint8_t *const picture = malloc(VENC_MOST);
    if (!picture) return snprintf(why, cap, "Not enough memory."), -1;
    const int lines = wanted_lines();
    int fps = wanted_fps(), rc = 0, swapped = 0, seen = 0;
    tally t = {0};
    while (going()) {
        int n = first_picture(picture, lines, fps, why, cap);
        if (n < 0 && !swapped++) { // the other rate comes from another output of the console
            LOG("share: nothing at %d, trying %d", fps, fps > 30 ? 30 : 60);
            fps = fps > 30 ? 30 : 60;
            continue;
        }
        if (n < 0) {
            if (!why[0]) snprintf(why, cap, "The PS4's encoder %s. Try the other method in Settings.", seen ? "stopped" : "gives no picture");
            rc = -1;
            break;
        }
        if (!n) break;
        live(venc_width(lines), lines, fps, "");
        seen = 1, swapped = 0, why[0] = 0;
        for (int64_t last = tls_now_ms(), from = last; going() && n >= 0;) {
            if (n > 0) last = tls_now_ms(), give(&t, "the PS4's encoder", picture, (size_t)n, (last - from) * 1000, NULL);
            else usleep(2000);
            if (atomic_exchange(&key, 0)) venc_key();
            from = tls_now_ms();
            n = from - last > SILENT_MS ? -1 : venc_next(picture);
        }
        venc_close();
        venc_screen(0, 0);
        if (going()) LOG("share: the encoder stopped, again"); // a game that starts can take the output away
    }
    free(picture);
    return rc;
}

// ---- 1: the game's picture, through the plugin

static void x264_says(void *unused, int level, const char *f, va_list a)
{
    (void)unused, (void)level;
    char line[200];
    vsnprintf(line, sizeof line, f, a);
    LOG("x264: %s", line);
}
static x264_t *x264_start(int w, int h, int bits)
{
    x264_param_t p;
    if (x264_param_default_preset(&p, "ultrafast", "zerolatency") < 0) return NULL;
    p.i_width = w, p.i_height = h, p.i_csp = X264_CSP_NV12;
    p.i_fps_num = FPS, p.i_fps_den = 1;
    p.b_vfr_input = 0;
    p.i_threads = 2, p.b_sliced_threads = 1; // both halves of a picture at once: nothing waits for the next one
    p.i_keyint_max = X264_KEYINT_MAX_INFINITE; // a key picture when Discord asks for one
    p.b_repeat_headers = 1, p.b_annexb = 1;
    p.rc.i_rc_method = X264_RC_ABR;
    p.rc.i_bitrate = p.rc.i_vbv_max_bitrate = bits;
    p.rc.i_vbv_buffer_size = bits / 2;
    p.vui.i_colorprim = p.vui.i_transfer = p.vui.i_colmatrix = 1; // BT.709, as shot_half makes it
    p.pf_log = x264_says, p.i_log_level = X264_LOG_WARNING;
    if (x264_param_apply_profile(&p, "baseline") < 0) return NULL;
    return x264_encoder_open(&p);
}
static const char *plugin_says(uint32_t s)
{
    switch (s) {
    case SHARE_NO_PORT: return "The game's screen was not found.";
    case SHARE_NO_PICTURE: return "The game's picture cannot be read.";
    case SHARE_NO_GRAPHICS: return "The game has no graphics library we know.";
    case SHARE_NO_MEMORY: return "The game leaves no memory for the picture.";
    case SHARE_NO_COPY: return "The graphics chip did not copy the picture.";
    case SHARE_ODD: return "The game's picture has a size or colours we cannot use.";
    default: return NULL;
    }
}

// What viewers get while no game is on the screen: the words, on grey.
static void waiting_picture(uint8_t *nv12)
{
    static const char words[] = "WAITING FOR A GAME";
    static const struct { char c; uint8_t row[7]; } letters[] = { // 5 x 7, the left dot is 16
        {'A', {14, 17, 17, 31, 17, 17, 17}}, {'E', {31, 16, 16, 30, 16, 16, 31}}, {'F', {31, 16, 16, 30, 16, 16, 16}}, {'G', {14, 17, 16, 23, 17, 17, 14}},
        {'I', {14, 4, 4, 4, 4, 4, 14}},      {'M', {17, 27, 21, 21, 17, 17, 17}}, {'N', {17, 25, 21, 19, 17, 17, 17}}, {'O', {14, 17, 17, 17, 17, 17, 14}},
        {'R', {30, 17, 17, 30, 20, 18, 17}}, {'T', {31, 4, 4, 4, 4, 4, 4}},       {'W', {17, 17, 17, 21, 21, 27, 17}}};
    enum { DOT = 6, STEP = 6 * DOT, LEFT = (SHARE_WIDTH - ((int)sizeof words - 1) * STEP) / 2, TOP = (SHARE_HEIGHT - 7 * DOT) / 2 };
    memset(nv12, 40, SHARE_WIDTH * SHARE_HEIGHT);
    memset(nv12 + SHARE_WIDTH * SHARE_HEIGHT, 128, SHARE_WIDTH * SHARE_HEIGHT / 2);
    for (int i = 0; words[i]; i++)
        for (size_t k = 0; k < sizeof letters / sizeof *letters; k++)
            for (int y = 0; letters[k].c == words[i] && y < 7 * DOT; y++)
                for (int x = 0; x < 5 * DOT; x++)
                    if (letters[k].row[y / DOT] >> (4 - x / DOT) & 1) nv12[(TOP + y) * SHARE_WIDTH + LEFT + i * STEP + x] = 200;
}

static int from_game(char *why, size_t cap)
{
    const int fd = open(file, O_RDWR | O_CREAT | O_TRUNC, 0666);
    uint8_t *const picture = malloc(SHARE_BYTES);
    if (fd < 0 || !picture || fchmod(fd, 0666) != 0 || ftruncate(fd, SHARE_HEAD + (off_t)SHARE_SLOTS * SHARE_BYTES) != 0) {
        LOG("share: the file: %d", errno);
        snprintf(why, cap, "Could not make room for the pictures.");
        if (fd >= 0) close(fd);
        return free(picture), -1;
    }
    share_head h = {.rate = FPS};
    pwrite(fd, &h, offsetof(share_head, seq), 0);
    LOG("share: waiting for the game's picture");
    x264_t *encoder = NULL;
    tally t = {0};
    uint32_t taken = 0;
    int64_t beat_at = 0, shown = 0, count = 0, game_at = -NO_GAME_MS;
    int rc = 0, waiting = 0;
    while (going()) {
        const int64_t now = tls_now_ms();
        if (now - beat_at >= 500) {
            beat_at = now;
            h.beat++;
            pwrite(fd, &h.beat, sizeof h.beat, offsetof(share_head, beat));
        }
        share_head next;
        if (pread(fd, &next, sizeof next, 0) != sizeof next) next.seq = taken;
        const char *const no = next.seq == taken ? plugin_says(next.state) : NULL;
        if (no) {
            LOG("share: the plugin gave up, %u", next.state);
            snprintf(why, cap, "%s Try the other method in Settings.", no);
            rc = -1;
            break;
        }
        const int none = next.seq == taken || next.width > SHARE_WIDTH || next.height > SHARE_HEIGHT || !next.width || !next.height || (next.width | next.height) & 1;
        if (none && (now - game_at < NO_GAME_MS || now - shown < 500)) {
            usleep(4000);
            continue;
        }
        if (none) { // the console stops a game while another app is on the screen, and nothing comes from it
            waiting_picture(picture);
            next.width = SHARE_WIDTH, next.height = SHARE_HEIGHT;
        } else {
            const size_t bytes = (size_t)next.width * next.height * 3 / 2;
            if (pread(fd, picture, bytes, share_slot(next.seq)) != (ssize_t)bytes) continue;
            uint32_t since = next.seq;
            pread(fd, &since, sizeof since, offsetof(share_head, seq));
            taken = next.seq, game_at = now;
            if (since - next.seq >= SHARE_SLOTS - 1) continue; // written over while we read
        }
        const int new_size = !encoder || next.width != h.width || next.height != h.height;
        if (new_size) {
            if (encoder) x264_encoder_close(encoder);
            const int bits = kbps((int)next.height, FPS);
            encoder = x264_start((int)next.width, (int)next.height, bits);
            LOG("share: the game's picture, %u x %u, %d kbit/s, x264 %s", next.width, next.height, bits, encoder ? "started" : "refused");
            if (!encoder) {
                snprintf(why, cap, "The video encoder did not start.");
                rc = -1;
                break;
            }
        }
        if (new_size || none != waiting) {
            waiting = none;
            atomic_store(&key, 1);
            LOG("share: %s", none ? "no game on the screen" : "the game's picture is there");
            live((int)next.width, (int)next.height, FPS, none ? "Open a game: this method shows only games." : "");
        }
        h.width = next.width, h.height = next.height;
        // At the rate asked for, even if the plugin sends more.
        if (shown && now - shown < 1000 / FPS - 8) continue;
        shown = now;
        struct timespec a, b;
        clock_gettime(CLOCK_MONOTONIC, &a);
        x264_picture_t in, out;
        x264_picture_init(&in);
        in.img.i_csp = X264_CSP_NV12, in.img.i_plane = 2;
        in.img.plane[0] = picture, in.img.plane[1] = picture + next.width * next.height;
        in.img.i_stride[0] = in.img.i_stride[1] = (int)next.width;
        in.i_pts = count++;
        in.i_type = atomic_exchange(&key, 0) ? X264_TYPE_IDR : X264_TYPE_AUTO;
        x264_nal_t *nal;
        int nals;
        const int n = x264_encoder_encode(encoder, &nal, &nals, &in, &out);
        clock_gettime(CLOCK_MONOTONIC, &b);
        if (n > 0) give(&t, "the game's picture", nal[0].p_payload, (size_t)n, (b.tv_sec - a.tv_sec) * 1000000LL + (b.tv_nsec - a.tv_nsec) / 1000, &next);
    }
    h.rate = 0; // the plugin stops
    pwrite(fd, &h.rate, sizeof h.rate, 0);
    if (encoder) x264_encoder_close(encoder);
    close(fd);
    free(picture);
    return rc;
}

// ---- on and off

static void sound_out(const uint8_t *opus, size_t n)
{
    const bc_sink *const to = sink;
    if (to && to->audio) to->audio(opus, n);
}
int bc_sound(void) { return sound_state(); }
void bc_call_audio(const int16_t *stereo, int frames) { sound_call(stereo, frames); }
void bc_call_moved(void) { sound_moved(); }

static void *share_main(void *way)
{
    char why[200] = "";
    if (prefs_get("golive_sound")) sound_start(sound_out);
    const int rc = way ? from_game(why, sizeof why) : from_screen(why, sizeof why);
    sound_stop();
    pthread_mutex_lock(&lock);
    const int failed = rc != 0 && want;
    snprintf(state, sizeof state, "%s", failed ? "error" : "off");
    if (failed) snprintf(error, sizeof error, "%s", why);
    want = running = 0;
    LOG("share: ended%s%s", failed ? ": " : "", failed ? why : "");
    pthread_cond_broadcast(&ended);
    pthread_mutex_unlock(&lock);
    if (failed) stream_stop();
    return NULL;
}

int bc_start(void)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 2;
    pthread_mutex_lock(&lock);
    error[0] = 0;
    while (running && !want && pthread_cond_timedwait(&ended, &lock, &until) == 0) {} // the last one still ends
    int rc = 0;
    if (running && !want) {
        snprintf(error, sizeof error, "The last one is still ending. Try again.");
        rc = -1;
    } else if (!running) {
        const long way = prefs_get("golive_method") == GAME;
        const int lines = way ? SHARE_HEIGHT : wanted_lines(), fps = way ? FPS : wanted_fps(); // what Discord is told first
        LOG("share: starting, %s", way ? "the game's picture" : "the PS4's encoder");
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 1 << 20);
        pthread_t thread;
        want = running = 1;
        width = venc_width(lines), height = lines, rate = fps, note = "", seen_fps = seen_kbps = 0;
        atomic_store(&key, 0);
        snprintf(state, sizeof state, "starting");
        if (pthread_create(&thread, &attr, share_main, (void *)way) != 0) {
            want = running = 0;
            snprintf(state, sizeof state, "error");
            snprintf(error, sizeof error, "Could not start.");
            rc = -1;
        }
        pthread_attr_destroy(&attr);
    }
    pthread_mutex_unlock(&lock);
    return rc;
}
void bc_stop(void)
{
    pthread_mutex_lock(&lock);
    want = 0;
    if (!running && strcmp(state, "error") != 0) snprintf(state, sizeof state, "off");
    pthread_mutex_unlock(&lock);
}
void bc_forget_error(void)
{
    pthread_mutex_lock(&lock);
    if (strcmp(state, "error") == 0) snprintf(state, sizeof state, "off"), error[0] = 0;
    pthread_mutex_unlock(&lock);
}
void bc_set_sink(const bc_sink *to) { sink = to; }
void bc_request_keyframe(void) { atomic_store(&key, 1); }
int bc_paced(void) { return 1; }
void bc_profile(int *w, int *h, int *fps)
{
    pthread_mutex_lock(&lock);
    *w = width, *h = height, *fps = rate;
    pthread_mutex_unlock(&lock);
}
const char *bc_seen(int *fps, int *bits)
{
    pthread_mutex_lock(&lock);
    const char *const say = note; // always a literal
    *fps = seen_fps, *bits = seen_kbps;
    pthread_mutex_unlock(&lock);
    return say;
}
const char *bc_state(void)
{
    static _Thread_local char copy[16];
    pthread_mutex_lock(&lock);
    snprintf(copy, sizeof copy, "%s", state);
    pthread_mutex_unlock(&lock);
    return copy;
}
const char *bc_error(void)
{
    static _Thread_local char copy[200];
    pthread_mutex_lock(&lock);
    snprintf(copy, sizeof copy, "%s", error);
    pthread_mutex_unlock(&lock);
    return copy;
}
