// SPDX-License-Identifier: AGPL-3.0-or-later
// The plugin loaded into the game: reads PCM from a shared file and plays it through AudioOut
// v17: the probe also sees the pictures a game sends through the graphics chip, finds where they are and
//      keeps three of them, as they lie in memory (shot.h); on a thread of its own, away from the sound
// v16: the probe on the screen only when the test app asked for it, and it lets go of the game's
//      functions as soon as it has seen what there is to see
// v15: the probe on the screen, towards sharing it: what the game gives libSceVideoOut (screen.h)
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
#include "screen.h"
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

// ---- the probe on the screen, towards sharing it to Discord: what the game gives libSceVideoOut.
// The functions are looked up at run time, as the microphone's are, so nothing of ours is added to
// the plugin's imports and a game without the library only loses the probe.
enum { WATCH = 5, FLIPS = 2 }; // from FLIPS on: the three ways a game sends a picture
static screen_probe g_screen;
static hook g_watch[WATCH];
static int g_watching, g_attribute2;
static void (*g_set_attribute)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static int (*g_register_buffers)(int, int, void *const *, int, const void *);
static int (*g_submit_flip)(int, int, uint32_t, int64_t);
static int (*g_flip_status)(int, OrbisVideoOutFlipStatus *);
static int (*g_gnm_flip)(uint32_t, uint32_t **, uint32_t *, void **, uint32_t *, uint32_t, uint32_t, uint32_t, int64_t);
static int (*g_gnm_flip_work)(uint32_t, uint32_t, uint32_t **, uint32_t *, void **, uint32_t *, uint32_t, uint32_t, uint32_t, int64_t);
static shot_place g_place;         // from the second app: where libSceVideoOut keeps the addresses
static shot_targets g_targets;     // what the commands before the last flip we caught draw into
static volatile int g_targets_new; // written by the game's thread, read by ours after this

// The hooks are the one-shot kind of hook.h: the game's call puts the function back before it goes
// on, and the plugin's thread sets it again a second later. A hook that stayed on would have to
// write the function's first bytes back and forth around every call of the game, sixty times a
// second; the console's own counter gives the number of flips without touching the game at all. If
// the thread sets a hook again in the moment a game's thread is inside one, that thread reaches the
// hook a second time, drops it and goes on: one flip counted twice, and nothing worse.
// Once one of them has told us what it had to tell, it is not set again: the console's own counter
// gives the flips, and the attribute and the buffers are asked for when the game starts. The fewer
// times the first bytes of a function of the system are written while the game runs, the better.
static int g_caught[WATCH], g_can[WATCH];
static void on_attribute(void *attribute, uint32_t format, uint32_t tiling, uint32_t aspect, uint32_t width, uint32_t height, uint32_t pitch) {
    hook_drop(&g_watch[0]);
    g_caught[0] = 1;
    g_set_attribute(attribute, format, tiling, aspect, width, height, pitch);
    screen_attribute(&g_screen, format, tiling, aspect, width, height, pitch);
}
static int on_register(int handle, int first, void *const *at, int count, const void *attribute) {
    hook_drop(&g_watch[1]);
    g_caught[1] = 1;
    const int rc = g_register_buffers(handle, first, at, count, attribute);
    screen_registered(&g_screen, handle, first, at, count, rc);
    return rc;
}
static int on_flip(int handle, int index, uint32_t mode, int64_t arg) {
    hook_drop(&g_watch[2]);
    g_caught[2] = 1;
    const int rc = g_submit_flip(handle, index, mode, arg);
    screen_flipped(&g_screen, handle, index, rc);
    return rc;
}

// What the console lets the processor read of the memory from here on, in bytes; 0 if nothing.
static uint64_t may_read_up_to(uint64_t at, OrbisKernelVirtualQueryInfo *info) {
    memset(info, 0, sizeof *info);
    if (!at || sceKernelVirtualQuery((void *)at, 0, info, sizeof *info) != 0 || !(info->unk04 & 1)) return 0; // unk04: what is allowed, 1 = the processor reads
    return (uint64_t)info->unk02 - at; // unk02: where the region ends
}
static int may_read(uint64_t at, uint64_t bytes) {
    OrbisKernelVirtualQueryInfo info;
    return may_read_up_to(at, &info) >= bytes;
}

