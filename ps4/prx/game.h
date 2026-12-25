// SPDX-License-Identifier: AGPL-3.0-or-later
// The running game and the Dcord app, seen from the background program.
#pragma once
#include <stdint.h>
#include <string.h>

// The app, and the second one for trying things out (make pkg TEST=1): neither is a game. Taken for one,
// the second would have had the plugin loaded into it during a call.
static inline int app_title(const char *t) { return strcmp(t, "DCPS00001") == 0 || strcmp(t, "DCPS00002") == 0; }

// Home screens that take the place of the console's, and the services behind their PS button, which run all
// the time: Itemzflow (ITEM00001, ITEM00002) and Orbita, made from it (IFPS00001, IFPS00002). Not games.
#define HAS_LAUNCHER 1
static inline int launcher_title(const char *t) { return strncmp(t, "ITEM", 4) == 0 || strncmp(t, "IFPS", 4) == 0; }

// A title ID: four letters and five digits. CUSA for PS4 games, others for ports and PS1 games;
// NPXS are the console's own programs.
static inline int game_title(const char *t)
{
    for (int i = 0; i < 9; i++)
        if (i < 4 ? t[i] < 'A' || t[i] > 'Z' : t[i] < '0' || t[i] > '9') return 0;
    return !t[9] && strncmp(t, "NPXS", 4) != 0 && !app_title(t) && !launcher_title(t);
}

typedef struct {
    intptr_t game;   // struct proc of the game, 0 when there is none
    char title[10];
    char name[32];   // of the program: eboot.bin, but Call of Duty moves on to default.elf
    int processes;   // how many have the game's title
    int app_present; // the Dcord app's process exists (running or frozen)
    int launcher_present; // the PS button leads to another home screen, not to the console's
} console_state;

// Every offset in game.c is for this firmware. On another one the game is never looked at: no plugin,
// and the call ends when the app leaves the screen.
#define GAME_FIRMWARE "14.02"
int game_firmware_ok(void);
void console_look(console_state *out);
// When the game last played sound, in microseconds since it started; 0 if it has not yet played
// or that cannot be known, -1 if it has not even started its sound, -2 if it has not loaded the library.
int64_t game_last_sound(const console_state *state);
// Loads the plugin into the game through GoldHEN. 0 on success.
int game_load_plugin(const console_state *state, const char *plugin);
