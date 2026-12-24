// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/ui/rtp_in.c with a stream packed by dcord's sending side (h264_packetize): in order, shuffled,
// with losses recovered, with losses for good, with the numbering passing zero.
#include "../ui/rtp_in.h"
#include "voice_proto.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAMES 600
static uint8_t *aus[FRAMES];
static size_t lens[FRAMES];
static int keys[FRAMES];
typedef struct { uint8_t data[1300]; size_t len; int marker, frame; uint16_t seq; } packet;
static packet *all;
static int count, frame_now;
static uint16_t first_seq;

static void emit(void *u, const uint8_t *p, size_t n, int marker)
{
    (void)u;
    packet *k = &all[count];
    assert(n <= sizeof k->data);
    memcpy(k->data, p, n);
    k->len = n, k->marker = marker, k->frame = frame_now, k->seq = (uint16_t)(first_seq + count);
    count++;
}
static size_t add_nal(uint8_t *out, int type, size_t n)
{
    static const uint8_t start[4] = {0, 0, 0, 1};
    memcpy(out, start, 4);
    out[4] = (uint8_t)(0x60 | type);
    for (size_t i = 1; i < n; i++) out[4 + i] = (uint8_t)(1 + rand() % 254); // no start codes inside
    return 4 + n;
}
static void make(void)
{
    all = calloc(60000, sizeof *all);
    for (int f = 0; f < FRAMES; f++) {
        keys[f] = f % 100 == 0;
        aus[f] = malloc(400000);
        if (keys[f]) lens[f] = add_nal(aus[f], 7, 20), lens[f] += add_nal(aus[f] + lens[f], 8, 6);
        lens[f] += add_nal(aus[f] + lens[f], keys[f] ? 5 : 1, keys[f] ? 90000 + (size_t)(rand() % 60000) : 1 + (size_t)(rand() % 9000));
        frame_now = f;
        h264_packetize(aus[f], lens[f], VOICE_VIDEO_MTU, emit, NULL);
    }
}

static int got, wrong, last, from_key;
static void frame(void *user, const uint8_t *au, size_t n, uint32_t ts, int key)
{
    (void)user;
    const int f = (int)(ts / 3000);
    got++;
    const int bad = f <= last || n != lens[f] || memcmp(au, aus[f], n) != 0 || key != keys[f];
    if (bad && !wrong) printf("     first wrong one: %d after %d, %zu bytes of %zu, key %d/%d\n", f, last, n, f < FRAMES ? lens[f] : 0, key, f < FRAMES ? keys[f] : 0);
    wrong += bad;
    if (!key && f != last + 1) from_key++; // after a gap a key picture must come first
    last = f;
}

// lose: losses per thousand; back: percent of the re-requested ones that arrive; shuffle: how mixed up.
static rtp_in_stats run(int lose, int back, int shuffle, int answer_keys)
{
    rtp_in *r = rtp_in_new(frame, NULL);
    got = wrong = from_key = 0, last = -1;
    int64_t now = 1000;
    int *order = malloc((size_t)count * sizeof *order), asked_keys = 0;
    for (int i = 0; i < count; i++) order[i] = i;
    for (int i = 5; shuffle && i + shuffle < count; i++) { // the first ones arrive in order
        const int j = i + rand() % shuffle, t = order[i];
        order[i] = order[j], order[j] = t;
    }
    uint16_t late[4096];
    int64_t due[4096];
    int lates = 0;
    for (int i = 0; i < count + 4000; i++) {
        if (i < count) {
            const packet *p = &all[order[i]];
            if (rand() % 1000 >= lose) rtp_in_packet(r, p->seq, (uint32_t)p->frame * 3000, p->marker, p->data, p->len, now);
        }
        if (i % 2 == 0) now++; // about 2000 packets a second
        for (int k = 0; k < lates;) {
            if (due[k] > now) {
                k++;
                continue;
            }
            const packet *p = &all[(uint16_t)(late[k] - first_seq)];
            rtp_in_packet(r, p->seq, (uint32_t)p->frame * 3000, p->marker, p->data, p->len, now);
            late[k] = late[--lates], due[k] = due[lates];
        }
        if (i % 20 == 0) {
            uint16_t seqs[64];
            int key;
            const size_t n = rtp_in_wants(r, now, seqs, 64, &key);
            asked_keys += key;
            for (size_t k = 0; k < n; k++)
                if (rand() % 100 < back && lates < 4096) late[lates] = seqs[k], due[lates++] = now + 30;
        }
    }
    (void)answer_keys;
    const rtp_in_stats s = rtp_in_take_stats(r);
    printf("     losses %d per thousand, %d%% come back, shuffle %d: %d of %d pictures, requested %u, recovered %u, skipped %u, keys requested %d\n", lose, back, shuffle, got, FRAMES, s.asked, s.recovered, s.skipped, asked_keys);
    if (wrong || from_key) printf("     wrong %d, after a gap without a key picture %d\n", wrong, from_key);
    assert(wrong == 0 && from_key == 0);
    rtp_in_free(r);
    free(order);
    return s;
}

int main(void)
{
    srand(5);
    first_seq = 65000; // passes zero on the way
    make();
    assert(count < 60000);
    rtp_in_stats s = run(0, 0, 0, 0);
    assert(got == FRAMES && s.asked == 0 && s.skipped == 0);
    s = run(0, 0, 6, 0);
    assert(got == FRAMES);
    s = run(20, 100, 4, 0); // 2% lost, all come back
    assert(got == FRAMES && s.recovered > 50);
    s = run(20, 60, 0, 0);
    assert(got > FRAMES * 3 / 4); // in the test the next key picture comes only at the next hundred
    s = run(10, 0, 0, 0); // nothing comes back: only stretches between two key pictures
    assert(got > 20 && got < FRAMES && s.skipped > 0);

    // Any bytes: without leaving the memory bounds.
    rtp_in *r = rtp_in_new(frame, NULL);
    got = 0;
    for (int i = 0; i < 300000; i++) {
        uint8_t junk[64];
        const size_t n = (size_t)(rand() % 64);
        for (size_t k = 0; k < n; k++) junk[k] = (uint8_t)rand();
        if (n) junk[0] = (uint8_t)((junk[0] & 0xe0) | (i % 3 == 0 ? 28 : i % 3 == 1 ? 24 : 5));
        last = 1 << 30;
        uint16_t seqs[64];
        int key;
        // a text shorter than it thinks: frame() compares only known pictures, hence the large ts
        rtp_in_packet(r, (uint16_t)(i + rand() % 5 - 2 + (i % 5000 == 0 ? rand() : 0)), 0, 0, junk, n, i);
        if (i % 7 == 0) rtp_in_wants(r, i, seqs, 64, &key);
    }
    rtp_in_free(r);
    for (int f = 0; f < FRAMES; f++) free(aus[f]);
    free(all);
    puts("rtp_in_test: ok");
    return 0;
}
