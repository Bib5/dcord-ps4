// SPDX-License-Identifier: AGPL-3.0-or-later
// The plugin loaded into the game: reads PCM from a shared file and plays it through AudioOut
// v18: three pictures of the game kept, and one copied by the graphics chip (shot.h), on a thread of its own and
//      without touching any function of the game's; only when the second app asked for it
// v11: the mute and deafen combinations, read from the controller the game opened
// v10: the game starts the sound, never us
// v9: a thread of the game starts ours, at its first sound or controller call (hook.h)
// v8: module_start only starts a thread, which does the rest
// v7: the microphone too, written to /data/ps4-discord-mic.pcm (16 kHz mono), only during a call
// v6: detached thread (does not hold up the game's exit), catches up when it falls behind
//
// Ring buffer in /data/ps4-discord-voice.pcm:
//   offset 0:  uint32_t write_pos  (frame index, written by the background program)
//   offset 4:  PCM frames, FRAME_BYTES each
//   Total: 4 + RING_FRAMES * FRAME_BYTES
//
// The background program writes frames and moves write_pos forward.
// The plugin reads frames from read_pos towards write_pos.
// If the file does not exist or write_pos == read_pos, it plays silence.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <orbis/AudioOut.h>
#include <orbis/Pad.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include "hook.h"
#include "keys.h"
#include "line.h"
#include "shot.h"

#define LOG_PATH    "/data/ps4-discord-inject-prx.txt"
#define VOICE_PATH  "/data/ps4-discord-voice.pcm"
#define GRAIN       256
#define CHANNELS    2
#define RATE        48000
#define FRAME_BYTES (GRAIN * CHANNELS * sizeof(int16_t))
#define RING_FRAMES 64
#define HELD 4 // grains read from the file at once
#define HEADER_SIZE 4
#define MIC_PATH    "/data/ps4-discord-mic.pcm"
#define MIC_LOG     "/data/ps4-discord-mic.txt"
// Written by the second app, removed by the first: only then does the plugin touch libSceVideoOut.
#define SCREEN_ASK  "/data/ps4-discord-screen"
#define MIC_GRAIN   256
#define MIC_RATE    16000 // the only rate the PS4 gives a game
#define MIC_BYTES   (MIC_GRAIN * sizeof(int16_t))
#define NOT_STARTED ((int)0x8026000f) // the game has not called sceAudioOutInit yet
#define LIVE_GRAINS 2000  // ~10 s; the background program sends at least one grain every 5 s

static int g_port = -1;
static int g_voice_fd = -1;
static volatile int g_running = 0;
static int g_log_fd = -1;
static uint32_t g_frames_played = 0;
static uint32_t g_frames_recv = 0;
static volatile int g_live = 0; // the background program writes: a call is on
static int g_hooked = 0;

static void prx_log(const char *s) {
    if (g_log_fd < 0) return;
    write(g_log_fd, s, strlen(s));
    write(g_log_fd, "\n", 1);
}
static void prx_logrc(const char *pre, int rc) {
    char b[80]; int n = 0;
    for (const char *p = pre; *p && n < 50; p++) b[n++] = *p;
    b[n++] = ' ';
    if (rc < 0) { b[n++] = '-'; rc = -rc; }
    b[n++] = '0'; b[n++] = 'x';
    unsigned u = (unsigned)rc;
    for (int i = 7; i >= 0; i--) b[n++] = "0123456789abcdef"[(u >> (i*4)) & 0xf];
    b[n] = 0; prx_log(b);
}
static void prx_lognum(const char *pre, uint32_t v) {
    char b[80]; int n = 0;
    for (const char *p = pre; *p && n < 50; p++) b[n++] = *p;
    char tmp[12]; int tn = 0;
    if (v == 0) { tmp[tn++] = '0'; }
    else { while (v) { tmp[tn++] = '0' + (v % 10); v /= 10; } }
    for (int i = tn - 1; i >= 0; i--) b[n++] = tmp[i];
    b[n] = 0; prx_log(b);
}

