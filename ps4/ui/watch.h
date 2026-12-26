// SPDX-License-Identifier: AGPL-3.0-or-later
// The stream (screen share) of someone in our call, to the app. Discord keeps it on a connection
// apart from the call, with its own keys (docs.discord.food/topics/voice-connections, Streams).
#pragma once

// The answer to GET /api/watch: the HTTP header, then records while the app watches. It blocks until
// the app closes, the stream ends or we leave the call. One record:
//   u8 type: 'V' an H.264 picture (Annex B), 'A' an Opus packet, 'S' the state: one word, then on
//      the next line the reason, for the user
//   u8 1 if decoding can start at this picture; u16 zero; u32 the length; u32 the time (90 or 48 kHz)
//   then the bytes. Numbers are little-endian. States: connecting, ended, failed (the last two
//   close). The app can send 'K': it needs a key picture; 'L': the picture is too large
//   for the console, we want a smaller one.
#define WATCH_HEAD 12
void watch_serve(int fd, const char *user_id);

// The gateway thread (src/gateway.c), as for our own stream (src/stream.h): what to send, and what came.
#include <cJSON.h>
cJSON *watch_take_gateway(void);
void watch_on_dispatch(const char *type, cJSON *d);
