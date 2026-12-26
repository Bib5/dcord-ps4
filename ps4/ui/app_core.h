// SPDX-License-Identifier: AGPL-3.0-or-later
// The Discord core inside the app.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
// A socket linked directly to the local API, without a port: -1 if not possible.
int app_core_dial(void);
// The same, for the sound of calls (microphone and playback).
int app_core_dial_audio(void);
// The local API on 127.0.0.1:port: first the port (-1 if taken), then a thread that answers on it.
int app_core_listen(int port);
int app_core_serve(int fd, int port);
// tls_global_init, once, from any thread. 0 on success.
int app_core_tls(void);
// The local API's key, new at every start. tls_global_init first.
int app_core_key(void);
// Starts everything: network, the saved session (or the QR sign-in) and the live connection. The API
// key goes to key_file (NULL: it stays in the process).
int app_core_start(const char *session_dir, const char *prefs_dir, int user, const char *key_file);
// The background program: the core never closes. "Quit" disconnects it until app_core_wake, and
// "Sign out" takes it to the sign-in. as_app(1)/as_app(0): between them the session's files can be opened.
void app_core_resident(void (*as_app)(int));
void app_core_files(void (*as_app)(int)); // only the second part of it
void app_core_rest(void); // the same, when the console itself goes to sleep
void app_core_wake(void);
int app_core_asleep(void);
// An update brings a newer program: this one ends. `told` is the app's connection, closed when we are
// gone. app_core_told: that connection, or -1. app_core_end: after app_core_stop, ends the core's threads.
void app_core_leave(int told);
int app_core_told(void);
void app_core_end(void);
// What the console uses, as JSON (ps4/prx/system_look.h); NULL where only the app runs.
extern char *(*app_core_system)(void);
// 1 when the core runs in the background program, so in games too.
int app_core_outlives(void);
// The API key, for a core in another process.
int core_key_save(const char *path);
int core_key_load(const char *path);
const char *core_key_text(void);
// Leaves the call and closes the live connection; call it before the app exits.
void app_core_stop(void);
// 1 after "Sign out" or "Quit": the app has to close.
int app_core_closing(void);
#ifdef __cplusplus
}
#endif
