// SPDX-License-Identifier: AGPL-3.0-or-later
// A game's picture out of the graphics chip's memory (ps4/prx/shot.h), and the commands that say where it is.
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

static uint32_t set(uint32_t *p, uint32_t first, uint32_t n, const uint32_t *v)
{
    p[0] = 3u << 30 | n << 16 | 0x69 << 8, p[1] = first;
    memcpy(p + 2, v, n * 4);
    return n + 2;
}
static void commands(void)
{
    uint32_t p[64] = {0}, n = 0;
    shot_targets t = {0};
    p[n++] = 3u << 30 | 1 << 16 | 0x10 << 8, p[n++] = 0x69000000, p[n++] = 0x318; // a filler with something inside
    p[n++] = 2u << 30;
    n += set(p + n, 0x318, 6, (uint32_t[]){0x1234500, 1919 >> 3, 0, 0, 0xabc, 0xdef}); // base, pitch, slice, view, info, attrib
    n += set(p + n, 0x200, 2, (uint32_t[]){1, 2});
    n += set(p + n, 0x318, 1, (uint32_t[]){0x5550000});
    n += set(p + n, 0x319, 1, (uint32_t[]){159});
    shot_commands(&t, p, n);
    assert(t.seen == 2 && t.last[0].at == 0x123450000 && t.last[0].pitch == 1920 && t.last[0].info == 0xabc && t.last[0].attrib == 0xdef);
    assert(t.last[1].at == 0x555000000 && t.last[1].pitch == 1280);
    for (uint32_t cut = 0; cut <= n; cut++) shot_commands(&t, p, cut); // cut short anywhere: no reading past the end
    for (int i = 0; i < 64; i++) p[i] = (uint32_t)rand() * 2654435761u;
    shot_commands(&t, p, 64);
}

int main(void)
{
    flat = malloc(W * H * 4);
    assert(posix_memalign((void **)&tiled, 4096, W * PAD * 4) == 0);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) flat[y * W + x] = colour_at(x, y);
    pieces(), half(0), half(1), commands();
    puts("shot_test: ok");
    return 0;
}
