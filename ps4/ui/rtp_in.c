// SPDX-License-Identifier: AGPL-3.0-or-later
#include "rtp_in.h"

#include <stdlib.h>
#include <string.h>

#define SLOTS 2048 // over two seconds at 8 Mbit/s
#define PACKET 1500
#define AU_MAX (8u << 20)
#define REORDER_MS 12 // a packet that is only late is not requested again
#define AGAIN_MS 60
#define TRIES 6
#define GIVE_UP_MS 450
#define KEY_EVERY_MS 500

typedef struct {
    int have, marker, asked; // asked: how many times we requested it
    uint16_t len;
    uint32_t ts;
    int64_t missing_ms, asked_ms;
    uint8_t data[PACKET];
} slot;

struct rtp_in {
    rtp_in_frame frame;
    void *user;
    slot *slots;
    int started, need_key;
    int64_t next, head; // the next one to use, the highest received (numbers that never go back to zero)
    int64_t key_ms;
    // the picture being put together
    uint8_t *au;
    size_t len, cap;
    uint32_t ts;
    int open, broken, key;
    int params; // what describes the picture (SPS 1, PPS 2) has already come
    rtp_in_stats stats;
};

static slot *at(rtp_in *r, int64_t n) { return &r->slots[(uint64_t)n % SLOTS]; }

rtp_in *rtp_in_new(rtp_in_frame frame, void *user)
{
    rtp_in *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->frame = frame, r->user = user, r->need_key = 1;
    r->slots = calloc(SLOTS, sizeof *r->slots);
    r->au = malloc(r->cap = 1 << 18);
    if (r->slots && r->au) return r;
    rtp_in_free(r);
    return NULL;
}

void rtp_in_free(rtp_in *r)
{
    if (!r) return;
    free(r->slots), free(r->au), free(r);
}

void rtp_in_need_key(rtp_in *r)
{
    if (!r->need_key) r->key_ms = 0; // requested at once
    r->need_key = 1;
}

static void put(rtp_in *r, const void *data, size_t n)
{
    if (r->len + n > AU_MAX) r->broken = 1;
    if (r->broken) return;
    if (r->len + n > r->cap) {
        size_t cap = r->cap;
        while (cap < r->len + n) cap *= 2;
        uint8_t *more = realloc(r->au, cap);
        if (!more) {
            r->broken = 1;
            return;
        }
        r->au = more, r->cap = cap;
    }
    memcpy(r->au + r->len, data, n);
    r->len += n;
}

static void nal(rtp_in *r, uint8_t head, const uint8_t *rest, size_t n)
{
    static const uint8_t start[4] = {0, 0, 0, 1};
    put(r, start, 4), put(r, &head, 1), put(r, rest, n);
    r->key |= (head & 31) == 5;
    r->params |= (head & 31) == 7 ? 1 : (head & 31) == 8 ? 2 : 0;
}

static void payload(rtp_in *r, const uint8_t *p, size_t n)
{
    if (n < 1) return;
    const int type = p[0] & 31;
    if (type >= 1 && type <= 23) {
        nal(r, p[0], p + 1, n - 1);
    } else if (type == 24) { // STAP-A: several in one packet
        for (size_t i = 1; i + 2 < n;) {
            const size_t len = (size_t)p[i] << 8 | p[i + 1];
            if (len == 0 || i + 2 + len > n) {
                r->broken = 1;
                return;
            }
            nal(r, p[i + 2], p + i + 3, len - 1);
            i += 2 + len;
        }
    } else if (type == 28 && n > 2) { // FU-A: a piece of a large one
        if (p[1] & 0x80) nal(r, (uint8_t)((p[0] & 0xe0) | (p[1] & 31)), p + 2, n - 2);
        else put(r, p + 2, n - 2);
    } else {
        r->broken = 1;
    }
}

static void begin(rtp_in *r, uint32_t ts)
{
    r->open = 1, r->ts = ts, r->len = 0, r->broken = r->key = 0;
}

