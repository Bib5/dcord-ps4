// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/prx/game.c over a made-up list of processes: which one is the game, and which one GoldHEN will find
// when it looks for "eboot.bin".
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../prx/game.c"

#define BASE ((intptr_t)0xffff800000000000ll)
static uint8_t memory[16][0x800];
static int count;
const intptr_t KERNEL_ADDRESS_ALLPROC = BASE + 15 * 0x800;
static uint8_t *at(intptr_t p) { return &memory[0][0] + (p - BASE); }
uint32_t kernel_get_fw_version(void) { return 0x14020001; }
uint64_t kernel_getlong(intptr_t p) { uint64_t v; memcpy(&v, at(p), 8); return v; }
uint32_t kernel_getint(intptr_t p) { uint32_t v; memcpy(&v, at(p), 4); return v; }
int kernel_copyout(intptr_t p, void *to, size_t n) { memcpy(to, at(p), n); return 0; }
int kernel_copyin(const void *from, intptr_t p, size_t n) { memcpy(at(p), from, n); return 0; }
uint64_t kernel_get_ucred_authid(pid_t a) { (void)a; return 0; }
uint64_t kernel_get_ucred_attrs(pid_t a) { (void)a; return 0; }
int kernel_get_ucred_caps(pid_t a, uint8_t b[16]) { (void)a, (void)b; return -1; }
int kernel_set_ucred_authid(pid_t a, uint64_t b) { (void)a, (void)b; return 0; }
int kernel_set_ucred_caps(pid_t a, const uint8_t b[16]) { (void)a, (void)b; return 0; }
int kernel_set_ucred_attrs(pid_t a, uint64_t b) { (void)a, (void)b; return 0; }
// the game's own memory: the library's address of its table of outputs, and the table
#define LOADED_AT 0x900000000ll
int mdbg_copyout(pid_t pid, intptr_t from, void *to, size_t n)
{
    assert(pid == 77);
    const intptr_t table = 0x200000000ll;
    const int64_t played = 123456;
    memset(to, 0, n);
    if (from == LOADED_AT + SOUND_TABLE) memcpy(to, &table, sizeof table);
    else if (from == table) memcpy((uint8_t *)to + 3 * SOUND_PORT_SIZE + SOUND_PORT_TIME, &played, sizeof played);
    else return -1;
    return 0;
}
void log_printf(const char *f, ...) { (void)f; }

// newest first, as the console keeps them
static void processes(int n, const char *const list[][2])
{
    memset(memory, 0, sizeof memory);
    count = n;
    for (int i = 0; i <= n; i++) {
        const uint64_t next = i < n ? (uint64_t)(BASE + i * 0x800) : 0;
        memcpy(i ? memory[i - 1] : memory[15], &next, 8);
    }
    for (int i = 0; i < n; i++) strcpy((char *)memory[i] + PROC_TITLE, list[i][0]), strcpy((char *)memory[i] + PROC_NAME, list[i][1]);
}
static const char *found(void) // the first process GoldHEN sees with the name that every app has
{
    for (int i = 0; i < count; i++)
        if (strcmp((char *)memory[i] + PROC_NAME, EBOOT) == 0) return (char *)memory[i] + PROC_TITLE;
    return "";
}
// what the first process has loaded; after the last library the list goes on to number `then`, or ends (-1)
static void libraries(int n, const char *const *paths, int then)
{
    const uint64_t head = (uint64_t)(BASE + 14 * 0x800), loaded = LOADED_AT, handle = 9;
    const uint32_t pid = 77;
#define NODE(i) (head + 64 + (uint64_t)(i) * 128)
    memcpy(memory[0] + PROC_PID, &pid, 4);
    memcpy(memory[0] + 0x340, &head, 8);
    memcpy(at((intptr_t)head), &(uint64_t){NODE(0)}, 8);
    for (int i = 0; i < n; i++) {
        uint8_t *node = at((intptr_t)NODE(i));
        const uint64_t next = i + 1 < n ? NODE(i + 1) : then < 0 ? 0 : NODE(then), path = NODE(i) + 64;
        memcpy(node, &next, 8), memcpy(node + 8, &path, 8), memcpy(node + 40, &handle, 8), memcpy(node + 48, &loaded, 8);
        strcpy((char *)node + 64, paths[i]);
    }
}
static void too_long(int n) { (void)n; (void)!write(2, "look_test: it never came back\n", 30); _exit(1); }

#define LIST(...) processes(sizeof((const char *const[][2]){__VA_ARGS__}) / sizeof(const char *[2]), (const char *const[][2]){__VA_ARGS__})

int main(void)
{
    console_state c;
    LIST({"CUSA00419", "eboot.bin"}, {"DCPS00001", "eboot.bin"}, {"NPXS20001", "SceShellUI"});
    console_look(&c);
    assert(strcmp(c.title, "CUSA00419") == 0 && c.app_present && strcmp(found(), "CUSA00419") == 0);

    // Orbita's service waits for the PS button all the time: there is no game
    LIST({"IFPS00002", "eboot.bin"}, {"NPXS20001", "SceShellUI"});
    console_look(&c);
    assert(!c.game && !c.app_present);
    // Orbita came to the front after the game started, so it is the newer one; the plugin still goes to the game
    LIST({"IFPS00001", "eboot.bin"}, {"CUSA16602", "eboot.bin"}, {"IFPS00002", "eboot.bin"});
    console_look(&c);
    assert(strcmp(c.title, "CUSA16602") == 0 && strcmp(found(), "CUSA16602") == 0);
    // the same for Itemzflow, from which it came, and for a game that moved on to another program
    LIST({"ITEM00001", "eboot.bin"}, {"CUSA00018", "default.elf"}, {"ITEM00002", "eboot.bin"});
    console_look(&c);
    assert(strcmp(c.title, "CUSA00018") == 0 && strcmp(c.name, "default.elf") == 0 && strcmp(found(), "") == 0);
#ifdef HAS_LAUNCHER
    assert(c.launcher_present);
    LIST({"CUSA00419", "eboot.bin"});
    console_look(&c);
    assert(!c.launcher_present);
#endif
    // the game's last sound, read from the library that plays it
    LIST({"CUSA00419", "eboot.bin"}, {"DCPS00001", "eboot.bin"});
    console_look(&c);
    libraries(3, (const char *const[]){"/app0/eboot.bin", "/x/common/lib/libkernel.sprx", "/x/common/lib/libSceAudioOut.sprx"}, -1);
    assert(game_last_sound(&c) == 123456);
    libraries(2, (const char *const[]){"/app0/eboot.bin", "/x/common/lib/libkernel.sprx"}, -1);
    assert(game_last_sound(&c) == -2);
    // The game closes while we read: its list leads back into itself. On 26 Dec 2026 we went round in one for 18 minutes.
    signal(SIGALRM, too_long);
    alarm(3);
    libraries(2, (const char *const[]){"/app0/eboot.bin", "/x/common/lib/libkernel.sprx"}, 0);
    assert(game_last_sound(&c) == -2);
    alarm(0);
    // another program has its place by now
    libraries(1, (const char *const[]){"/x/common/lib/libSceAudioOut.sprx"}, -1);
    strcpy((char *)memory[0] + PROC_TITLE, "CUSA02644");
    assert(game_last_sound(&c) == -2);
    puts("look_test: ok");
    return 0;
}
