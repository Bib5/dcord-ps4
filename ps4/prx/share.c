// SPDX-License-Identifier: AGPL-3.0-or-later
// What Go Live shows (src/broadcast.h), in one of two ways (Settings, "How the screen is shared"):
//   0  the console's own encoder takes the picture on its way to the television (venc.c): all that is on the screen;
//   1  the plugin copies the game's picture (voice_inject.c) and the processor compresses it with x264: only games.
// The pictures go to src/stream.c, which sends them to Discord.
// shortcut: no sound of the game yet; viewers hear the call, as before.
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
#include "leaving.h"
#include "log.h"
#include "prefs.h"
#include "share.h"
#include "stream.h"
#include "tls.h"

enum { SCREEN, GAME };
enum { FPS = 30, SILENT_MS = 6000 };

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ended = PTHREAD_COND_INITIALIZER;
static int want, running; // running: the thread below
static char state[16] = "off", error[200];
static int width = VENC_WIDTH, height = VENC_HEIGHT;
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
static void live(int w, int h)
{
    pthread_mutex_lock(&lock);
    width = w, height = h;
    if (want) snprintf(state, sizeof state, "live");
    pthread_mutex_unlock(&lock);
}

// Every 5 s, for the log: how many pictures went out and what one costs.
typedef struct { int64_t since, busy_us; unsigned pictures; uint64_t bytes; } tally;
static void give(tally *t, const char *way, const uint8_t *picture, size_t n, int64_t us, const share_head *h)
{
    const bc_sink *const to = sink;
    if (to) to->video(picture, n, 0);
    const int64_t now = tls_now_ms();
    if (!t->since) t->since = now;
    t->pictures++, t->bytes += n, t->busy_us += us;
    if (now - t->since < 5000) return;
    char more[120] = "";
    if (h) snprintf(more, sizeof more, "; in the game, the last one: copied in %.1f ms, halved %.1f, written %.1f", h->copy_us / 1000.0, h->half_us / 1000.0, h->write_us / 1000.0);
    LOG("share: %s, %.1f pictures a second, %.1f ms each, %llu kbit/s%s", way, t->pictures * 1000.0 / (double)(now - t->since),
        (double)t->busy_us / 1000.0 / t->pictures, (unsigned long long)(t->bytes * 8 / (uint64_t)(now - t->since)), more);
    *t = (tally){.since = now};
}
static int kbps(void)
{
    const int asked = prefs_get("golive_bitrate"); // 0: recommended
    return asked ? (asked + 1) * 1000 : 4000;
}

// ---- 0: the console's encoder

static int from_screen(char *why, size_t cap)
{
    uint8_t *const picture = malloc(VENC_MOST);
    if (!picture) return snprintf(why, cap, "Not enough memory."), -1;
    if (venc_open(kbps(), why, cap) != 0) return free(picture), -1;
    tally t = {0};
    int64_t last = tls_now_ms();
    int rc = 0, seen = 0;
    while (going()) {
        if (atomic_exchange(&key, 0)) venc_key();
        const int64_t from = tls_now_ms();
        const int n = venc_next(picture);
        if (n > 0) {
            if (!seen++) LOG("share: the encoder's first picture, %d bytes", n), live(VENC_WIDTH, VENC_HEIGHT);
            last = tls_now_ms();
            give(&t, "the PS4's encoder", picture, (size_t)n, (last - from) * 1000, NULL);
        } else if (n < 0 || tls_now_ms() - last > SILENT_MS) {
            snprintf(why, cap, "%s Try the other method in Settings.", seen ? "The PS4's encoder stopped." : "The PS4's encoder gives no picture.");
            rc = -1;
            break;
        } else {
            usleep(2000);
        }
    }
    venc_close();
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
static x264_t *x264_start(int w, int h, int rate)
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
    p.rc.i_bitrate = p.rc.i_vbv_max_bitrate = rate;
    p.rc.i_vbv_buffer_size = rate / 2;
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
    int64_t beat_at = 0, shown = 0, count = 0;
    int rc = 0;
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
        if (next.seq == taken || next.width > SHARE_WIDTH || next.height > SHARE_HEIGHT || !next.width || !next.height || (next.width | next.height) & 1) {
            usleep(4000);
            continue;
        }
        const size_t bytes = (size_t)next.width * next.height * 3 / 2;
        if (pread(fd, picture, bytes, share_slot(next.seq)) != (ssize_t)bytes) continue;
        uint32_t since = next.seq;
        pread(fd, &since, sizeof since, offsetof(share_head, seq));
        taken = next.seq;
        if (since - next.seq >= SHARE_SLOTS - 1) continue; // written over while we read
        if (!encoder || next.width != h.width || next.height != h.height) {
            if (encoder) x264_encoder_close(encoder);
            encoder = x264_start((int)next.width, (int)next.height, kbps());
            LOG("share: the game's picture, %u x %u, %d kbit/s, x264 %s", next.width, next.height, kbps(), encoder ? "started" : "refused");
            if (!encoder) {
                snprintf(why, cap, "The video encoder did not start.");
                rc = -1;
                break;
            }
            live((int)next.width, (int)next.height);
            atomic_store(&key, 1);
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

static void *share_main(void *way)
{
    char why[200] = "";
    const int rc = way ? from_game(why, sizeof why) : from_screen(why, sizeof why);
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
        LOG("share: starting, %s", way ? "the game's picture" : "the PS4's encoder");
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 1 << 20);
        pthread_t thread;
        want = running = 1;
        width = way ? SHARE_WIDTH : VENC_WIDTH, height = way ? SHARE_HEIGHT : VENC_HEIGHT; // what Discord is told first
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
    *w = width, *h = height, *fps = FPS;
    pthread_mutex_unlock(&lock);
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