// The plugin's log is closed once the start is over, so a line written later is appended to it. The
// probe below writes one a second at most, and nothing else does.
static void log_line(const char *s) {
    const int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    write(fd, s, strlen(s));
    write(fd, "\n", 1);
    close(fd);
}

static void mic_log(const char *what, int rc) {
    int fd = open(MIC_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    char b[80]; int n = 0;
    while (*what && n < 60) b[n++] = *what++;
    const char *x = " 0x";
    while (*x) b[n++] = *x++;
    for (int i = 7; i >= 0; i--) b[n++] = "0123456789abcdef"[((unsigned)rc >> (i * 4)) & 0xf];
    b[n++] = '\n';
    write(fd, b, n);
    close(fd);
}

// Looked up at start, not linked: if a game lacks them, listening still works.
static void *find(const char *lib, const char *name) {
    void *p = NULL;
    int h = (int)sceKernelLoadStartModule(lib, 0, NULL, 0, NULL, NULL);
    int rc = h < 0 ? h : sceKernelDlsym(h, name, &p);
    if (rc < 0 || !p) { mic_log(name, rc); return NULL; }
    return p;
}

// A function of a library that the game has loaded itself; nothing is loaded for it.
static void *find_loaded(const char *lib, const char *name) {
    static OrbisKernelModule all[256];
    size_t n = 0;
    void *p = NULL;
    if (sceKernelGetModuleList(all, 256, &n) != 0) return NULL;
    for (size_t i = 0; i < n && i < 256 && !p; i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof info);
        info.size = sizeof info;
        if (sceKernelGetModuleInfo(all[i], &info) == 0 && strcmp(info.name, lib) == 0) sceKernelDlsym(all[i], name, &p);
    }
    return p;
}

