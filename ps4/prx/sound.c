// SPDX-License-Identifier: AGPL-3.0-or-later
#include "sound.h"

#include <math.h>
#include <opus.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log.h"
#include "tls.h"

enum { RATE = 48000, FRAME = 480, HEAD = 16, PAIR = 8, PERIOD_MS = 10, STALLED_MS = 3000 };
typedef struct { uint32_t size, next, time, end; } head; // end: how far it is written, from the start of the memory
typedef struct { const char *at; uint32_t read; } ring; // read: where we are, 0 when that is not known

// The head is another process's: whatever it says, we stay in the memory. 0 when it says nothing we know.
static uint32_t ring_end(const ring *r)
{
    const uint32_t end = ((const volatile head *)(const void *)r->at)->end;
    return end == SOUND_SIZE ? HEAD : end >= HEAD && end < SOUND_SIZE && (end - HEAD) % PAIR == 0 ? end : 0;
}
static void ring_close(ring *r)
{
    if (r->at) sound_give_back(r->at);
    r->at = NULL;
}
static int ring_open(ring *r, int which)
{
    if (!(r->at = sound_memory(which))) return -1;
    // The service has a second "full", of 0xf010 with three pairs of channels in blocks. Taken for this one, or this
    // one for that, we read past its end, and the console's process went down with us (26 Dec 2026).
    const uint32_t size = ((const volatile head *)(const void *)r->at)->size;
    if (size != SOUND_SIZE) {
        LOG("sound: ring %d is of another kind, 0x%x", which, size);
        ring_close(r);
        return -1;
    }
    r->read = ring_end(r);
    return 0;
}
static int ring_waiting(ring *r) // how many frames are new
{
    const uint32_t end = ring_end(r);
    if (!end || !r->read) return r->read = end, 0;
    return (int)((end >= r->read ? end - r->read : end - HEAD + SOUND_SIZE - r->read) / PAIR);
}
// Up to `most` new frames of left and right, as floats. The writer is 170 ms ahead of what it overwrites.
static int ring_read(ring *r, float *out, int most)
{
    const uint32_t end = ring_end(r);
    if (!end || !r->read) return r->read = end, 0;
    int n = 0;
    for (; n < most && r->read != end; n++) {
        memcpy(out + 2 * n, r->at + r->read, PAIR);
        if ((r->read += PAIR) == SOUND_SIZE) r->read = HEAD;
    }
    return n;
}

// How many frames further a is written than b: they are written one after the other, and we may look in between.
static int ring_ahead(const ring *a, const ring *b)
{
    enum { ALL = (SOUND_SIZE - HEAD) / PAIR };
    const uint32_t x = ring_end(a), y = ring_end(b);
    if (!x || !y) return -ALL;
    const int d = ((int)x - (int)y) / PAIR;
    return d > ALL / 2 ? d - ALL : d < -ALL / 2 ? d + ALL : d;
}
static void ring_at(const ring *r, uint32_t from, float *out, int n) // n frames from that place on, whatever the head says
{
    for (int i = 0; i < n; i++) {
        memcpy(out + 2 * i, r->at + from, PAIR);
        if ((from += PAIR) == SOUND_SIZE) from = HEAD;
    }
}

// ---- is the call in it?
// Both at 4 kHz, mono: enough to know a voice again. The call's as it left us, on a clock; what the console plays comes
// a little later, by no more than LAG. How alike they are at the best delay is 1 for the same sound and near 0 for others;
// under a loud game a voice is 0.2, and by chance it is 0.06. Three times in a row is no chance.
enum { LOW = 4000, DIV = RATE / LOW, WINDOW = LOW, LAG = LOW / 2, PAST = WINDOW + LAG + LOW, EVERY_MS = 1500 };
static const float ALIKE = 0.12f;
static struct { float at[PAST]; int64_t end; float sum; int n; } call; // end: number of the sample after the newest
static _Atomic int64_t spoke_at; // when the call was last loud enough to be heard again
enum { HEARD_AGAIN = 32768 / 100 };
static pthread_mutex_t call_lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_int state;

