// SPDX-License-Identifier: AGPL-3.0-or-later
// A game's picture, as it lies in the memory of the graphics chip, and where that is. For sharing the screen:
// the plugin in the game and the measurements of the second app (ps4/ui/screen_lab.cpp) use the same code.
//
// The PS4 keeps a picture in pieces of 8 x 8 pixels, 256 bytes each, spread over 8 pipes and 16 banks. The way
// they are spread is the graphics chip's (AMD's address library, "P8_32x32_16x16", 2D thin, 32 bits), written
// here after PS4 Ambilight (https://github.com/mitchshimy/PS4-Ambilight, GPL-3.0), which found it right on a
// console; its notes also told us which functions a game sends its picture with. Not yet seen by us in a game.
#pragma once
#include <stdint.h>
#include <string.h>
#if defined __x86_64__
#include <immintrin.h>
#endif

enum { SHOT_TILE = 8, SHOT_TILE_BYTES = 256 };

// Where the piece in column tx, row ty begins. pitch: of a whole row, in pixels; a multiple of 128.
static inline uint32_t shot_piece(uint32_t tx, uint32_t ty, uint32_t pitch)
{
    const uint32_t x0 = tx & 1, x1 = tx >> 1 & 1, x2 = tx >> 2 & 1, x3 = tx >> 3 & 1, x4 = tx >> 4 & 1, x5 = tx >> 5 & 1, x6 = tx >> 6 & 1;
    const uint32_t y0 = ty & 1, y1 = ty >> 1 & 1, y2 = ty >> 2 & 1, y3 = ty >> 3 & 1;
    const uint32_t pipe = (x0 ^ y0 ^ x1) | (x1 ^ y1) << 1 | (x2 ^ y2) << 2;
    const uint32_t bank = (x3 ^ y3) | (x4 ^ y2 ^ y3) << 1 | (x5 ^ y1) << 2 | (x6 ^ y0) << 3;
    return ((ty >> 3) * (pitch >> 7) + (tx >> 4)) << 15 | bank << 11 | pipe << 8; // blocks of 128 x 64 pixels
}
// Inside a piece: the number of the pixel x, y (0..7).
static inline uint32_t shot_pixel(uint32_t x, uint32_t y)
{
    return (x & 3) | (y & 1) << 2 | (x >> 2 & 1) << 3 | (y >> 1 & 3) << 4;
}

#if defined __x86_64__
// The picture at half its size, as an encoder wants it: NV12, BT.709, 16..235. Every piece gives 4 x 4 pixels
// of light and 2 x 2 of colour, so each is read once, whole. The memory is write-combined: only the streaming
// load reads it a line at a time, anything else goes pixel by pixel to the memory and back.
// bgr: the first byte of a pixel is blue (format 0x80000000), not red (0x80002200).
static inline void shot_half(const uint8_t *from, uint32_t pitch, uint32_t width, uint32_t height, int bgr, uint8_t *light, uint8_t *colour, uint32_t stride)
{
    const __m128i ky = bgr ? _mm_setr_epi8(8, 79, 23, 0, 8, 79, 23, 0, 8, 79, 23, 0, 8, 79, 23, 0) : _mm_setr_epi8(23, 79, 8, 0, 23, 79, 8, 0, 23, 79, 8, 0, 23, 79, 8, 0);
    const __m128i ku = bgr ? _mm_setr_epi8(56, -43, -13, 0, 56, -43, -13, 0, 56, -43, -13, 0, 56, -43, -13, 0) : _mm_setr_epi8(-13, -43, 56, 0, -13, -43, 56, 0, -13, -43, 56, 0, -13, -43, 56, 0);
    const __m128i kv = bgr ? _mm_setr_epi8(-5, -51, 56, 0, -5, -51, 56, 0, -5, -51, 56, 0, -5, -51, 56, 0) : _mm_setr_epi8(56, -51, -5, 0, 56, -51, -5, 0, 56, -51, -5, 0, 56, -51, -5, 0);
    const __m128i round = _mm_set1_epi16(64), black = _mm_set1_epi16(16), grey = _mm_set1_epi16(128);
    for (uint32_t ty = 0; ty < height / SHOT_TILE; ty++)
        for (uint32_t tx = 0; tx < width / SHOT_TILE; tx++) {
            const __m128i *at = (const __m128i *)(from + shot_piece(tx, ty, pitch));
            __m128i p[16], row[4], sum[4];
            for (int i = 0; i < 16; i++) p[i] = _mm_stream_load_si128((__m128i *)(uintptr_t)(at + i));
            for (int i = 0; i < 4; i++) { // two rows of eight pixels become one of four
                const __m128i a = _mm_avg_epu8(p[4 * i], p[4 * i + 1]), b = _mm_avg_epu8(p[4 * i + 2], p[4 * i + 3]);
                row[i] = _mm_avg_epu8(_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), 0x88)),
                                      _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), 0xdd)));
                sum[i] = _mm_maddubs_epi16(row[i], ky);
            }
            const __m128i y = _mm_packus_epi16(_mm_add_epi16(_mm_srai_epi16(_mm_add_epi16(_mm_hadd_epi16(sum[0], sum[1]), round), 7), black),
                                               _mm_add_epi16(_mm_srai_epi16(_mm_add_epi16(_mm_hadd_epi16(sum[2], sum[3]), round), 7), black));
            uint8_t *const l = light + (ty * stride + tx) * 4;
            uint32_t four[4];
            _mm_storeu_si128((__m128i *)four, y);
            for (int i = 0; i < 4; i++) memcpy(l + (uint32_t)i * stride, &four[i], 4);
            const __m128i a = _mm_avg_epu8(row[0], row[1]), b = _mm_avg_epu8(row[2], row[3]);
            const __m128i c = _mm_avg_epu8(_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), 0x88)),
                                           _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), 0xdd)));
            const __m128i uv = _mm_add_epi16(_mm_srai_epi16(_mm_add_epi16(_mm_hadd_epi16(_mm_maddubs_epi16(c, ku), _mm_maddubs_epi16(c, kv)), round), 7), grey);
            const __m128i pairs = _mm_packus_epi16(_mm_unpacklo_epi16(uv, _mm_srli_si128(uv, 8)), _mm_setzero_si128()); // u v u v, two rows
            uint8_t *const k = colour + (ty * stride / 2 + tx) * 4;
            _mm_storel_epi64((__m128i *)four, pairs);
            memcpy(k, &four[0], 4), memcpy(k + stride, &four[1], 4);
        }
}
#endif

