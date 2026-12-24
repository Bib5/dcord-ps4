// SPDX-License-Identifier: AGPL-3.0-or-later
// Drops, while it arrives, what Dcord never reads from READY and READY_SUPPLEMENTAL, Discord's two
// messages about the whole account. In a big account they are many MB, and the background program
// lives in a system process with little memory. Every other message passes through unchanged.
// A server's channels come out as one string with their JSON in it: as objects they take ten times
// more, so chat.c opens them one server at a time.
// chat.c, voice.c and gateway.c read these messages: a new field there needs a line in json_trim.c.
#pragma once
#include <stddef.h>

#define JSON_TRIM_KEY 48
#define JSON_TRIM_ROOM(n) (2 * (n) + 2 * JSON_TRIM_KEY + 8) // quotes inside that string take two bytes; plus a key from before

typedef struct {
    struct {
        unsigned char kind, array, some;
    } in[12]; // the containers around this byte
    int depth, state, next;
    int take;                       // inside a value: 1 copy it, -1 drop it, 0 not in one
    int deep, quoted, escaped, bare; // where in that value
    int text;                       // how deep the array that comes out as a string is, 0 outside one
    int whole;                      // nothing (more) to drop in this message
    int naming;                     // this value is the message's type
    char key[JSON_TRIM_KEY], type[24];
    int key_len, type_len;
} json_trim;

void json_trim_start(json_trim *t); // before each message
// Writes what stays of in[0..n) to out, which has room for JSON_TRIM_ROOM(n) bytes; returns how much.
size_t json_trim_feed(json_trim *t, char *out, const char *in, size_t n);