static void *mic_thread(void *arg) {
    (void)arg;
    scePthreadDetach(scePthreadSelf());
    int (*in_open)(int, int, int, unsigned, unsigned, unsigned) = find("libSceAudioIn.sprx", "sceAudioInOpen");
    int (*in_input)(int, void *) = find("libSceAudioIn.sprx", "sceAudioInInput");
    int (*in_close)(int) = find("libSceAudioIn.sprx", "sceAudioInClose");
    int (*in_silent)(int) = find("libSceAudioIn.sprx", "sceAudioInGetSilentState");
    int (*get_user)(int *) = find("libSceUserService.sprx", "sceUserServiceGetForegroundUser");
    if (!get_user) get_user = find("libSceUserService.sprx", "sceUserServiceGetInitialUser");
    int fd = open(MIC_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (!in_open || !in_input || !in_close || !in_silent || !get_user || fd < 0) {
        mic_log("FAIL: the microphone cannot start, fd", fd);
        if (fd >= 0) close(fd);
        return NULL;
    }

    int16_t buf[MIC_GRAIN];
    uint32_t write_pos = 0, reads = 0;
    int mic = -1, last_error = 0;
    pwrite(fd, &write_pos, 4, 0);
    while (g_running) {
        if (!g_live) {
            if (mic >= 0) { mic_log("closed, the call ended", in_close(mic)); mic = -1; }
            sceKernelUsleep(200000);
            continue;
        }
        if (mic < 0) {
            int user = -1, rc = get_user(&user);
            for (int type = 0; rc >= 0 && type < 2 && mic < 0; type++) // 0 conversation, 1 general
                mic = in_open(user, type, 0, MIC_GRAIN, MIC_RATE, 0);
            rc = rc < 0 ? rc : mic;
            if (rc < 0) {
                if (rc != last_error) mic_log("open", rc);
                last_error = rc;
                sceKernelUsleep(2000000);
                continue;
            }
            mic_log("opened", mic);
            last_error = 0;
            reads = 0;
        }
        int rc = in_input(mic, buf);
        if (rc < 0) {
            mic_log("input", rc);
            in_close(mic);
            mic = -1;
            sceKernelUsleep(2000000);
            continue;
        }
        if (++reads == 60) // 1 = no headset, 2 = busy, 8 = format
            mic_log("stare", in_silent(mic));
        pwrite(fd, buf, MIC_BYTES, HEADER_SIZE + (write_pos % RING_FRAMES) * MIC_BYTES);
        write_pos++;
        pwrite(fd, &write_pos, 4, 0);
    }
    if (mic >= 0) in_close(mic);
    close(fd);
    return NULL;
}

// The controller, every 16 ms, during a call. Read only: the game still gets everything you press.
#define KEYS_GRAINS 3 // grains of 5.33 ms
static void keys_poll(void) {
    static keys_shared shared;
    static keys_state state;
    static int fd = -1, pad = -1;
    static uint32_t turn = 0;
    if (turn++ % 64 == 0) { // about once a second: the combination can change in Dcord
        if (fd < 0) {
            fd = open("/data/" KEYS_FILE, O_RDWR);
            if (fd < 0 || pread(fd, &shared, sizeof shared, 0) != sizeof shared) return;
        } else {
            pread(fd, &shared, offsetof(keys_shared, presses), 0);
        }
        if (pad < 0) {
            int (*get_user)(int *) = find("libSceUserService.sprx", "sceUserServiceGetForegroundUser");
            int user = -1;
            if (get_user && get_user(&user) >= 0) pad = scePadGetHandle(user, 0, 0);
        }
    }
    OrbisPadData data;
    if (fd < 0 || pad < 0 || !(shared.combo[0] | shared.combo[1])) return;
    if (scePadReadState(pad, &data) != 0) { pad = -1; return; } // the game closed it; look for it again
    const unsigned done = keys_step(&state, &shared, data.buttons, 16);
    for (int i = 0; i < 2; i++)
        if (done & (1u << i)) {
            shared.presses[i]++;
            pwrite(fd, &shared.presses[i], 4, offsetof(keys_shared, presses) + 4 * i);
        }
}

// ---- the probe on the screen, towards sharing it to Discord: only when the second app asked for it, and with
// what that found out (shot_place). Nothing of the game's is changed; its pictures are read, on a thread of ours.
enum { SHOT_BYTES = 1920 * 1088 * 4, SHOT_WORK = 0x4000 }; // SHOT_WORK: the commands and the answer, before the copy
#define SHOT_PATH "/data/ps4-discord-shot-0.bin"
static shot_place g_place;
static int (*g_flip_status)(int, OrbisVideoOutFlipStatus *);
static int g_port_out = -1; // the game's handle of libSceVideoOut

static screen_text line_begin(char *line, const char *what) {
    screen_text t = {line, 0, SCREEN_LINE};
    screen_text_add(&t, what);
    return t;
}
static void line_end(screen_text *t) { t->at[t->n] = 0; log_line(t->at); }

// The data of the game's libSceVideoOut.
static const uint8_t *library_data(uint32_t *size) {
    static OrbisKernelModuleInfo info;
    const int lib = (int)sceKernelLoadStartModule("libSceVideoOut.sprx", 0, NULL, 0, NULL, NULL); // it is loaded: this only gives its number
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (lib < 0 || g_place.segment > 3 || sceKernelGetModuleInfo(lib, &info) != 0) return NULL;
    *size = info.segmentInfo[g_place.segment].size;
    return info.segmentInfo[g_place.segment].address;
}
static uint64_t picture_at(int index) {
    uint32_t size = 0;
    const uint8_t *const data = library_data(&size);
    const uint64_t from = g_place.offset + (uint64_t)index * g_place.step;
    uint64_t at = 0;
    if (data && index >= 0 && index < 16 && from + 8 <= size) memcpy(&at, data + from, sizeof at);
    return at;
}
// The handle is among the library's data too; the library itself says which number is one.
static int find_port(OrbisVideoOutFlipStatus *status) {
    uint32_t size = 0;
    const uint8_t *const data = library_data(&size);
    for (uint32_t i = 0; data && g_flip_status && i + 4 <= size && i < 0x1000; i += 4) {
        int32_t may;
        memcpy(&may, data + i, sizeof may);
        if (may > 0 && g_flip_status(may, status) == 0) return may;
    }
    return -1;
}

// What the console lets the processor read from here on, in bytes, at most a picture; 0 if nothing.
static uint32_t readable(uint64_t at, OrbisKernelVirtualQueryInfo *info) {
    memset(info, 0, sizeof *info);
    if (!at || sceKernelVirtualQuery((void *)at, 0, info, sizeof *info) != 0 || !(info->unk04 & 1)) return 0; // unk04: what is allowed, 1 = the processor reads
    const uint64_t left = (uint64_t)info->unk02 - at; // unk02: where the region ends
    return left < SHOT_BYTES ? (uint32_t)left : SHOT_BYTES;
}
static uint32_t shot_keep(int number, uint64_t at, uint32_t bytes) {
    static uint8_t piece[65536];
    char path[] = SHOT_PATH;
    path[sizeof SHOT_PATH - 6] = (char)('0' + number);
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    uint32_t done = 0;
    while (fd >= 0 && done < bytes) {
        const uint32_t now = bytes - done < sizeof piece ? bytes - done : (uint32_t)sizeof piece;
        memcpy(piece, (const void *)(at + done), now);
        if (write(fd, piece, now) != (ssize_t)now) break;
        done += now;
        sceKernelUsleep(1000); // the game goes first
    }
    if (fd >= 0) close(fd);
    return done;
}

// The picture that is on the screen; the newest one if the console does not say.
static int shown(void) {
    OrbisVideoOutFlipStatus status = {0};
    return g_port_out >= 0 && g_flip_status(g_port_out, &status) == 0 && status.currentBuffer >= 0 ? status.currentBuffer : 0;
}
static void shot_take(int number) {
    const int index = shown();
    OrbisKernelVirtualQueryInfo info;
    char line[SCREEN_LINE];
    screen_text t = line_begin(line, "shot ");
    screen_text_num(&t, (uint64_t)number);
    screen_text_add(&t, ": picture ");
    screen_text_num(&t, (uint64_t)index);
    for (int i = 0; i < 16 && picture_at(i); i++) {
        const uint32_t room = readable(picture_at(i), &info);
        screen_text_add(&t, i ? ", " : " of ");
        screen_text_hex(&t, picture_at(i));
        screen_text_add(&t, " may ");
        screen_text_hex(&t, (uint32_t)info.unk04);
        screen_text_add(&t, " type ");
        screen_text_num(&t, (uint32_t)info.unk05);
        screen_text_add(&t, " room ");
        screen_text_num(&t, room);
    }
    const uint32_t room = readable(picture_at(index), &info);
    screen_text_add(&t, "; kept ");
    screen_text_num(&t, room ? shot_keep(number, picture_at(index), room) : 0);
    line_end(&t);
}

// The same, copied by the graphics chip: how long it takes while the game uses it too.
static uint8_t *shared_memory(int kind) {
    const size_t size = (SHOT_WORK + SHOT_BYTES + 0xffff) & ~(size_t)0xffff;
    void *p = NULL;
    off_t at = 0;
    int rc = -1;
    if (kind == SHOT_FLEXIBLE) rc = sceKernelMapFlexibleMemory(&p, size, 0x33, 0); // 0x33: both may read and write
    else {
        rc = kind == SHOT_DIRECT ? sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, 0x10000, 0, &at)
                                 : ((int (*)(size_t, size_t, int, off_t *))sceKernelAllocateMainDirectMemory)(size, 0x10000, 0, &at);
        if (rc == 0) rc = sceKernelMapDirectMemory(&p, size, 0x33, 0, at, 0x10000);
    }
    char line[SCREEN_LINE];
    screen_text t = line_begin(line, "shot: memory of kind ");
    screen_text_num(&t, (uint64_t)kind);
    screen_text_add(&t, " ");
    screen_text_hex(&t, (uint32_t)rc);
    line_end(&t);
    return rc == 0 ? p : NULL;
}
static void shot_copied(int number) {
    static const char *const gnm[] = {"libSceGnmDriverForNeoMode.sprx", "libSceGnmDriver.sprx"}; // the first one on a PS4 Pro
    int (*submit)(uint32_t, void **, uint32_t *, void **, uint32_t *) = NULL;
    for (int i = 0; i < 2 && !submit; i++) submit = find_loaded(gnm[i], "sceGnmSubmitCommandBuffers");
    char line[SCREEN_LINE];
    if (!submit || !g_place.copy) return log_line(submit ? "shot: the graphics chip did not copy in the app either" : "shot: the game has no sceGnmSubmitCommandBuffers");
    uint8_t *memory = shared_memory((int)g_place.copy);
    for (int kind = 1; kind <= SHOT_KINDS && !memory; kind++)
        if (kind != (int)g_place.copy) memory = shared_memory(kind);
    if (!memory) return;
    volatile uint32_t *const answer = (volatile uint32_t *)(memory + SHOT_WORK - 64);
    uint32_t us[8] = {0};
    for (int i = 0; i < 8; i++) {
        void *commands = memory;
        uint32_t bytes = 4 * shot_copy((uint32_t *)memory, picture_at(shown()), (uint64_t)memory + SHOT_WORK, SHOT_BYTES, (uint64_t)answer, (uint32_t)i + 1);
        const uint64_t from = sceKernelGetProcessTime();
        const int rc = submit(1, &commands, &bytes, NULL, NULL);
        while (rc == 0 && *answer != (uint32_t)i + 1 && sceKernelGetProcessTime() - from < 500000) sceKernelUsleep(100);
        us[i] = (uint32_t)(sceKernelGetProcessTime() - from);
        if (rc != 0 || *answer != (uint32_t)i + 1) { // no second try: something is not as we think
            screen_text t = line_begin(line, "shot: the graphics chip did not copy, rc ");
            screen_text_hex(&t, (uint32_t)rc);
            return line_end(&t);
        }
        sceKernelUsleep(100000);
    }
    screen_text t = line_begin(line, "shot ");
    screen_text_num(&t, (uint64_t)number);
    screen_text_add(&t, ": copied by the graphics chip, us:");
    for (int i = 0; i < 8; i++) {
        screen_text_add(&t, " ");
        screen_text_num(&t, us[i]);
    }
    screen_text_add(&t, "; kept ");
    screen_text_num(&t, shot_keep(number, (uint64_t)memory + SHOT_WORK, SHOT_BYTES));
    line_end(&t); // the memory stays: the plugin does this once in a game's life
}

