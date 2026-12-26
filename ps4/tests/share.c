// SPDX-License-Identifier: AGPL-3.0-or-later
// Go Live's picture (ps4/prx/share.c, venc.c), both ways, on the Mac: the plugin and the console's encoder are
// simulated here; x264 is the real one. What comes out is given to ffmpeg, which decodes it and compares.
//   share_test <folder>
#include <assert.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../prx/share.h"
#include "../prx/share_file.h"
#include "../prx/sound.h"
#include "../prx/venc.h"
#include "broadcast.h"
#include "stream.h"

static int method, bitrate, size, rate_asked, nitro, stopped, sound_on, sounds;
int prefs_get(const char *key) { return !strcmp(key, "golive_method") ? method : !strcmp(key, "golive_bitrate") ? bitrate : !strcmp(key, "golive_size") ? size : !strcmp(key, "golive_fps") ? rate_asked : !strcmp(key, "golive_sound") ? !nitro : 0; }
// The sound has a test of its own (sound.c).
void sound_start(void (*to)(const uint8_t *, size_t)) { assert(to && !sound_on), sound_on = 1, sounds++; }
void sound_stop(void) { sound_on = 0; }
int sound_state(void) { return sound_on; }
void sound_call(const int16_t *stereo, int frames) { (void)stereo, (void)frames; }
void sound_moved(void) {}
int chat_nitro_streams(void) { return nitro; }
void stream_stop(void) { stopped++; }
int64_t tls_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static char said[1 << 16];
static pthread_mutex_t saying = PTHREAD_MUTEX_INITIALIZER;
void log_printf(const char *f, ...)
{
    pthread_mutex_lock(&saying);
    va_list a;
    va_start(a, f);
    const size_t n = strlen(said);
    vsnprintf(said + n, sizeof said - n, f, a);
    va_end(a);
    strncat(said, "\n", sizeof said - strlen(said) - 1);
    pthread_mutex_unlock(&saying);
}

// ---- where the pictures go
static FILE *out;
static int taken, keys, waiting_shown;
static size_t taken_bytes;
static void on_video(const uint8_t *au, size_t n, int key)
{
    (void)key;
    int fps, kbps;
    if (bc_seen(&fps, &kbps)[0]) { // the words for no game
        waiting_shown++;
        return;
    }
    for (size_t i = 0; i + 4 < n; i++) keys += au[i] == 0 && au[i + 1] == 0 && au[i + 2] == 1 && (au[i + 3] & 31) == 5 && (i == 0 || (au[i + 4] & 0x80)); // first slice of an IDR
    fwrite(au, 1, n, out);
    taken++, taken_bytes += n;
}
static const bc_sink sink = {.video = on_video};
static int wait_for(const char *state, int ms)
{
    for (; ms > 0 && strcmp(bc_state(), state) != 0; ms -= 5) usleep(5000);
    return strcmp(bc_state(), state) == 0;
}

// ---- the plugin
static char folder[300], file[400];
static volatile int plugin_on;
static uint32_t say_instead;
static void paint(uint8_t *p, int w, int h, int n) // moves, and has something in it
{
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) p[y * w + x] = (uint8_t)(16 + (x + 3 * n + (y / 32 & 1) * 90) % 200);
    for (int y = 0; y < h / 2; y++)
        for (int x = 0; x < w / 2; x++) p[w * h + y * w + 2 * x] = (uint8_t)(90 + (y + n) % 70), p[w * h + y * w + 2 * x + 1] = (uint8_t)(110 + x % 50);
}
static void *plugin(void *raw) // writes the pictures it sent to `raw`, for the comparison
{
    static uint8_t picture[SHARE_BYTES];
    int fd = -1, n = 0;
    share_head h = {0};
    uint32_t beat = 0;
    for (int64_t next = tls_now_ms(); plugin_on;) {
        const int64_t left = (next += 33) - tls_now_ms();
        if (left > 12) usleep((useconds_t)(left - 12) * 1000); // on battery the Mac makes each sleep up to 10 ms longer
        while (tls_now_ms() < next) {}
        if (fd < 0 && (fd = open(file, O_RDWR)) < 0) continue;
        if (pread(fd, &h, offsetof(share_head, seq), 0) != (ssize_t)offsetof(share_head, seq) || !h.rate) continue;
        if (h.beat == beat && !n) continue; // is anyone there?
        beat = h.beat;
        if (say_instead) {
            pwrite(fd, &say_instead, 4, offsetof(share_head, state));
            continue;
        }
        paint(picture, SHARE_WIDTH, SHARE_HEIGHT, n);
        pwrite(fd, picture, SHARE_BYTES, share_slot(h.seq + 1));
        h.seq++, h.state = SHARE_SENDING, h.width = SHARE_WIDTH, h.height = SHARE_HEIGHT, h.copy_us = 900, h.half_us = 4200;
        pwrite(fd, &h.seq, sizeof h - offsetof(share_head, seq), offsetof(share_head, seq));
        fwrite(picture, 1, SHARE_BYTES, raw);
        n++;
    }
    if (fd >= 0) close(fd);
    return NULL;
}