void sound_call(const int16_t *stereo, int frames)
{
    if (atomic_load(&state) != SOUND_ON) return;
    for (int i = 0; i < 2 * frames; i++)
        if (stereo[i] > HEARD_AGAIN || stereo[i] < -HEARD_AGAIN) {
            atomic_store(&spoke_at, tls_now_ms());
            break;
        }
    pthread_mutex_lock(&call_lock);
    const int64_t now = tls_now_ms() * LOW / 1000;
    if (now - call.end > LOW / 5 || call.end - now > LOW / 5) { // it had stopped: silence up to here
        for (int64_t i = call.end > now - PAST && call.end < now ? call.end : now - PAST; i < now; i++) call.at[i % PAST] = 0;
        call.end = now, call.sum = 0, call.n = 0;
    }
    for (int i = 0; i < frames; i++) {
        call.sum += (float)(stereo[2 * i] + stereo[2 * i + 1]) / 65536.0f;
        if (++call.n < DIV) continue;
        call.at[call.end++ % PAST] = call.sum / DIV, call.sum = 0, call.n = 0;
    }
    pthread_mutex_unlock(&call_lock);
}
typedef struct { float at[WINDOW]; int end, filled; float sum; int n; int64_t clock; int delay, times; } heard; // clock: as call.end; delay: where it was found, so many times
static void hear(heard *h, const float *stereo, int frames)
{
    const int64_t now = tls_now_ms() * LOW / 1000;
    if (h->clock - now > LOW / 5 || now - h->clock > LOW / 5) h->clock = now, h->filled = 0; // they came evenly until then
    for (int i = 0; i < frames; i++) {
        h->sum += (stereo[2 * i] + stereo[2 * i + 1]) * 0.5f;
        if (++h->n < DIV) continue;
        h->at[h->end] = h->sum / DIV, h->end = (h->end + 1) % WINDOW, h->sum = 0, h->n = 0, h->clock++;
        if (h->filled < WINDOW) h->filled++;
    }
}
// 0..1, or -1 when there is nothing to compare: nobody speaks. h->times: how often in a row it was there.
static float alike(heard *h)
{
    static float past[WINDOW + LAG], now[WINDOW]; // one thread asks
    if (h->filled < WINDOW) return -1;
    double loud = 0, power = 0;
    for (int i = 0; i < WINDOW; i++) now[i] = h->at[(h->end + i) % WINDOW], loud += (double)now[i] * now[i];
    const int64_t end = h->clock;
    pthread_mutex_lock(&call_lock);
    for (int i = 0; i < WINDOW + LAG; i++) {
        const int64_t k = end - (WINDOW + LAG) + i;
        past[i] = k < call.end && k >= call.end - PAST && k >= 0 ? call.at[k % PAST] : 0;
    }
    pthread_mutex_unlock(&call_lock);
    // What was said this long ago has been played by now, whatever the delay: without that a 0 would mean nothing.
    double said = 0;
    for (int i = LAG; i < WINDOW; i++) said += (double)past[i] * past[i];
    if (said < 1e-5 * (WINDOW - LAG)) return h->times = 0, -1;
    float best = 0;
    int where = 0;
    for (int i = 0; i < WINDOW; i++) power += (double)past[i] * past[i];
    for (int d = 0;; d++) { // past[d..] against now: d = LAG is no delay at all
        if (power > 1e-5 * WINDOW && loud > 1e-9 * WINDOW) {
            float s[4] = {0}; // four at a time, or every addition waits for the one before
            for (int i = 0; i < WINDOW; i += 4)
                for (int k = 0; k < 4; k++) s[k] += past[d + i + k] * now[i + k];
            const float k = fabsf(s[0] + s[1] + s[2] + s[3]) / (float)sqrt(power * loud);
            if (k > best) best = k, where = LAG - d;
        }
        if (d == LAG) break;
        power += (double)past[d + WINDOW] * past[d + WINDOW] - (double)past[d] * past[d];
    }
    const int again = best > ALIKE && h->times;
    h->times = best <= ALIKE ? 0 : again ? h->times + 1 : 1, h->delay = where;
    return best;
}