static void *screen_thread(void *arg) {
    (void)arg;
    scePthreadDetach(scePthreadSelf());
    const int asked = open(SCREEN_ASK, O_RDONLY);
    if (asked < 0) return NULL; // the first app was the last one opened
    const int known = read(asked, &g_place, sizeof g_place) == sizeof g_place && g_place.magic == SHOT_PLACE_MAGIC;
    close(asked);
    char line[SCREEN_LINE];
    if (!known) return log_line("shot: the second app has not found the place"), NULL;

    screen_text t = line_begin(line, "shot: the game's libraries:");
    static OrbisKernelModule all[256];
    size_t n = 0;
    if (sceKernelGetModuleList(all, 256, &n) == 0)
        for (size_t i = 0; i < n && i < 256; i++) {
            static OrbisKernelModuleInfo info;
            memset(&info, 0, sizeof info);
            info.size = sizeof info;
            if (sceKernelGetModuleInfo(all[i], &info) != 0) continue;
            screen_text_add(&t, " ");
            screen_text_add(&t, info.name);
        }
    line_end(&t);
    g_flip_status = find("libSceVideoOut.sprx", "sceVideoOutGetFlipStatus");
    static const uint32_t wait_s[] = {3, 7, 10}; // about 3, 10 and 20 s after the plugin came in, then the copies
    for (int i = 0; i < 3 && g_running; i++) {
        sceKernelUsleep(wait_s[i] * 1000000);
        OrbisVideoOutFlipStatus status = {0};
        if (g_port_out < 0) g_port_out = find_port(&status);
        t = line_begin(line, "shot: handle ");
        screen_text_signed(&t, g_port_out);
        screen_text_add(&t, ", flips ");
        screen_text_num(&t, status.num);
        line_end(&t);
        shot_take(i);
    }
    sceKernelUsleep(5000000);
    if (g_running) shot_copied(3);
    return NULL;
}

