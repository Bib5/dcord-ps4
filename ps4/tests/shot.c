// SPDX-License-Identifier: AGPL-3.0-or-later
// A game's picture out of the graphics chip's memory (ps4/prx/shot.h), and the commands that copy it.
#include "../prx/shot.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { W = 1920, H = 1080, PAD = 1088 };
static uint32_t *flat, *tiled;

static uint32_t colour_at(uint32_t x, uint32_t y) // smooth, with an edge now and then
{
    const uint32_t r = x * 255 / W, g = y * 255 / H, b = (x / 64 + y / 64) % 2 ? 220 : 30;
    return r | g << 8 | b << 16 | 0xff000000u;
}
static int near(int a, int b, int by) { return abs(a - b) <= by; }

static void pieces(void) // no two pixels share a place, and none is outside the picture's memory
{
    uint8_t *used = calloc(W * PAD, 1);
    for (uint32_t y = 0; y < PAD; y++)
        for (uint32_t x = 0; x < W; x++) {
            const uint32_t at = shot_piece(x / 8, y / 8, W) / 4 + shot_pixel(x % 8, y % 8);
            assert(at < W * PAD && !used[at]);
            used[at] = 1;
            if (y < H) tiled[at] = flat[y * W + x];
        }
    free(used);
    assert(shot_piece(0, 0, W) == 0 && shot_piece(1, 0, W) == 1 << 8);
    assert(shot_piece(16, 0, W) == (1 << 15 | 1 << 12 | 0)); // the next block of 128 pixels
}

static void half(int bgr)
{
    static uint8_t light[W / 2 * H / 2], colour[W / 2 * H / 4];
    memset(light, 0, sizeof light), memset(colour, 0, sizeof colour);
    shot_half((const uint8_t *)tiled, W, W, H, bgr, light, colour, W / 2);
    int worst = 0;
    for (int y = 0; y < H / 2; y++)
        for (int x = 0; x < W / 2; x++) {
            double c[3] = {0};
            for (int k = 0; k < 4; k++) {
                const uint32_t p = flat[(2 * y + k / 2) * W + 2 * x + k % 2];
                for (int i = 0; i < 3; i++) c[bgr ? 2 - i : i] += (p >> 8 * i & 255) / 4.0;
            }
            const int want = (int)(16 + 219 * (0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]) / 255 + 0.5);
            const int off = abs(light[y * W / 2 + x] - want);
            if (off > worst) worst = off;
        }
    assert(worst <= 3);
    int far = 0;
    for (int y = 0; y < H / 4; y++)
        for (int x = 0; x < W / 4; x++) {
            double c[3] = {0};
            for (int k = 0; k < 16; k++) {
                const uint32_t p = flat[(4 * y + k / 4) * W + 4 * x + k % 4];
                for (int i = 0; i < 3; i++) c[bgr ? 2 - i : i] += (p >> 8 * i & 255) / 16.0;
            }
            const double l = 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
            const uint8_t *uv = colour + y * W / 2 + 2 * x;
            if (!near(uv[0], (int)(128.5 + 224 * (c[2] - l) / 1.8556 / 255), 3) || !near(uv[1], (int)(128.5 + 224 * (c[0] - l) / 1.5748 / 255), 3)) far++;
        }
    assert(far == 0);
    printf("half size, %s first: light off by at most %d, colour by at most 3\n", bgr ? "blue" : "red", worst);
}

static void copy(void) // the commands, carried out here as the graphics chip would
{
    uint32_t p[SHOT_COPY_WORDS];
    const uint64_t from = 0x200a00000, to = 0x9ff000000, label = 0x9ffffff00;
    for (uint32_t bytes = 4; bytes <= SHOT_COPY_MOST; bytes = bytes * 3 + 4) {
        const uint32_t n = shot_copy(p, from, to, bytes, label, 77);
        uint32_t done = 0, i = 0;
        for (; i < n && (p[i] >> 8 & 0xff) == 0x50; i += 7) {
            assert(p[i] >> 30 == 3 && (p[i] >> 16 & 0x3fff) == 5);
            assert((p[i + 2] | (uint64_t)p[i + 3] << 32) == from + done && (p[i + 4] | (uint64_t)p[i + 5] << 32) == to + done);
            assert(p[i + 6] && p[i + 6] < 1u << 21); // what the field holds
            done += p[i + 6];
            assert(p[i + 1] == (done == bytes ? 1u << 31 : 0));
        }
        assert(done == bytes && i + 5 == n && (p[i] >> 8 & 0xff) == 0x37 && (p[i] >> 16 & 0x3fff) == 3);
        assert((p[i + 2] | (uint64_t)p[i + 3] << 32) == label && p[i + 4] == 77);
    }
    assert(shot_copy(p, from, to, SHOT_COPY_MOST, label, 1) == SHOT_COPY_WORDS && shot_copy(p, from, to, SHOT_COPY_MOST + 1, label, 1) == 0);
}

int main(void)
{
    flat = malloc(W * H * 4);
    assert(posix_memalign((void **)&tiled, 4096, W * PAD * 4) == 0);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) flat[y * W + x] = colour_at(x, y);
    pieces(), half(0), half(1), copy();
    puts("shot_test: ok");
    return 0;
}
