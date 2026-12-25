// SPDX-License-Identifier: AGPL-3.0-or-later
// A picture that the plugin kept as it lay in the graphics chip's memory (ps4/prx/shot.h), put in order: PPM.
// Usage: shot_view <file> <pitch> <height> [bgr] [flat] > picture.ppm     flat: it was not in pieces after all
#include "../prx/shot.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    int bgr = 0, flat = 0;
    for (int i = 4; i < argc; i++) bgr |= strcmp(argv[i], "bgr") == 0, flat |= strcmp(argv[i], "flat") == 0;
    FILE *f = argc > 3 ? fopen(argv[1], "rb") : NULL;
    const uint32_t pitch = argc > 3 ? (uint32_t)atoi(argv[2]) : 0, height = argc > 3 ? (uint32_t)atoi(argv[3]) : 0;
    if (!f || !pitch || pitch % 128 || !height) return fputs("shot_view <file> <pitch, a multiple of 128> <height> [bgr] [flat]\n", stderr), 1;
    const size_t all = (size_t)pitch * ((height + 63) / 64 * 64) * 4;
    uint8_t *p = calloc(all, 1);
    const size_t got = p ? fread(p, 1, all, f) : 0;
    fprintf(stderr, "%zu bytes of %zu\n", got, all);
    printf("P6 %u %u 255\n", pitch, height);
    for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < pitch; x++) {
            const uint8_t *c = p + (flat ? ((size_t)y * pitch + x) * 4 : shot_piece(x / 8, y / 8, pitch) + 4 * (size_t)shot_pixel(x % 8, y % 8));
            putchar(c[bgr ? 2 : 0]), putchar(c[1]), putchar(c[bgr ? 0 : 2]);
        }
    return 0;
}
