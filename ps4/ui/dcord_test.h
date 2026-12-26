// SPDX-License-Identifier: AGPL-3.0-or-later
// The second app (make pkg TEST=1) installs beside the first one and has everything of its own: ports, background
// program, plugin, settings, files. It used to share them, and a test that went wrong took the first app's calls
// away (26 Dec 2026). They share only the account's session, in /data/ps4-discord: signing out signs out both.
// Whoever makes a file on the console or opens a port says it with these; nothing else should ask which app it is.
// The ports of src/ and app/ are next to their first ones: voice_audio.h, voice_audio.hpp, client.hpp.
#pragma once
#ifdef DCORD_TEST
#define DCORD_SPACE "-test"
#define DCORD_PORT(n) ((n) + 100)
#else
#define DCORD_SPACE ""
#define DCORD_PORT(n) (n)
#endif
#ifdef DCORD_INSIDE // a part of another app (inside.hpp), which may run as another user: only its log is its own
#define DCORD_TAG "-inside"
#else
#define DCORD_TAG DCORD_SPACE
#endif