static void end(rtp_in *r)
{
    r->open = 0;
    if (r->broken || r->len == 0 || (r->key && r->params != 3)) {
        r->stats.skipped++;
        rtp_in_need_key(r);
    } else if (r->need_key && !r->key) {
        r->stats.skipped++; // it builds on one we do not have
    } else {
        r->need_key = 0;
        r->stats.frames++;
        r->frame(r->user, r->au, r->len, r->ts, r->key);
    }
}

static void drain(rtp_in *r)
{
    for (; r->next <= r->head && at(r, r->next)->have; r->next++) {
        slot *s = at(r, r->next);
        if (r->open && s->ts != r->ts) end(r); // without an end marker
        if (!r->open) begin(r, s->ts);
        payload(r, s->data, s->len);
        const int last = s->marker;
        s->have = s->asked = 0, s->missing_ms = 0;
        if (last) end(r);
    }
}

void rtp_in_packet(rtp_in *r, uint16_t seq, uint32_t ts, int marker, const uint8_t *data, size_t len, int64_t now_ms)
{
    (void)now_ms;
    if (len == 0 || len > PACKET) return;
    r->stats.packets++;
    int64_t n = r->started ? r->head + (int16_t)(uint16_t)(seq - (uint16_t)r->head) : (int64_t)seq + 65536;
    if (!r->started || n >= r->next + SLOTS) { // the first one, or a gap too large to matter
        for (int i = 0; i < SLOTS; i++) r->slots[i].have = r->slots[i].asked = 0, r->slots[i].missing_ms = 0;
        r->started = 1, r->next = r->head = n, r->open = 0;
        rtp_in_need_key(r);
    }
    if (n < r->next) return; // late, or twice
    slot *s = at(r, n);
    if (s->have) return;
    r->stats.recovered += s->asked > 0;
    s->have = 1, s->marker = marker, s->ts = ts, s->len = (uint16_t)len;
    memcpy(s->data, data, len);
    if (n > r->head) r->head = n;
    drain(r);
}

// Does this packet start a picture or a new NAL unit?
static int starts(const slot *s) { return (s->data[0] & 31) != 28 || (s->len > 1 && (s->data[1] & 0x80)); }

// Gives up the picture that misses packet next: goes on from the next one that starts whole.
static void skip(rtp_in *r)
{
    int64_t n = r->next;
    uint32_t ts = r->open ? r->ts : 0;
    int known = r->open;
    for (; n <= r->head; n++) {
        const slot *s = at(r, n);
        if (!s->have) continue;
        if (!known) ts = s->ts, known = 1; // the gap is at the start of this picture
        if (s->ts != ts && starts(s) && at(r, n - 1)->have) break;
        if (s->marker && n < r->head && at(r, n + 1)->have) {
            n++;
            break;
        }
    }
    for (int64_t i = r->next; i < n; i++) at(r, i)->have = at(r, i)->asked = 0, at(r, i)->missing_ms = 0;
    r->next = n;
    if (n > r->head) r->head = n - 1;
    r->open = 0;
    r->stats.skipped++;
    rtp_in_need_key(r);
    drain(r);
}

size_t rtp_in_wants(rtp_in *r, int64_t now_ms, uint16_t *seqs, size_t cap, int *key)
{
    size_t count = 0;
    if (r->started && r->next <= r->head) {
        slot *first = at(r, r->next);
        if (!first->have && first->missing_ms && now_ms - first->missing_ms > GIVE_UP_MS) skip(r);
    }
    for (int64_t n = r->next; r->started && n < r->head && count < cap; n++) {
        slot *s = at(r, n);
        if (s->have) continue;
        if (!s->missing_ms) s->missing_ms = now_ms;
        if (now_ms - s->missing_ms < REORDER_MS || s->asked >= TRIES || (s->asked && now_ms - s->asked_ms < AGAIN_MS)) continue;
        s->asked++, s->asked_ms = now_ms;
        r->stats.asked++;
        seqs[count++] = (uint16_t)n;
    }
    *key = r->need_key && (!r->key_ms || now_ms - r->key_ms >= KEY_EVERY_MS);
    if (*key) r->key_ms = now_ms;
    return count;
}

rtp_in_stats rtp_in_take_stats(rtp_in *r)
{
    const rtp_in_stats s = r->stats;
    memset(&r->stats, 0, sizeof r->stats);
    return s;
}