// ---- the console's encoder: gives the pictures of a file one after another
static struct { int made, given, die_at, silent, refuse, opened, closed, key_type, lines, fps, kbps; } fake;
// The console draws the screen for the encoder only when asked, and not at once; without that the encoder waits 100 ms
// for a picture and gives up (seen on the PS4, 26.12.2026: the first Go Live found it on, the later ones did not).
static struct { int on, fps, lines, never, no60, asked; int64_t since; } screen;
int venc_screen(int lines, int fps)
{
    if (!lines) return screen.on = 0;
    assert(!screen.on), screen.asked++;
    if (screen.never || (screen.no60 && fps > 30)) return (int)0x809a0082;
    screen.on = 1, screen.lines = lines, screen.fps = fps, screen.since = tls_now_ms();
    return 0;
}
static int f_preset(int s, int p, int k, int m, void *c, void *r, void *t) { (void)r, (void)t; assert(s == 0 && p == 0 && m == 0); fake.lines = k >> 8 == 1 ? 720 : k >> 8 == 3 ? 540 : 360, fake.fps = k & 1 ? 60 : 30; ((uint32_t *)c)[7] = (uint32_t)fake.lines * 16 / 9, ((uint32_t *)c)[9] = (uint32_t)fake.lines; return 0; }
static int f_sizes(const void *c, uint64_t *a, uint64_t *b) { (void)c; *a = 1000, *b = 100000; return 0; }
static int f_create(const void *c, uint32_t *const *x, void *memory, const uint32_t *size, void **e) { (void)c; assert(memory && (int)size[1] == fake.lines && size[0] == size[1] * 16 / 9 && (fake.fps == 60 ? !x : x[0][0] == 1)); if (fake.refuse) return (int)0x80bf0001; *e = &fake, fake.opened++; return 0; }
static int f_start(void *e, const uint32_t *r) { assert(e && r[6] == (uint32_t)fake.fps); return 0; }
static int f_end(void *e) { assert(e == &fake); fake.closed++; return 0; }
static int f_sync(void *e, uint32_t *n)
{
    (void)e;
    if (!screen.on || tls_now_ms() - screen.since < 150 || screen.lines != fake.lines || screen.fps != fake.fps) return usleep(100000), (int)0x80bf0001;
    usleep(10000);
    if (fake.silent) return (int)0x80bf0010;
    if (fake.die_at && fake.made >= fake.die_at) return (int)0x80bf0011;
    *n = fake.made % 5 == 4 ? 2 : 1; // now and then two at once
    fake.made += (int)*n;
    return 0;
}
static int f_get(void *e, uint64_t *u) // size, where
{
    (void)e;
    static const uint8_t au[] = {0, 0, 0, 1, 0x41, 0x9a};
    assert(u[0] == VENC_MOST);
    memcpy((void *)u[1], au, sizeof au);
    u[0] = sizeof au, fake.given++;
    return 0;
}
static int f_bits(void *e, const uint32_t *b) { (void)e; assert(b[1] == 2 * b[0]); fake.kbps = (int)b[0] / 1000; return 0; }
static int f_type(void *e, const int32_t *t) { (void)e; fake.key_type = *t; return 0; }
static int no_library;
void *venc_symbol(const char *name)
{
    static const struct { const char *name; void *at; } all[] = {
        {"QueryPreset", f_preset}, {"QueryMemorySize", f_sizes}, {"CreateEncoder", f_create}, {"StartSequence", f_start}, {"StopSequence", f_end},
        {"DeleteEncoder", f_end}, {"SyncEncode", f_sync}, {"GetAuData", f_get}, {"SetBitRate", f_bits}, {"SetPictureType", f_type}};
    for (size_t i = 0; !no_library && i < sizeof all / sizeof *all; i++)
        if (strcmp(name + strlen("sceVencCore"), all[i].name) == 0) return all[i].at;
    return NULL;
}
static int lent;
void *venc_memory(size_t size, uint64_t *physical) { *physical = 0x1000, lent++; return malloc(size); }
void venc_give_back(void *p, size_t size, uint64_t physical) { assert(size && physical == 0x1000); lent--, free(p); }

