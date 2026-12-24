// SPDX-License-Identifier: AGPL-3.0-or-later
// The RTP packets of an H.264 stream (RFC 6184), put back together into whole pictures. Lost ones are
// requested again; if they do not come, the picture is skipped and a key picture is requested.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct rtp_in rtp_in;
// au: the picture, each NAL unit with a four-byte start code (DAVE needs that to decrypt).
typedef void (*rtp_in_frame)(void *user, const uint8_t *au, size_t len, uint32_t ts, int key);

rtp_in *rtp_in_new(rtp_in_frame frame, void *user);
void rtp_in_free(rtp_in *r);
void rtp_in_packet(rtp_in *r, uint16_t seq, uint32_t ts, int marker, const uint8_t *payload, size_t len, int64_t now_ms);
// What to request now: the numbers of the missing packets (returns how many), and *key if a key
// picture is needed. Call it every few tens of milliseconds.
size_t rtp_in_wants(rtp_in *r, int64_t now_ms, uint16_t *seqs, size_t cap, int *key);
void rtp_in_need_key(rtp_in *r); // the picture we got could not be used

typedef struct {
    unsigned packets, frames, asked, recovered, skipped; // skipped: pictures skipped
} rtp_in_stats;
rtp_in_stats rtp_in_take_stats(rtp_in *r);