static int setup(void) {
    unlink(MIC_LOG);
    g_log_fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    prx_log(g_hooked ? "=== VOICE INJECT PRX v18, from a thread of the game ===" : "=== VOICE INJECT PRX v18, direct ===");

    // If we started the sound first, the game would get "already started" when it does.
    int waits = 0;
    while ((g_port = sceAudioOutOpen(0xFF, 0x00, 0, GRAIN, RATE, 0x01)) == NOT_STARTED && g_running) {
        waits++;
        sceKernelUsleep(200000);
    }
    prx_logrc("waits", waits);
    prx_logrc("aout_open", g_port);
    if (g_port >= 0) {
        g_voice_fd = open(VOICE_PATH, O_RDONLY); // the program that holds the call creates it
        prx_logrc("voice_fd", g_voice_fd);
        OrbisPthread mic;
        const int rc = scePthreadCreate(&mic, NULL, mic_thread, NULL, "discord_mic");
        prx_logrc("mic_thread_create", rc);
    }
    prx_log("=== START DONE ===");
    int fd = g_log_fd;
    g_log_fd = -1;
    if (fd >= 0) close(fd);
    return g_port >= 0 ? 0 : -1;
}

// How much processor time this thread takes from the game.
static void cpu_log(const char *what) {
    static int64_t before;
    struct timespec used = {0};
    clock_gettime(14, &used); // the console's CLOCK_THREAD_CPUTIME_ID
    const int64_t us = used.tv_sec * 1000000 + used.tv_nsec / 1000;
    mic_log(what, (int)(us - before));
    before = us;
}

