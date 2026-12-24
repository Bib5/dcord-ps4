// SPDX-License-Identifier: AGPL-3.0-or-later
// The console's files for a chat: the gallery (screenshots and videos), USB, /data; uploading them to
// Discord; the new screenshot, held until it is pasted somewhere. Runs in the background program: the
// app sees nothing but its own folder.
#pragma once
#include <stddef.h>

#define FILES_SHOT_MINUTES 30

// root: "" on the console; in the tests, the folder that stands in for the root. Also starts the thread
// that watches the screenshots.
void files_start(const char *root);
// The current game ("" none): the new screenshots appear in its folder.
void files_title(const char *title);

// The answers are JSON for the app (freed by the caller).
// at: "" the places, "shots:" and "videos:" the gallery (newest first), otherwise a folder.
//   {"items":[{"name","path","kind":"folder|image|video|audio|file","size","when","game","thumb"}],"limit":MiB,"denied":bool}
char *files_list(const char *at, const char *channel);
// {"channel","files":[paths],"content","reply_to","nonce","waveform","seconds"} -> {"id":n} or {"error":…}
char *files_upload(const char *body);
// {"shot":{"id","path","name","thumb","left"}|null,"jobs":[{"id","nonce","channel","state","sent","total","error"}],
//  "program":files_program}
char *files_status(void);
extern const char *files_program; // which version of the background program is running; "" in the app
void files_shot_used(void);              // pasted: no longer waiting
char *files_read(const char *path, size_t *len); // a picture or a font of the console, for the screen; NULL if not allowed