// ---- where the picture is, from the commands a game sends to the graphics chip: each says what it draws into
// (CB_COLOR0_BASE and the registers after it), and the last one before a flip is the picture that is flipped.
typedef struct { uint64_t at; uint32_t pitch, info, attrib; } shot_target;
enum { SHOT_TARGETS = 6 };
typedef struct { shot_target last[SHOT_TARGETS]; uint32_t seen; } shot_targets; // the newest at (seen - 1) % SHOT_TARGETS

static inline void shot_commands(shot_targets *t, const uint32_t *p, uint32_t words)
{
    enum { SET_CONTEXT = 0x69, BASE = 0x318, PITCH = 0x319, INFO = 0x31c, ATTRIB = 0x31d };
    for (uint32_t i = 0; i < words;) {
        const uint32_t head = p[i];
        if (head >> 30 == 2) { i++; continue; } // a filler of one word
        if (head >> 30 != 3) return;            // not a command: the end, or something we do not know
        const uint32_t n = (head >> 16 & 0x3fff) + 1;
        if (n > words - i - 1) return;
        if ((head >> 8 & 0xff) == SET_CONTEXT && n >= 2) {
            const uint32_t first = p[i + 1] & 0xffff, count = n - 1;
            const uint32_t *const value = p + i + 2;
            if (first <= BASE && BASE < first + count && value[BASE - first]) {
                shot_target *now = &t->last[t->seen % SHOT_TARGETS];
                const uint64_t at = (uint64_t)value[BASE - first] << 8;
                if (!t->seen || t->last[(t->seen - 1) % SHOT_TARGETS].at != at) t->seen++;
                else now = &t->last[(t->seen - 1) % SHOT_TARGETS];
                memset(now, 0, sizeof *now);
                now->at = at;
            }
            if (t->seen) {
                shot_target *now = &t->last[(t->seen - 1) % SHOT_TARGETS];
                if (first <= PITCH && PITCH < first + count) now->pitch = ((value[PITCH - first] & 0x7ff) + 1) * 8;
                if (first <= INFO && INFO < first + count) now->info = value[INFO - first];
                if (first <= ATTRIB && ATTRIB < first + count) now->attrib = value[ATTRIB - first];
            }
        }
        i += n + 1;
    }
}

// ---- what the second app found out for the plugin, in the file by which it asks for the probe: where
// libSceVideoOut keeps the addresses of the pictures an app has registered. The plugin comes into a game after
// the game has done that.
#define SHOT_PLACE_MAGIC 0x31544853u
typedef struct { uint32_t magic, segment, offset, step; } shot_place; // step: from one picture's address to the next one's
