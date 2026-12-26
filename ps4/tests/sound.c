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
static char *restrict_memory, *full_memory, *aux_memory;
static char *memory_with_an_end(void)
{
    char *const p = mmap(NULL, 2 * SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(p != MAP_FAILED && mprotect(p + SIZE, SIZE, PROT_NONE) == 0);
    return p;
}
static int full_size = SIZE;
static atomic_int nonsense; // the head says anything at all
static float game[SECONDS * RATE * 2], voice[SECONDS * RATE]; // what is played, and who speaks (from second 1 to 5)
static atomic_int serving, absent, stuck, opened;
static int game_plays, voice_restricted;

const void *sound_memory(int which)
{
    opened++;
    return absent ? NULL : which == SOUND_FULL ? full_memory : which == SOUND_AUX ? aux_memory : restrict_memory;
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
        const float open = t > 1 && t < 5 ? fmaxf(0, sinf(2 * (float)M_PI * 3.1f * t)) : 0; // syllables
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
    memcpy(aux_memory, r, sizeof *r); // nothing ever plays there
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
            const float v[2] = {at(i + k, 0, 1) + menu(i + k), at(i + k, 1, 1) + menu(i + k)};
            memcpy(full_memory + fe, v, 8);
            if ((fe += 8) == SIZE) fe = 16;
        }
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
static void take(const uint8_t *opus, size_t n)
{
    int16_t pcm[2 * 480];
    assert(opus_decode(decoder, opus, (opus_int32)n, pcm, 480, 0) == 480);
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
    game_plays = plays, voice_restricted = restricted, serving = 1;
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
    check("a call would have been noticed: it is in what the user hears", strstr(said, "ms, 2 in a row)") && !strstr(said, "ms, 1 in a row); in all"));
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
#ifdef SOUND_MEASURE
static void measured(int plays)
{
    menu_sounds = 1, begin(plays, 1), usleep(5700000);
    sound_stop();
    double alike = 0, times = 0, left = 0, filtered = 0, before = 0, then = 0;
    int off = -1, late = 0;
    long long place;
    const char *a = strstr(said, "measure: \"restrict\" in"), *b = strstr(said, "measure: the call in \"full\"");
    printf("%s", said);
    if (plays) {
        const int n = a ? sscanf(a, "measure: \"restrict\" in \"full\": alike %lf, %d frames off, times %lf", &alike, &off, &times) : 0;
        check("the game is in both rings at the same place, but for a period that came between the two looks", n == 3 && off % PERIOD == 0 && abs(off) <= 2 * PERIOD && fabs(times - 1) < 0.02);
    }
    const int n = b ? sscanf(b, "measure: the call in \"full\" without \"restrict\": alike %lf, %d ms later (place %lld), times %lf, %lf dB left, %lf with a filter; loudest %lf, then %lf",
                             &alike, &late, &place, &times, &left, &filtered, &before, &then) : 0;
    check("the call is found, as loud as it is, and taken out: the menu's sounds are left", n == 8 && fabs(times - 0.8) < 0.02 && before > 0.1 && then > 0.045 && then < 0.055);
    check("it is not in \"restrict\"", !strstr(said, "the call in \"restrict\": alike 0.9") && !strstr(said, "the call in \"aux\""));
}
static void measured_in_a_game(void) { measured(1); }
static void measured_in_the_menu(void) { measured(0); }
#endif
static void near(void) { any_head(1); }
static void far(void) { any_head(2); }

int main(void)
{
    restrict_memory = memory_with_an_end(), full_memory = memory_with_an_end(), aux_memory = memory_with_an_end();
    static void (*const cases[])(void) = {game_and_voices, echo, echo_alone, silence, nothing, restarted, in_blocks, near, far,
#ifdef SOUND_MEASURE
        measured_in_a_game, measured_in_the_menu,
#endif
    };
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