int main(int argc, char **argv)
{
    assert(argc > 1);
    snprintf(folder, sizeof folder, "%s", argv[1]);
    mkdir(folder, 0755);
    snprintf(file, sizeof file, "%s/" SHARE_FILE, folder);
    share_folder(folder);
    bc_set_sink(&sink);
    char path[400];
    int w, h, fps;

    // 1. The game's picture: compressed, decoded again, and compared with what the plugin gave.
    method = 1, plugin_on = 1;
    snprintf(path, sizeof path, "%s/game.h264", folder), out = fopen(path, "wb");
    snprintf(path, sizeof path, "%s/game.nv12", folder);
    FILE *raw = fopen(path, "wb");
    pthread_t t;
    pthread_create(&t, NULL, plugin, raw);
    assert(bc_start() == 0 && strcmp(bc_state(), "off") != 0);
    assert(wait_for("live", 3000));
    usleep(1000000);
    const int before = keys;
    assert(waiting_shown == 1); // until the first one came
    bc_request_keyframe();
    usleep(1000000);
    bc_profile(&w, &h, &fps);
    assert(w == 960 && h == 540 && fps == 30);
    plugin_on = 0, pthread_join(t, NULL); // the last pictures are taken before the end
    usleep(100000);
    bc_stop();
    assert(wait_for("off", 1000));
    fclose(out), fclose(raw);
    printf("the game's picture: %d pictures, %d of them key, %zu KB\n", taken, keys, taken_bytes >> 10);
    assert(taken >= 40 && before == 1 && keys == 2 && stopped == 0);
    uint32_t rate = 1;
    const int fd = open(file, O_RDONLY);
    assert(pread(fd, &rate, 4, 0) == 4 && rate == 0); // the plugin is told to stop
    close(fd);
    out = fopen("/dev/null", "wb");

    // 2. The plugin says why not: the user reads it, and the stream at Discord ends.
    say_instead = SHARE_NO_MEMORY, plugin_on = 1;
    pthread_create(&t, NULL, plugin, NULL);
    assert(bc_start() == 0 && wait_for("error", 3000));
    printf("refused: %s\n", bc_error());
    assert(strstr(bc_error(), "no memory") && strstr(bc_error(), "other method"));
    usleep(20000);
    assert(stopped == 1);
    plugin_on = 0, pthread_join(t, NULL);
    bc_forget_error();
    assert(strcmp(bc_state(), "off") == 0 && !bc_error()[0]);

    // 2b. No game on the screen: viewers read so, and the user too, until there is one.
    say_instead = 0, waiting_shown = taken = 0;
    int kbps;
    assert(bc_start() == 0 && wait_for("live", 500));
    usleep(1200000);
    assert(waiting_shown >= 2 && waiting_shown <= 4 && !taken && strstr(bc_seen(&fps, &kbps), "Open a game"));
    plugin_on = 1, raw = fopen("/dev/null", "wb");
    pthread_create(&t, NULL, plugin, raw);
    usleep(3000000);
    assert(taken > 60 && !bc_seen(&fps, &kbps)[0] && fps >= 25 && fps <= 31 && kbps > 0);
    printf("without a game: %d pictures of the words, then %d of the game, %d a second, %d kbit/s\n", waiting_shown, taken, fps, kbps);
    plugin_on = 0, pthread_join(t, NULL), fclose(raw);
    usleep(1800000);
    assert(strstr(bc_seen(&fps, &kbps), "Open a game")); // and when it leaves
    bc_stop();
    assert(wait_for("off", 1000));

    // 3. The console's encoder: every picture goes out, a key one is asked for, and everything is given back.
    method = 0, taken = 0;
    assert(bc_start() == 0 && wait_for("live", 1000));
    bc_request_keyframe();
    usleep(300000);
    bc_stop();
    assert(bc_start() == 0); // at once again: waits for the first to end
    assert(wait_for("live", 1000));
    bc_stop();
    assert(wait_for("off", 1000));
    printf("the PS4's encoder: %d pictures made, %d taken, %d sent; opened %d times, closed %d, output %s\n", fake.made, fake.given, taken, fake.opened, fake.closed / 2, screen.on ? "on" : "off");
    assert(taken >= 20 && fake.given - taken <= 2 && /* one may come as it is stopped, twice */ fake.key_type == 2 && lent == 0 && !screen.on && fake.closed == 2 * fake.opened);
    bc_profile(&w, &h, &fps);
    assert(w == 1280 && h == 720 && fps == 30 && fake.kbps == 4000); // Auto, without Nitro

    // 3b. Sizes and rates, asked for or Auto; the other rate when the console does not give the first.
    static const struct { int size, rate, nitro, no60, lines, fps, kbps; } cases[] = {
        {0, 0, 1, 0, 720, 60, 6000}, {1, 1, 1, 0, 720, 30, 4000}, {2, 2, 0, 0, 540, 60, 3750}, {2, 1, 0, 0, 540, 30, 2500}, {3, 0, 0, 0, 360, 30, 1200}, {3, 2, 0, 0, 360, 60, 1800}, {0, 2, 0, 1, 720, 30, 4000}};
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        size = cases[i].size, rate_asked = cases[i].rate, nitro = cases[i].nitro, screen.no60 = cases[i].no60;
        assert(bc_start() == 0 && wait_for("live", 5000));
        bc_profile(&w, &h, &fps);
        printf("size %d, rate %d, Nitro %d%s: %d x %d at %d, %d kbit/s\n", size, rate_asked, nitro, screen.no60 ? ", 60 refused" : "", w, h, fps, fake.kbps);
        assert(h == cases[i].lines && w == h * 16 / 9 && fps == cases[i].fps && fake.kbps == cases[i].kbps);
        assert(bc_sound() == !nitro); // in this test the setting follows it
        bc_stop();
        assert(wait_for("off", 1000) && !screen.on && lent == 0);
    }
    size = rate_asked = nitro = screen.no60 = 0;

    // 3c. The output is taken away in the middle (a game that starts): asked for again, and the stream goes on.
    assert(bc_start() == 0 && wait_for("live", 3000));
    const int asked = screen.asked, had = taken;
    screen.on = 0;
    usleep(1000000);
    assert(!strcmp(bc_state(), "live") && screen.asked > asked && taken > had + 20);
    bc_stop();
    assert(wait_for("off", 1000));

    // 3d. The console never draws for us: said, after both rates.
    screen.never = 1, stopped = 0;
    assert(bc_start() == 0 && wait_for("error", 8000));
    printf("refused: %s\n", bc_error());
    assert(strstr(bc_error(), "gives no picture") && lent == 0);
    screen.never = 0;

    // 4. It is not there, it refuses, it stops.
    no_library = 1;
    assert(bc_start() == 0 && wait_for("error", 8000));
    printf("refused: %s\n", bc_error());
    no_library = 0, fake.refuse = 1;
    assert(bc_start() == 0 && wait_for("error", 8000));
    printf("refused: %s\n", bc_error());
    fake.refuse = 0, fake.made = 0, fake.die_at = 6;
    assert(bc_start() == 0 && wait_for("error", 9000));
    printf("refused: %s\n", bc_error());
    assert(strstr(bc_error(), "stopped") && lent == 0);
    if (getenv("SAY")) fputs(said, stdout);
    assert(sounds > 5 && !sound_on);
    puts("share_test: ok");
    return 0;
}
