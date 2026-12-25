// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/prx/game.c over a made-up list of processes: which one is the game, and which one GoldHEN will find
// when it looks for "eboot.bin".
#include <assert.h>
#include <stdio.h>
#include <string.h>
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
int kernel_dynlib_handle(pid_t a, const char *b, uint32_t *c) { (void)a, (void)b, (void)c; return -1; }
intptr_t kernel_dynlib_mapbase_addr(pid_t a, uint32_t b) { (void)a, (void)b; return 0; }
uint64_t kernel_get_ucred_authid(pid_t a) { (void)a; return 0; }
uint64_t kernel_get_ucred_attrs(pid_t a) { (void)a; return 0; }
int kernel_get_ucred_caps(pid_t a, uint8_t b[16]) { (void)a, (void)b; return -1; }
int kernel_set_ucred_authid(pid_t a, uint64_t b) { (void)a, (void)b; return 0; }
int kernel_set_ucred_caps(pid_t a, const uint8_t b[16]) { (void)a, (void)b; return 0; }
int kernel_set_ucred_attrs(pid_t a, uint64_t b) { (void)a, (void)b; return 0; }
int mdbg_copyout(pid_t a, intptr_t b, void *c, size_t d) { (void)a, (void)b, (void)c, (void)d; return -1; }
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
    puts("look_test: ok");
    return 0;
}