// The commands are read on the game's own thread, while they are sure to be there; it is the one moment that
// costs the game something, and it comes three times in all (SHOTS).
static void commands_seen(uint32_t count, uint32_t **at, const uint32_t *bytes) {
    if (g_targets_new || !at || !bytes) return;
    memset(&g_targets, 0, sizeof g_targets);
    for (uint32_t i = 0; i < count && i < 16; i++)
        if (may_read((uint64_t)at[i], bytes[i])) shot_commands(&g_targets, at[i], bytes[i] / 4);
    g_targets_new = 1;
}
static int on_gnm_flip(uint32_t count, uint32_t **d, uint32_t *dn, void **c, uint32_t *cn, uint32_t handle, uint32_t index, uint32_t mode, int64_t arg) {
    hook_drop(&g_watch[3]);
    g_caught[3] = 1;
    commands_seen(count, d, dn);
    const int rc = g_gnm_flip(count, d, dn, c, cn, handle, index, mode, arg);
    screen_flipped(&g_screen, (int32_t)handle, (int32_t)index, rc);
    return rc;
}
static int on_gnm_flip_work(uint32_t work, uint32_t count, uint32_t **d, uint32_t *dn, void **c, uint32_t *cn, uint32_t handle, uint32_t index, uint32_t mode, int64_t arg) {
    hook_drop(&g_watch[4]);
    g_caught[4] = 1;
    commands_seen(count, d, dn);
    const int rc = g_gnm_flip_work(work, count, d, dn, c, cn, handle, index, mode, arg);
    screen_flipped(&g_screen, (int32_t)handle, (int32_t)index, rc);
    return rc;
}

// ---- the pictures themselves: three, some seconds apart, each found another way if there is more than one.
enum { SHOTS = 3, SHOT_BYTES = 1920 * 1088 * 4 };
#define SHOT_PATH "/data/ps4-discord-shot-0.bin"