static void *voice_thread(void *arg) {
    (void)arg;
    scePthreadDetach(scePthreadSelf()); // does not hold up the game's exit
    if (setup() != 0) return NULL;
    OrbisPthread screen;
    prx_logrc("screen_thread_create", scePthreadCreate(&screen, NULL, screen_thread, NULL, "discord_screen"));
    static int16_t held[HELD][GRAIN * CHANNELS], silence[GRAIN * CHANNELS];
    int held_n = 0, held_at = 0; // the grains read at once, how many were played
    uint32_t read_pos = 0, last_seen = 0, live_at = 0, idle = 0;
    int changed = 0;
    // What was left in the file from last time is not played and does not mean a call is on.
    if (g_voice_fd >= 0 && pread(g_voice_fd, &last_seen, 4, 0) == 4)
        read_pos = last_seen;

    prx_log("thread: start");

    while (g_running) {
        // The file is read only when what we have runs out: the engine writes 3-4 grains at once.
        if (held_at == held_n && g_voice_fd >= 0) {
            uint32_t write_pos = last_seen;
            pread(g_voice_fd, &write_pos, 4, 0);
            if (write_pos != last_seen) {
                last_seen = write_pos;
                live_at = g_frames_played;
                changed = 1;
            }
            // Too far behind, or the background program restarted from 0: skip to the last ~40 ms,
            // otherwise it would loop old frames.
            if (write_pos - read_pos > RING_FRAMES / 2)
                read_pos = write_pos - 8;
            const uint32_t at = read_pos % RING_FRAMES;
            uint32_t n = write_pos - read_pos;
            if (n > RING_FRAMES - at) n = RING_FRAMES - at;
            if (n > HELD) n = HELD;
            held_at = held_n = 0;
            if (n && pread(g_voice_fd, held, n * FRAME_BYTES, HEADER_SIZE + at * FRAME_BYTES) == (ssize_t)(n * FRAME_BYTES)) {
                held_n = (int)n;
                read_pos += n;
                g_frames_recv += n;
            }
        }
        g_live = changed && g_frames_played - live_at < LIVE_GRAINS;
        if (!g_live) { // no call: the port is silent on its own, we only look whether one starts
            if (g_voice_fd < 0 && idle % 20 == 0) {
                g_voice_fd = open(VOICE_PATH, O_RDONLY);
                if (g_voice_fd >= 0) prx_log("voice file opened");
            }
            if (++idle % 1200 == 0) cpu_log("us of processor time in a minute, no call");
            sceKernelUsleep(50000);
            continue;
        }
        if (sceAudioOutOutput(g_port, held_at < held_n ? held[held_at++] : silence) < 0)
            break;
        if (++g_frames_played % KEYS_GRAINS == 0) keys_poll();
        if (g_frames_played % 11250 == 0) cpu_log("us of processor time in a minute, in a call");
    }

    g_live = 0;
    prx_lognum("frames_recv: ", g_frames_recv);
    prx_lognum("frames_played: ", g_frames_played);
    prx_log("thread: stop");
    return NULL;
}

