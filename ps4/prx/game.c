// SPDX-License-Identifier: AGPL-3.0-or-later
#include "game.h"

#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <ps4/kernel.h>
#include <ps4/mdbg.h>

#include "log.h"

// In struct proc, on firmware 14.02. Found by searching each process for its title ID and name.
#define PROC_PID 0xb0
#define PROC_TITLE 0x390
#define PROC_NAME 0x454
#define EBOOT "eboot.bin"
// In libSceAudioOut of firmware 14.02, from the code of sceAudioOutGetLastOutputTime: the address
// of the table of outputs and, in it, the time of the last sound.
#define SOUND_TABLE 0x1c330
#define SOUND_PORTS 26
#define SOUND_PORT_SIZE 0x250
#define SOUND_PORT_TIME 0x40

static int is_kernel(intptr_t p) { return (uint64_t)p >> 47 == 0x1ffff; }

int game_firmware_ok(void) { return kernel_get_fw_version() >> 16 == 0x1402; }

void console_look(console_state *out)
{
    memset(out, 0, sizeof *out);
    if (!game_firmware_ok()) return;
    intptr_t p = (intptr_t)kernel_getlong(KERNEL_ADDRESS_ALLPROC);
    for (int i = 0; i < 300 && is_kernel(p); i++, p = (intptr_t)kernel_getlong(p)) {
        char title[10], name[sizeof out->name];
        if (kernel_copyout(p + PROC_TITLE, title, sizeof title) != 0 || title[9])
            continue;
        const int app = app_title(title), launcher = launcher_title(title);
        if (!app && !launcher && !game_title(title))
            continue;
        if (app) out->app_present = 1;
        if (launcher) out->launcher_present = 1;
        if (kernel_copyout(p + PROC_NAME, name, sizeof name) != 0)
            continue;
        name[sizeof name - 1] = 0;
        _Static_assert(sizeof "home-menu" == sizeof "dcord-app", "one size for both");
        if (app || launcher) { // GoldHEN looks for the game by name, and these have the same one
            if (strcmp(name, EBOOT) == 0) kernel_copyin(app ? "dcord-app" : "home-menu", p + PROC_NAME, sizeof "dcord-app");
        } else if (out->game) {
            out->processes += strcmp(title, out->title) == 0;
        } else { // the list starts with the newest process
            out->game = p, out->processes = 1;
            memcpy(out->title, title, sizeof title);
            memcpy(out->name, name, sizeof name);
        }
    }
}

int64_t game_last_sound(const console_state *state)
{
    static uint8_t ports[SOUND_PORTS][SOUND_PORT_SIZE];
    const pid_t pid = (pid_t)kernel_getint(state->game + PROC_PID);
    uint32_t handle;
    if (kernel_dynlib_handle(pid, "libSceAudioOut.sprx", &handle) != 0) return -2;
    const intptr_t base = kernel_dynlib_mapbase_addr(pid, handle);
    intptr_t table = 0;
    if (!base || mdbg_copyout(pid, base + SOUND_TABLE, &table, sizeof table) != 0) return 0;
    if (!table) return -1; // sceAudioOutInit creates it
    if (mdbg_copyout(pid, table, ports, sizeof ports) != 0) return 0;
    int64_t last = 0;
    for (int i = 0; i < SOUND_PORTS; i++) {
        int64_t at;
        memcpy(&at, ports[i] + SOUND_PORT_TIME, sizeof at);
        if (at > last) last = at;
    }
    return last;
}

int game_load_plugin(const console_state *state, const char *plugin)
{
    struct {
        char process[32], path[100];
        uint64_t handle;
    } __attribute__((packed)) load = {0};
    memcpy(load.process, state->name, sizeof load.process);
    strncpy(load.path, plugin, sizeof load.path - 1);

    // The rights belong to the host process (ScePartyDaemon): put them back at once.
    const pid_t me = getpid();
    uint8_t caps[16], full[16];
    memset(full, 0xff, sizeof full);
    const uint64_t authid = kernel_get_ucred_authid(me), attrs = kernel_get_ucred_attrs(me);
    if (kernel_get_ucred_caps(me, caps) != 0)
        return -1;
    kernel_set_ucred_authid(me, 0x3800000000000010ULL);
    kernel_set_ucred_caps(me, full);
    kernel_set_ucred_attrs(me, 0x4000000000000006ULL);
    const int rc = (int)syscall(500, 6, &load); // GoldHEN: load a PRX into a process
    kernel_set_ucred_attrs(me, attrs);
    kernel_set_ucred_caps(me, caps);
    kernel_set_ucred_authid(me, authid);
    LOG("game: plugin in %s (%s): rc 0x%x, module 0x%llx", state->title, state->name, (unsigned)rc, (unsigned long long)load.handle);
    return rc == 0 && load.handle ? 0 : -1;
}