static uint32_t readable(uint64_t at, OrbisKernelVirtualQueryInfo *info) {
    const uint64_t left = may_read_up_to(at, info);
    return left < SHOT_BYTES ? (uint32_t)left : SHOT_BYTES;
}
static uint64_t kept_by_the_library(int index) {
    OrbisKernelModuleInfo info;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    const int lib = (int)sceKernelLoadStartModule("libSceVideoOut.sprx", 0, NULL, 0, NULL, NULL); // it is loaded: this only gives its number
    if (g_place.magic != SHOT_PLACE_MAGIC || g_place.segment > 3 || index < 0 || index > 15 || lib < 0 || sceKernelGetModuleInfo(lib, &info) != 0) return 0;
    const uint64_t from = g_place.offset + (uint64_t)index * g_place.step;
    if (from + 8 > info.segmentInfo[g_place.segment].size) return 0;
    uint64_t at;
    memcpy(&at, (const char *)info.segmentInfo[g_place.segment].address + from, sizeof at);
    return at;
}
static void shot_take(int number) {
    static uint8_t piece[65536];
    const int index = g_screen.current >= 0 ? g_screen.current : g_screen.buffer;
    const shot_target *const drawn = g_targets_new && g_targets.seen ? &g_targets.last[(g_targets.seen - 1) % SHOT_TARGETS] : NULL;
    const struct { const char *how; uint64_t at; } ways[3] = {
        {"registered", index >= g_screen.first && index - g_screen.first < SCREEN_BUFFERS ? g_screen.at[index - g_screen.first] : 0},
        {"the library's", kept_by_the_library(index)},
        {"drawn into", drawn ? drawn->at : 0}};
    char line[SCREEN_REPORT];
    screen_text t = {line, 0, (int32_t)sizeof line};
    screen_text_add(&t, "shot ");
    screen_text_signed(&t, number);
    screen_text_add(&t, ": picture ");
    screen_text_signed(&t, index);
    if (drawn) {
        screen_text_add(&t, ", pitch ");
        screen_text_num(&t, drawn->pitch);
        screen_text_add(&t, " info ");
        screen_text_hex(&t, drawn->info);
        screen_text_add(&t, " attrib ");
        screen_text_hex(&t, drawn->attrib);
        screen_text_add(&t, " of ");
        screen_text_num(&t, g_targets.seen);
    }
    int good[3], n = 0;
    OrbisKernelVirtualQueryInfo info;
    for (int i = 0; i < 3; i++) {
        if (!ways[i].at) continue;
        const uint32_t room = readable(ways[i].at, &info);
        screen_text_add(&t, "; ");
        screen_text_add(&t, ways[i].how);
        screen_text_add(&t, " ");
        screen_text_hex(&t, ways[i].at);
        screen_text_add(&t, " may ");
        screen_text_hex(&t, (uint32_t)info.unk04);
        screen_text_add(&t, " type ");
        screen_text_signed(&t, info.unk05);
        screen_text_add(&t, " room ");
        screen_text_num(&t, room);
        if (room) good[n++] = i;
    }
    if (n) {
        const uint64_t at = ways[good[number % n]].at;
        const uint32_t room = readable(at, &info);
        char path[] = SHOT_PATH;
        path[sizeof SHOT_PATH - 6] = (char)('0' + number);
        const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        uint32_t done = 0;
        while (fd >= 0 && done < room) {
            const uint32_t now = room - done < sizeof piece ? room - done : (uint32_t)sizeof piece;
            memcpy(piece, (const void *)(at + done), now);
            if (write(fd, piece, now) != (ssize_t)now) break;
            done += now;
            sceKernelUsleep(1000); // the game goes first
        }
        if (fd >= 0) close(fd);
        screen_text_add(&t, "; kept ");
        screen_text_num(&t, done);
        screen_text_add(&t, " bytes of ");
        screen_text_add(&t, ways[good[number % n]].how);
    } else
        screen_text_add(&t, "; no picture to read");
    line[t.n] = 0;
    log_line(line);
}

// On the plugin's own thread: the pages of the functions have to be made writable, which a hook of
// the game's thread may not do.
static void screen_start(void) {
    screen_begin(&g_screen);
    // Only the app for experiments asks for this. No game is known to have suffered from it, but it writes
    // into functions of the system while they are in use, and a call has no need of that.
    const int asked = open(SCREEN_ASK, O_RDONLY);
    if (asked < 0) {
        log_line("screen: the probe was not asked for; libSceVideoOut is left alone");
        return;
    }
    if (read(asked, &g_place, sizeof g_place) != sizeof g_place) g_place.magic = 0;
    close(asked);
    g_set_attribute = find("libSceVideoOut.sprx", "sceVideoOutSetBufferAttribute");
    g_register_buffers = find("libSceVideoOut.sprx", "sceVideoOutRegisterBuffers");
    g_submit_flip = find("libSceVideoOut.sprx", "sceVideoOutSubmitFlip");
    g_flip_status = find("libSceVideoOut.sprx", "sceVideoOutGetFlipStatus");
    // sceVideoOutSetBufferAttribute2 is in no header of ours and what its arguments are is known only
    // from other people's work on the console, so the probe says whether the firmware has it and
    // leaves it alone: passing a call of a game on with the wrong arguments would be its end.
    g_attribute2 = find("libSceVideoOut.sprx", "sceVideoOutSetBufferAttribute2") != NULL;
    static const char *const gnm[] = {"libSceGnmDriverForNeoMode.sprx", "libSceGnmDriver.sprx"}; // the first one on a PS4 Pro
    for (int i = 0; i < 2 && !g_gnm_flip_work; i++) {
        g_gnm_flip = find_loaded(gnm[i], "sceGnmSubmitAndFlipCommandBuffers");
        g_gnm_flip_work = find_loaded(gnm[i], "sceGnmSubmitAndFlipCommandBuffersForWorkload");
    }
    void *const from[WATCH] = {(void *)g_set_attribute, (void *)g_register_buffers, (void *)g_submit_flip, (void *)g_gnm_flip, (void *)g_gnm_flip_work};
    void *const to[WATCH] = {(void *)on_attribute, (void *)on_register, (void *)on_flip, (void *)on_gnm_flip, (void *)on_gnm_flip_work};
    for (int i = 0; i < WATCH; i++) { // one that cannot be watched is left alone
        const uintptr_t page = (uintptr_t)from[i] & ~(uintptr_t)0x3fff;
        g_can[i] = from[i] && hook_prepare(&g_watch[i], from[i], to[i]) == 0 && sceKernelMprotect((void *)page, 0x4000, 7) == 0;
        g_caught[i] = !g_can[i];
        g_watching |= g_can[i] << i;
    }
    char line[SCREEN_REPORT];
    screen_text t = {line, 0, (int32_t)sizeof line};
    screen_text_add(&t, g_watching ? "screen: the probe watches the game, functions " : "screen: the probe is not watching");
    screen_text_hex(&t, (uint32_t)g_watching);
    screen_text_add(&t, g_place.magic == SHOT_PLACE_MAGIC ? ", knows the library's place" : ", without the library's place");
    screen_text_add(&t, g_attribute2 ? ", the firmware has attribute2" : ", the firmware has no attribute2");
    line[t.n] = 0;
    log_line(line);
}