static void start_thread(void) {
    OrbisPthread thread;
    scePthreadCreate(&thread, NULL, voice_thread, NULL, "discord_voice");
}

// The hooks. Whoever arrives first removes them all and starts the thread; the others wait a moment.
enum { HOOKS = 4 };
static hook g_hooks[HOOKS];
static int g_turn = 0; // 0 nobody yet, 1 someone is starting the thread, 2 done
static void arrived(void) {
    int nobody = 0;
    if (__atomic_compare_exchange_n(&g_turn, &nobody, 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        for (int i = 0; i < HOOKS; i++) hook_drop(&g_hooks[i]);
        start_thread();
        __atomic_store_n(&g_turn, 2, __ATOMIC_SEQ_CST);
    }
    while (__atomic_load_n(&g_turn, __ATOMIC_SEQ_CST) != 2) sceKernelUsleep(20);
}
static int on_output(int port, const void *samples) { arrived(); return sceAudioOutOutput(port, samples); }
static int on_outputs(void *list, uint32_t count) { arrived(); return sceAudioOutOutputs(list, count); }
static int on_pad_state(int handle, OrbisPadData *data) { arrived(); return scePadReadState(handle, data); }
static int on_pad(int handle, OrbisPadData *data, int count) { arrived(); return scePadRead(handle, data, count); }

// Runs on a thread improvised by GoldHEN, which poses as the game's main thread: if memory is
// requested here just when the game holds the allocator's lock, the console stops the game. So here
// we only set hooks (no lock); the game starts our thread, at its next frame.
int module_start(size_t args, const void *argp) {
    (void)args; (void)argp;
    void *const from[HOOKS] = {(void *)sceAudioOutOutput, (void *)sceAudioOutOutputs, (void *)scePadReadState, (void *)scePadRead};
    void *const to[HOOKS] = {(void *)on_output, (void *)on_outputs, (void *)on_pad_state, (void *)on_pad};
    g_running = 1;
    g_hooked = 1;
    for (int i = 0; i < HOOKS && g_hooked; i++) {
        const uintptr_t page = (uintptr_t)from[i] & ~(uintptr_t)0x3fff;
        g_hooked = hook_prepare(&g_hooks[i], from[i], to[i]) == 0 && sceKernelMprotect((void *)page, 0x4000, 7) == 0;
    }
    if (!g_hooked) { // as before: a single call, no attributes
        start_thread();
        return 0;
    }
    for (int i = 0; i < HOOKS; i++) hook_put(&g_hooks[i]);
    return 0;
}

int module_stop(size_t args, const void *argp) {
    (void)args; (void)argp;

    g_log_fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    prx_log("=== STOPPING ===");

    g_running = 0;
    // Close port first — unblocks sceAudioOutOutput in thread
    if (g_port >= 0) {
        sceAudioOutClose(g_port);
        g_port = -1;
    }
    if (g_voice_fd >= 0) {
        close(g_voice_fd);
        g_voice_fd = -1;
    }
    // Thread is detached — no join, returns immediately

    prx_log("=== STOPPED ===");
    if (g_log_fd >= 0) { fsync(g_log_fd); close(g_log_fd); g_log_fd = -1; }
    return 0;
}
