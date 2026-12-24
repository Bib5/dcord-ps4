// SPDX-License-Identifier: AGPL-3.0-or-later
// The probe on the screen (ps4/prx/screen.h), without a console: what it remembers of the buffers a
// game registers and of its flips, when it decides to write a line, and what the line says.
#include "../prx/screen.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int bad;

// The line the probe would write in this second, or "" when it keeps quiet. The plugin's thread asks
// for one about once a second, which is what the clock here does.
static const char *line(screen_probe *p, uint32_t second)
{
    static char out[SCREEN_REPORT];
    const int32_t n = screen_report(p, out, (int32_t)sizeof out, second * 1000);
    assert(n == (int32_t)strlen(out) && n < (int32_t)sizeof out);
    return out;
}

static void same(const char *got, const char *want)
{
    if (strcmp(got, want) == 0) return;
    printf("FAIL: the line is\n  %s\nand it should be\n  %s\n", got, want);
    bad = 1;
}

// A game that registers its buffers and flips them while the plugin is watching.
static void watching(void)
{
    screen_probe p;
    screen_begin(&p);
    same(line(&p, 0), ""); // the first second only starts the clock
    same(line(&p, 1), "");

    void *at[2] = {(void *)0x12300000, (void *)0x12500000};
    screen_registered(&p, 1, 0, at, 2, 0);
    screen_attribute(&p, 0x80002200, 0, 0, 1920, 1080, 1920);
    // News of the buffers does not wait for the thirty seconds, and goes out once.
    same(line(&p, 2),
         "screen: nothing seen, no port yet; 2 buffers from 0 on handle 1 at 0x12300000, 0x12500000;"
         " 1920 x 1080, pitch 1920, format 0x80002200, tiling 0, aspect 0");
    same(line(&p, 3), "");

    screen_flipped(&p, 1, 1, 0);
    same(line(&p, 4), "screen: 1 flip caught in all, buffer 1"); // the console has not answered yet
    screen_looked(&p, 1800, 1, 0);
    same(line(&p, 5), "screen: 1800 flips in all, buffer 1"); // every flip since the game started
    screen_looked(&p, 1860, 0, 0);
    same(line(&p, 6), "screen: 60 flips, buffer 0"); // and from here on, the ones of that second
    same(line(&p, 7), "");
    screen_looked(&p, 1860, 0, 0);
    same(line(&p, 8), ""); // the game put nothing new on the screen

    // The same addresses again say so; other ones are news again.
    screen_registered(&p, 1, 0, at, 2, 0);
    same(line(&p, 9),
         "screen: 1860 flips in all, buffer 0, handle 1, 1 caught, shown in 3 looks 0:2 1:1;"
         " 2 buffers from 0 on handle 1 at 0x12300000, 0x12500000, the addresses stayed the same;"
         " 1920 x 1080, pitch 1920, format 0x80002200, tiling 0, aspect 0");
    at[1] = (void *)0x12900000;
    screen_registered(&p, 1, 0, at, 2, 0);
    screen_looked(&p, 1920, 1, 0);
    same(line(&p, 10),
         "screen: 1920 flips in all, buffer 1, handle 1, 1 caught, shown in 4 looks 0:2 1:2;"
         " 2 buffers from 0 on handle 1 at 0x12300000, 0x12900000, the addresses changed 1 time;"
         " 1920 x 1080, pitch 1920, format 0x80002200, tiling 0, aspect 0");
}

// A game that was already running when the plugin arrived registered its buffers long before, so only
// the flips are seen. A game that reaches the screen its own way shows nothing at all.
static void arrived_late(void)
{
    screen_probe p;
    screen_begin(&p);
    same(line(&p, 0), "");
    screen_flipped(&p, 1, 0, 0);
    screen_looked(&p, 100000, 0, 0);
    same(line(&p, 1), "screen: 100000 flips in all, buffer 0");
    for (uint32_t second = 2; second <= 30; second++) {
        char want[SCREEN_REPORT];
        screen_looked(&p, 100000 + 60 * (second - 1), (int32_t)(second % 2), 0);
        // Thirty seconds after the first line, the whole of what the probe knows goes out instead.
        if (second < 30)
            snprintf(want, sizeof want, "screen: 60 flips, buffer %u", second % 2);
        else
            snprintf(want, sizeof want,
                     "screen: 101740 flips in all, buffer 0, handle 1, 1 caught, shown in 30 looks 0:16 1:14;"
                     " no buffers registered while the plugin watched; no attribute asked for");
        same(line(&p, second), want);
    }

    screen_probe quiet;
    screen_begin(&quiet);
    same(line(&quiet, 100), "");
    same(line(&quiet, 129), "");
    same(line(&quiet, 130),
         "screen: nothing seen, no port yet; no buffers registered while the plugin watched; no attribute asked for");
}

// What the console refuses, what is out of the ordinary, and a line that does not fit.
static void trouble(void)
{
    const int32_t no_handle = (int32_t)0x80290003;
    screen_probe p;
    screen_begin(&p);
    same(line(&p, 0), "");
    screen_flipped(&p, 2, 9, no_handle); // a buffer past the ones we count, and refused
    screen_looked(&p, 0, -1, no_handle);
    assert(p.looks == 0 && p.flips == 0 && p.shown_apart == 0); // a refused answer tells us nothing
    same(line(&p, 1), "screen: 1 flip caught in all, buffer 9");
    same(line(&p, 31),
         "screen: 1 flip caught in all, buffer 9, handle 2, 1 refused, the port says 0x80290003;"
         " no buffers registered while the plugin watched; no attribute asked for");

    void *many[SCREEN_BUFFERS + 1];
    for (int32_t i = 0; i <= SCREEN_BUFFERS; i++) many[i] = (char *)0x40000000 + i * 0x100000;
    screen_registered(&p, 1, 2, many, SCREEN_BUFFERS + 1, 0);
    screen_looked(&p, 7, 10, 0);
    assert(p.count == SCREEN_BUFFERS + 1 && p.shown_apart == 1);
    const char *whole = line(&p, 32);
    assert(strstr(whole, "shown in 1 look, 1 of another buffer;") != NULL);
    assert(strstr(whole, "9 buffers from 2 on handle 1 at 0x40000000, ") != NULL);
    assert(strstr(whole, "0x40700000 and more;") != NULL); // the addresses past the eighth are not kept

    // However short the room, the line stays inside it and ends where it says it does.
    screen_probe cut = p;
    cut.news = 1;
    char small[40];
    memset(small, '?', sizeof small);
    const int32_t n = screen_report(&cut, small, 24, 33000);
    assert(n == 23 && small[23] == 0 && small[24] == '?' && strncmp(small, whole, 23) == 0);
    assert(screen_report(&cut, small, 0, 34000) == 0);
}

int main(void)
{
    watching();
    arrived_late();
    trouble();
    if (bad) return 1;
    puts("screen_test: ok");
    return 0;
}