// Once a second, from the probe's own thread: what the console says about the port, the hooks set
// again for the game's next call, and the line for the log.
static void screen_tell(void) {
    static uint32_t began, seen, shots;
    static const uint32_t shot_at[SHOTS] = {5000, 15000, 40000}; // after the first flip we caught
    static int let_go;
    const uint32_t now = (uint32_t)(sceKernelGetProcessTime() / 1000);
    if (!began) began = now;
    if (!seen && g_screen.handle >= 0) seen = now;
    if (g_flip_status && g_screen.handle >= 0) {
        OrbisVideoOutFlipStatus status = {0};
        const int rc = g_flip_status(g_screen.handle, &status);
        screen_looked(&g_screen, status.num, status.currentBuffer, rc);
    }
    // After a minute a game has long since asked for its buffers: whatever has not been caught by
    // then is given back, and from there on the probe only reads the console's counter.
    if (seen && shots < SHOTS && now - seen >= shot_at[shots]) {
        shot_take((int)shots++);
        g_targets_new = 0;
        for (int i = FLIPS; i < WATCH && shots < SHOTS; i++) g_caught[i] = !g_can[i]; // the next one wants fresh commands
    }
    if (!let_go && now - began > 60000) {
        let_go = 1;
        for (int i = 0; i < WATCH; i++)
            if (!g_caught[i]) hook_drop(&g_watch[i]), g_caught[i] = 1;
        log_line("screen: the game's functions are its own again; only the console's counter is read now");
    }
    for (int i = 0; i < WATCH; i++)
        if (!g_caught[i]) hook_put(&g_watch[i]);
    char line[SCREEN_REPORT];
    if (screen_report(&g_screen, line, (int32_t)sizeof line, now) > 0) log_line(line);
}

static int setup(void) {
    unlink(MIC_LOG);
    g_log_fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    prx_log(g_hooked ? "=== VOICE INJECT PRX v17, from a thread of the game ===" : "=== VOICE INJECT PRX v17, direct ===");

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

static void *screen_thread(void *arg) {
    (void)arg;
    scePthreadDetach(scePthreadSelf());
    screen_start();
    while (g_running && g_watching) {
        screen_tell();
        sceKernelUsleep(SCREEN_SECOND_MS * 1000);
    }
    return NULL;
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
    // A hook of the probe that is still set would send the game to where the plugin used to be.
    if (g_watching) {
        g_watching = 0;
        for (int i = 0; i < WATCH; i++) if (g_can[i]) hook_drop(&g_watch[i]);
    }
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