// ---- the thread

// What only "full" has: how often in a row someone spoke and it was not there. From SURE on that is known.
enum { SURE = 4, SPOKEN_MS = 1000 * LAG / LOW + 200 };
static const float NOTICED = 0.2f; // no game is in it, so the call would be there almost alone
static atomic_int absent;
void sound_moved(void) { atomic_store(&absent, 0); }

static pthread_t thread;
static atomic_int running;
static void (*give)(const uint8_t *, size_t);

static void *sound_main(void *unused)
{
    (void)unused;
    static heard with, more; // "restrict", and what "full" has more
    memset(&with, 0, sizeof with), memset(&more, 0, sizeof more);
    ring sent = {0}, full = {0};
    int err = 0, waiting = 0, added = 0; // added: whether the last frame had what "full" has more
    OpusEncoder *const opus = opus_encoder_create(RATE, 2, OPUS_APPLICATION_AUDIO, &err);
    if (!opus) {
        LOG("sound: no encoder (%d)", err);
        atomic_store(&state, SOUND_NONE);
        return NULL;
    }
    opus_encoder_ctl(opus, OPUS_SET_BITRATE(128000));
    opus_encoder_ctl(opus, OPUS_SET_COMPLEXITY(4));
    float pcm[2 * FRAME], extra[2 * FRAME] = {0}, quiet = 1, loudest = 0, loudest_more = 0;
    unsigned frames = 0, packets = 0;
    int64_t new_at = 0, asked_at = tls_now_ms(), asked_more = asked_at, told_at = asked_at, silent_since = 0;
    atomic_store(&absent, 0);
    while (atomic_load(&running)) {
        const int64_t now = tls_now_ms();
        if (!sent.at || now - new_at > STALLED_MS) { // at first, and when the service began anew (after rest mode)
            const int first = !sent.at;
            ring_close(&sent), ring_close(&full);
            if (ring_open(&sent, SOUND_RESTRICT) != 0) {
                if (first && !new_at) LOG("sound: the console does not give it");
                atomic_store(&state, SOUND_NONE);
                new_at = now;
                while (atomic_load(&running) && tls_now_ms() - now < 2000) usleep(20000);
                continue;
            }
            // Both are written together, so the same place in them is the same moment. Without "full", or if that is not so
            // here, only what the menus play is missing.
            if (ring_open(&full, SOUND_FULL) == 0 && abs(ring_ahead(&full, &sent)) > RATE / 100) ring_close(&full);
            memset(extra, 0, sizeof extra);
            if (first) LOG("sound: the console's mix%s", full.at ? "" : ", \"restrict\" only");
            if (atomic_load(&state) != SOUND_ECHO) atomic_store(&state, SOUND_ON);
            new_at = now;
        }
        for (;;) {
            int n = FRAME - waiting;
            if (full.at) { // no more than both have
                const int both = ring_waiting(&sent) + ring_ahead(&full, &sent);
                n = both < 0 ? 0 : both < n ? both : n;
            }
            const uint32_t from = sent.read;
            n = ring_read(&sent, pcm + 2 * waiting, n);
            if (full.at) {
                ring_at(&full, from, extra + 2 * waiting, n);
                for (int i = 2 * waiting; i < 2 * (waiting + n); i++) extra[i] -= pcm[i];
            }
            if (n) new_at = now;
            if ((waiting += n) < FRAME) break;
            waiting = 0, frames++;
            hear(&with, pcm, FRAME), hear(&more, extra, FRAME);
            const int add = full.at && (atomic_load(&absent) >= SURE || now - atomic_load(&spoke_at) > SPOKEN_MS);
            for (int i = 0; i < FRAME && (add || added); i++) { // in and out over one frame, not with a click
                const float much = add == added ? 1 : (float)(add ? i : FRAME - i) / FRAME;
                for (int k = 2 * i; k < 2 * i + 2; k++) pcm[k] += much * extra[k];
            }
            added = add;
            for (int i = 0; i < 2 * FRAME; i++) loudest_more = fmaxf(loudest_more, fabsf(extra[i]));
            quiet = 0;
            for (int i = 0; i < 2 * FRAME; i++) quiet = fmaxf(quiet, fabsf(pcm[i]));
            loudest = fmaxf(loudest, quiet);
            if (quiet > 1e-5f) silent_since = 0;
            else if (!silent_since) silent_since = now;
            if ((silent_since && now - silent_since > 500) || atomic_load(&state) != SOUND_ON) continue; // silence costs nothing
            uint8_t packet[1275];
            int16_t whole[2 * FRAME]; // our Opus is built without its functions for floats
            for (int i = 0; i < 2 * FRAME; i++) whole[i] = (int16_t)lrintf(fmaxf(-1, fminf(1, pcm[i])) * 32767);
            const int size = opus_encode(opus, whole, FRAME, packet, sizeof packet);
            if (size > 0) give(packet, (size_t)size), packets++;
        }
        if (full.at && now - asked_more >= EVERY_MS / 3) {
            asked_more = now;
            const float in = alike(&more);
            const int known = atomic_load(&absent);
            if (in > NOTICED && known) LOG("sound: the call is in what only \"full\" has: %.2f (%d ms)%s", in, more.delay * 1000 / LOW, known >= SURE ? "; from now on that waits while someone speaks" : "");
            if (in > NOTICED) atomic_store(&absent, 0);
            else if (in >= 0 && in <= ALIKE && known < SURE && atomic_fetch_add(&absent, 1) + 1 == SURE) LOG("sound: the call is not in what only \"full\" has: that goes out also while someone speaks");
        }
        if (now - asked_at >= EVERY_MS) {
            asked_at = now;
            const float in = alike(&with);
            if (with.times) LOG("sound: the call in what viewers hear: %.2f (%d ms, %d in a row)", in, with.delay * 1000 / LOW, with.times);
            if (with.times == 3 && atomic_load(&state) == SOUND_ON) {
                LOG("sound: viewers would hear themselves, so no more of it");
                atomic_store(&state, SOUND_ECHO);
            }
        }
        if (now - told_at >= 5000) {
            LOG("sound: %u frames in 5 s, %u sent, loudest %.3f, of that only in \"full\" %.3f", frames, packets, loudest, loudest_more);
            told_at = now, frames = packets = 0, loudest = loudest_more = 0;
        }
        usleep(PERIOD_MS * 1000);
    }
    ring_close(&sent), ring_close(&full);
    opus_encoder_destroy(opus);
    return NULL;
}

void sound_start(void (*to)(const uint8_t *, size_t))
{
    sound_stop();
    give = to;
    atomic_store(&running, 1);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1 << 20);
    if (pthread_create(&thread, &attr, sound_main, NULL) != 0) atomic_store(&running, 0), atomic_store(&state, SOUND_NONE);
    pthread_attr_destroy(&attr);
}
void sound_stop(void)
{
    if (atomic_exchange(&running, 0)) pthread_join(thread, NULL);
    atomic_store(&state, SOUND_OFF);
}
int sound_state(void) { return atomic_load(&state); }

#ifdef __ORBIS__
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
const void *sound_memory(int which)
{
    const char *const name = which == SOUND_FULL ? "/shm_acap.full" : "/shm_acap.restrict";
    const int fd = shm_open(name, O_RDONLY, 0);
    if (fd < 0) {
        LOG("sound: %s: %d", name, errno);
        return NULL;
    }
    void *const p = mmap(NULL, SOUND_SIZE, PROT_READ, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) LOG("sound: %s is not mapped: %d", name, errno);
    close(fd);
    return p == MAP_FAILED ? NULL : p;
}
void sound_give_back(const void *p) { munmap((void *)(uintptr_t)p, SOUND_SIZE); }
#endif
