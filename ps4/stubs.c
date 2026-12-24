// SPDX-License-Identifier: AGPL-3.0-or-later
// The parts of dcord that the PS4 does not have: Go Live, the PS5 overlay, its notifications.
#include "notify.h"
#include "playing.h"
#include "stream.h"
#include "voice.h"

#ifndef DCORD_PS4 // in the app: ps4/ui/watch.c
void stream_on_dispatch(const char *type, cJSON *d) { (void)type, (void)d; }
cJSON *stream_take_gateway(void) { return NULL; }
#endif

#ifndef DCORD_PS4 // in the app: src/playing.c
void playing_now(char title[16], char *name, size_t cap) { (void)cap; title[0] = name[0] = 0; }
void playing_cover(const char *title, const char *token, char *out, size_t cap)
{
    (void)title, (void)token, (void)cap;
    out[0] = 0;
}
#endif

