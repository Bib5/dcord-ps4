// SPDX-License-Identifier: AGPL-3.0-or-later
// Go Live's sound (ps4/prx/sound.c) against a sound service that writes as the console's own does: periods of 256
// frames, two rings of one pair of channels. The service has another "full" too, with three pairs in blocks; which one
// there is, the head's size says. Right after each ring nothing may be read. A game plays, someone speaks.
#include <assert.h>
#include <math.h>
#include <opus.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../prx/sound.h"

int64_t tls_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static char said[1 << 14];
static pthread_mutex_t saying = PTHREAD_MUTEX_INITIALIZER;
void log_printf(const char *f, ...)
{
    char line[300];
    va_list a;
    va_start(a, f), vsnprintf(line, sizeof line, f, a), va_end(a);
    pthread_mutex_lock(&saying);
    snprintf(said + strlen(said), sizeof said - strlen(said), "       %s\n", line);
    pthread_mutex_unlock(&saying);
}

// ---- the console
enum { RATE = 48000, PERIOD = 256, DELAY = RATE * 130 / 1000, SECONDS = 9, CALL = 960 };
typedef struct { uint32_t size, next, time, end; } head;
enum { SIZE = 0x10000, IN_BLOCKS = 0xf010 };
static char *restrict_memory, *full_memory;
static char *memory_with_an_end(void)
{
    char *const p = mmap(NULL, 2 * SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(p != MAP_FAILED && mprotect(p + SIZE, SIZE, PROT_NONE) == 0);
    return p;
}
static int full_size = SIZE;
static atomic_int nonsense; // the head says anything at all
static int full_later; // us between the two rings' writing
static float game[SECONDS * RATE * 2], voice[SECONDS * RATE]; // what is played, and who speaks (from second 1 on)
static float voice_to = 5;
static atomic_int serving, absent, stuck, opened;
static int game_plays, voice_restricted;

const void *sound_memory(int which)
{
    opened++;
    return absent ? NULL : which == SOUND_FULL ? full_memory : restrict_memory;
}
void sound_give_back(const void *p) { assert(p), opened--; }

static float next_noise(uint32_t *seed) { return (float)(*seed = *seed * 1664525 + 1013904223) / 2147483648.0f - 1; }
static void compose(void)
{
    uint32_t a = 1, b = 77;
    float low = 0, pitch = 0, breath = 0;
    for (int i = 0; i < SECONDS * RATE; i++) {
        const float t = (float)i / RATE;
        low += (next_noise(&a) - low) * 0.05f; // engines and three notes, louder than the voice
        game[2 * i] = 0.35f * low + 0.10f * sinf(2 * (float)M_PI * 220 * t) + 0.06f * sinf(2 * (float)M_PI * 330 * t + sinf(3 * t));
        game[2 * i + 1] = 0.35f * low + 0.10f * sinf(2 * (float)M_PI * 277 * t);
        const float open = t > 1 && t < voice_to ? fmaxf(0, sinf(2 * (float)M_PI * 3.1f * t)) : 0; // syllables
        pitch += (110 + 30 * sinf(5 * t)) / RATE, breath += (next_noise(&b) - breath) * 0.2f;
        float sum = 0;
        for (int k = 1; k < 12; k++) sum += sinf(2 * (float)M_PI * pitch * (float)k) / (float)k;
        voice[i] = open * (0.10f * sum + 0.10f * breath);
    }
}
static float at(int i, int side, int with_voice)
{
    float v = game_plays && i >= 0 && i < SECONDS * RATE ? game[2 * i + side] : 0;
    if (with_voice && i >= DELAY && i - DELAY < SECONDS * RATE) v += voice[i - DELAY] * 0.8f;
    return v;
}
static atomic_int call_on_tv = 1; // without a headset: then it is in "full"
static int menu_sounds; // the console's own, only in "full": a tick of 40 ms twice a second
static float menu(int i) { return menu_sounds && i % (RATE / 2) < RATE / 25 ? 0.05f * sinf(2 * (float)M_PI * 900 * (float)i / RATE) : 0; }
static void put_end(char *memory, uint32_t end)
{
    __atomic_store_n((uint64_t *)(void *)(memory + 8), (uint64_t)end << 32 | (uint32_t)tls_now_ms(), __ATOMIC_RELEASE);
}
static void *service(void *unused)
{
    (void)unused;
    head *const r = (head *)(void *)restrict_memory, *const f = (head *)(void *)full_memory;
    *r = (head){SIZE, 16, 0, 16}, *f = (head){(uint32_t)full_size, 16, 0, 16};
    const int64_t from = tls_now_ms();
    uint32_t re = 16, fe = 16;
    for (uint32_t seed = 5; nonsense && serving; usleep(200)) {
        next_noise(&seed), put_end(restrict_memory, seed % (nonsense == 1 ? 0x12000 : ~0u));
        next_noise(&seed), put_end(full_memory, seed % (nonsense == 1 ? 0x12000 : ~0u));
    }
    for (int i = 0; serving; i += PERIOD) {
        while (serving && (tls_now_ms() - from) * RATE / 1000 < i) usleep(1000);
        if (stuck) { // the service was started again: the ring begins anew
            while (stuck) usleep(1000);
            re = fe = 16;
        }
        for (int k = 0; k < PERIOD; k++) {
            const float v[2] = {at(i + k, 0, !voice_restricted), at(i + k, 1, !voice_restricted)};
            memcpy(restrict_memory + re, v, 8);
            if ((re += 8) == 0x10000) re = 16;
        }
        r->next = re, put_end(restrict_memory, re);
        for (int k = 0; k < PERIOD && full_size == SIZE; k++) {
            const float v[2] = {at(i + k, 0, call_on_tv) + menu(i + k), at(i + k, 1, call_on_tv) + menu(i + k)};
            memcpy(full_memory + fe, v, 8);
            if ((fe += 8) == SIZE) fe = 16;
        }
        if (full_later) usleep((useconds_t)full_later);
        if (full_size == SIZE) {
            f->next = fe, put_end(full_memory, fe);
            continue;
        }
        if (fe + PERIOD * 24 > IN_BLOCKS) fe = 16;
        for (int k = 0; k < PERIOD; k++) {
            const float v[2] = {at(i + k, 0, 1), at(i + k, 1, 1)}, other[2] = {9, 9}; // the other pairs must not be taken
            memcpy(full_memory + fe + k * 8, v, 8), memcpy(full_memory + fe + 0x800 + k * 8, other, 8), memcpy(full_memory + fe + 0x1000 + k * 8, other, 8);
        }
        fe += PERIOD * 24, f->next = fe, put_end(full_memory, fe);
    }
    return NULL;
}
static void *caller(void *unused) // the mixer of the call: 20 ms each, also while nobody speaks (play() in src/voice_audio.c)
{
    (void)unused;
    const int64_t from = tls_now_ms();
    for (int i = 0; serving && i + CALL <= SECONDS * RATE; i += CALL) {
        while ((tls_now_ms() - from) * RATE / 1000 < i) usleep(1000);
        int16_t pcm[2 * CALL];
        for (int k = 0; k < CALL; k++) pcm[2 * k] = pcm[2 * k + 1] = (int16_t)(voice[i + k] * 32767);
        sound_call(pcm, CALL);
    }
    return NULL;
}

// ---- Discord
static float heard[SECONDS * RATE * 2];
static int heard_frames, packets, largest;
static OpusDecoder *decoder;
static int64_t begun;
static int when[SECONDS * 100 + 100]; // each packet: how many ms after the start,
static float tick[SECONDS * 100 + 100], other[SECONDS * 100 + 100]; // how loud the menu's 900 Hz are in it (1: as made), and all the rest
static float most(const float *of, int from, int to)
{
    float v = 0;
    for (int i = 0; i < packets; i++)
        if (when[i] >= from && when[i] < to) v = fmaxf(v, of[i]);
    return v;
}
static void take(const uint8_t *opus, size_t n)
{
    int16_t pcm[2 * 480];
    assert(opus_decode(decoder, opus, (opus_int32)n, pcm, 480, 0) == 480 && packets < SECONDS * 100 + 100);
    float c = 0, s = 0, rest = 0;
    for (int i = 0; i < 480; i++) c += pcm[2 * i] / 32768.0f * cosf(2 * (float)M_PI * 9 * (float)i / 480) / 240, s += pcm[2 * i] / 32768.0f * sinf(2 * (float)M_PI * 9 * (float)i / 480) / 240;
    for (int i = 0; i < 480; i++) rest += powf(pcm[2 * i] / 32768.0f - c * cosf(2 * (float)M_PI * 9 * (float)i / 480) - s * sinf(2 * (float)M_PI * 9 * (float)i / 480), 2) / 480;
    when[packets] = (int)(tls_now_ms() - begun), tick[packets] = sqrtf(c * c + s * s) / 0.05f, other[packets] = sqrtf(rest);
    for (int i = 0; i < 2 * 480 && heard_frames + 480 <= SECONDS * RATE; i++) heard[2 * heard_frames + i] = pcm[i] / 32768.0f;
    if (heard_frames + 480 <= SECONDS * RATE) heard_frames += 480;
    packets++, largest = (int)n > largest ? (int)n : largest;
}
static double like(const float *b, int frames, int stride) // how much of b is in what was heard, at the best offset
{
    double best = 0;
    const int from = RATE * 2, count = RATE; // from its second second on, one of them
    if (heard_frames < from + count) return 0;
    for (int d = -RATE / 5; d < RATE / 5; d += 1) {
        double xy = 0, xx = 0, yy = 0;
        for (int i = 0; i < count; i += 7) {
            const int k = from + i + d;
            const float x = heard[2 * (from + i)], y = k >= 0 && k < frames ? b[k * stride] : 0;
            xy += x * y, xx += x * x, yy += y * y;
        }
        if (xx > 0 && yy > 0 && fabs(xy) / sqrt(xx * yy) > best) best = fabs(xy) / sqrt(xx * yy);
    }
    return best;
}

static int ok = 1;
static void check(const char *what, int good) { printf("%s %s\n", good ? "OK  " : "FAIL", what), ok &= good; }
static void begin(int plays, int restricted)
{
    int err;
    decoder = opus_decoder_create(RATE, 2, &err);
    game_plays = plays, voice_restricted = restricted, serving = 1, begun = tls_now_ms();
    compose();
    static pthread_t a, b;
    pthread_create(&a, NULL, service, NULL), pthread_create(&b, NULL, caller, NULL);
    usleep(30000);
    sound_start(take);
}
static void game_and_voices(void)
{
    begin(1, 1), usleep(6300000);
    const int state = sound_state(), sent = packets;
    sound_stop();
    const double g = like(game, SECONDS * RATE, 2), v = like(voice, SECONDS * RATE, 1);
    printf("     %d packets in 6.3 s, at most %d bytes; of the game in them %.3f, of the voices %.3f\n%s", sent, largest, g, v, said);
    check("viewers hear the game, all of it, and not themselves", state == SOUND_ON && sent > 600 && sent < 640 && g > 0.95 && v < 0.1);
    check("and the voices in \"full\" are not taken for the console's own sounds", !strstr(said, "the call is not in"));
    check("the memory is given back", opened == 0 && sound_state() == SOUND_OFF);
}
static void echo(void)
{
    begin(1, 0), usleep(6300000);
    const int state = sound_state(), sent = packets;
    usleep(500000);
    printf("%s", said);
    check("with the voices in it the sound stops by itself", state == SOUND_ECHO && sent > 300 && sent < 600 && packets == sent);
    sound_stop();
}
static void echo_alone(void)
{
    begin(0, 0), usleep(6300000);
    check("also when only the voices play", sound_state() == SOUND_ECHO);
    sound_stop();
}
static void silence(void)
{
    begin(0, 1), usleep(3000000);
    check("silence is not sent", sound_state() == SOUND_ON && packets >= 40 && packets < 70);
    sound_stop();
}
static void nothing(void)
{
    absent = 1, begin(1, 1), usleep(500000);
    check("a console that does not give it: said so, and no harm", sound_state() == SOUND_NONE && !packets && strstr(said, "does not give it"));
    absent = 0, usleep(2300000);
    check("and tried again", sound_state() == SOUND_ON && packets > 20);
    sound_stop();
}
static void restarted(void)
{
    begin(1, 1), usleep(1000000);
    stuck = 1, usleep(3500000);
    const int before = packets;
    stuck = 0, usleep(1500000);
    printf("     %d packets, %d more after the service came back\n", before, packets - before);
    check("after rest mode it goes on", sound_state() == SOUND_ON && before > 90 && before < 130 && packets - before > 120);
    sound_stop();
}

static void in_blocks(void)
{
    full_size = IN_BLOCKS, begin(1, 1), usleep(4000000);
    check("the console's other \"full\": the sound goes out all the same", sound_state() == SOUND_ON && packets > 350);
    sound_stop();
}
static void any_head(int how)
{
    nonsense = how, begin(1, 1), usleep(1500000);
    sound_stop();
    check(how == 1 ? "a head that points between frames or a little outside: nothing is read there" : "a head that points anywhere: the same", 1);
}
static void menu_and_headset(void) // someone speaks from second 1 to 8, and only the headset plays it
{
    call_on_tv = 0, menu_sounds = 1, voice_to = 8, begin(0, 1), usleep(7600000);
    sound_stop();
    printf("     menu, headset: ticks %.2f before the voices, %.2f at first, %.2f later\n%s", most(tick, 0, 950), most(tick, 1200, 2400), most(tick, 5000, 7600), said);
    check("the sounds of the console's menu go out at once", most(tick, 0, 950) > 0.8);
    check("while someone speaks they wait until it is known that the voices are not among them", most(tick, 1200, 2400) < 0.1 && most(tick, 5000, 7600) > 0.8);
}
static void menu_and_tv(void) // the same without a headset: the voices are in "full"
{
    call_on_tv = 1, menu_sounds = 1, voice_to = 8, begin(0, 1), usleep(7600000);
    sound_stop();
    printf("     menu, television: ticks %.2f before the voices; other sounds %.4f\n%s", most(tick, 0, 950), most(other, 1100, 7600), said);
    check("without a headset they go out while nobody speaks", most(tick, 0, 950) > 0.8);
    check("and nobody hears themselves", most(other, 1100, 7600) < 0.005 && !strstr(said, "the call is not in"));
}
static void game_and_menu(void) // the quick menu over a game that goes on, with a headset
{
    call_on_tv = 0, menu_sounds = 1, voice_to = 8, begin(1, 1), usleep(7600000);
    const int sent = packets;
    sound_stop();
    const double g = like(game, SECONDS * RATE, 2), v = like(voice, SECONDS * RATE, 1);
    printf("     menu over a game: of the game %.3f, of the voices %.3f; ticks %.2f\n", g, v, most(tick, 5000, 7600));
    check("the menu over a game: both, and no voices", sent > 730 && g > 0.93 && v < 0.1 && most(tick, 5000, 7600) > 0.8 && strstr(said, "the call is not in"));
}
static void one_after_the_other(void) // we may look when only the first of the two rings has the new period
{
    call_on_tv = 0, full_later = 1500, begin(1, 1), usleep(5800000);
    const int sent = packets;
    sound_stop();
    check("the second ring a little later: nothing old is taken for new", sent > 540 && strstr(said, "of that only in \"full\" 0.000"));
}
static void headset_out(void) // it is pulled out while someone speaks
{
    call_on_tv = 0, voice_to = 8, begin(0, 1), usleep(5200000);
    const int known = !!strstr(said, "the call is not in");
    call_on_tv = 1, usleep(2400000);
    sound_stop();
    printf("     headset out at 5.2 s: voices %.4f before, %.4f after 6.4 s\n%s", most(other, 0, 5200), most(other, 6400, 7600), said);
    check("a headset pulled out: the voices are noticed within a second", known && most(other, 0, 5200) < 0.005 && most(other, 6400, 7600) < 0.005);
}
static void moved(void) // the call goes on in a game: what was known does not count there
{
    call_on_tv = 0, voice_to = 8, begin(0, 1), usleep(5200000);
    const int known = !!strstr(said, "the call is not in");
    call_on_tv = 1, sound_moved(), usleep(2400000);
    sound_stop();
    check("the call moves into a game: nothing of it goes out at all", known && most(other, 0, 7600) < 0.005);
}
static void near(void) { any_head(1); }
static void far(void) { any_head(2); }

int main(void)
{
    restrict_memory = memory_with_an_end(), full_memory = memory_with_an_end();
    static void (*const cases[])(void) = {game_and_voices, echo, echo_alone, silence, nothing, restarted, in_blocks, near, far, menu_and_headset, menu_and_tv, game_and_menu, one_after_the_other, headset_out, moved};
    int bad = 0, status;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) // each in a process of its own, all at once
        if (!fork()) {
            char out[1 << 15];
            setvbuf(stdout, out, _IOFBF, sizeof out);
            cases[i](), fflush(stdout), _exit(!ok);
        }
    while (wait(&status) > 0) bad |= status != 0;
    printf("%s\n", bad ? "FAIL sound_test" : "sound_test: ok");
    return bad;
}
