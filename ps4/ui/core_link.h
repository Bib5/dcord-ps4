// SPDX-License-Identifier: AGPL-3.0-or-later
// Where the Discord core runs. Usually in the background program (ps4/prx/ingame.c), which stays
// connected while a game freezes the app: at start and on return there is nothing to reconnect.
// If GoldHEN's PayLoader is closed, in the app.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "dcord_test.h"
#define CORE_PORT DCORD_PORT(9041)

// 1 if a core answers on CORE_PORT to the key in the file (which it loads).
// Called with 1 before the key is opened and with 0 after it: whoever runs as another user than apps do.
extern void (*core_link_files)(int);
int core_link_ready(const char *key_path);
// The core that answered is not `build`, this app's own: asks it to leave. 1 if it does; core_link_start
// then waits until it is gone. 0: the same version, or one too old to know how (the console has to restart).
int core_link_replace(const char *build);
// Starts the background program: `program` is its file, compressed with zlib. Returns at once; the
// rest happens on a thread, where own_core is called if the app is left on its own.
void core_link_start(const char *key_path, const char *program, void (*own_core)(void));
// 1 while the program is being read: whoever else needs the disc waits, two at once take much longer.
int core_link_reading(void);
#ifdef __cplusplus
}
#endif
