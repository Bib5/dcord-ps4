// SPDX-License-Identifier: AGPL-3.0-or-later
// The console's sound for Go Live. Its sound service keeps the mix of everything that plays in shared memory, for the
// console's own recordings; what is here was read from that service and from the one that records (26.12.2026).
//   "restrict"  all but the ports that were opened as restricted (bit 16 of sceAudioOutOpen's last argument)
//   "full"      everything
// The call is played on a restricted port (voice_inject.c, audio_out.cpp), so viewers do not hear themselves. That is
// also checked while it runs: if the call is found in the sound, no more of it is sent.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { SOUND_OFF, SOUND_ON, SOUND_NONE, SOUND_ECHO }; // NONE: the console does not give it; ECHO: the call was in it
void sound_start(void (*to)(const uint8_t *opus, size_t n)); // 48 kHz stereo, 10 ms each, from a thread of its own
void sound_stop(void);                                       // back when that thread has ended
int sound_state(void);
void sound_call(const int16_t *stereo, int frames); // what the call plays, as it leaves

// The memory: a ring behind a head of 16 bytes, SOUND_SIZE in all. Someone else writes it all the time; we only read.
enum { SOUND_RESTRICT, SOUND_FULL, SOUND_AUX, SOUND_SIZE = 0x10000 };
const void *sound_memory(int which); // NULL when it cannot be had; ps4/tests/sound.c has another
void sound_give_back(const void *p);
