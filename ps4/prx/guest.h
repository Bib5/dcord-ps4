// SPDX-License-Identifier: AGPL-3.0-or-later
// The background program is a guest in a system process, which has to go on after it leaves. So it
// may leave only when nothing of it is in use: a thread still running in memory that is gone would
// take that process down, and the console with it. Every thread, file and callback of ours is known
// here, those of the libraries too: the linker's --wrap brings their calls (GUEST_WRAP, ps4/ui/Makefile).
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Ends our connections, except `keep` (-1: none), and waits for our threads; they have to have been
// asked to stop. Returns how many still run after `ms`.
int guest_wait(int ms, int keep);
// The last thing before main returns, once guest_wait gave 0: closes our files, takes back what the
// process would call later, and returns all our memory. `keep` closes last.
void guest_forget(int keep);
// What our own threads have used so far: processor time, and how many times they woke up. The system process has threads
// of its own, which the figures for the whole process have in them. 0 when the console does not say.
int guest_use(int64_t *cpu_us, int64_t *wakes);
#ifdef __cplusplus
}
#endif
