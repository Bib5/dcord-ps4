// SPDX-License-Identifier: AGPL-3.0-or-later
// What else the local API (src/web.c) needs and the PS4 does not have: Bluetooth, USB, the overlay,
// Remote Play and updates. The interface sees them off. See also ps4/stubs.c.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_core.h"
#include "app_path.h"
#include "broadcast.h"
#include "browser_auth.h"
#include "controller_voice.h"
#include "game_audio.h"
#include "headset.h"
#include "log.h"
#include "login.h"
#include "notify.h"
#include "overlay.h"
#include "playing.h"
#include "rp_pair.h"
#include "stream.h"
#include "update.h"
#include "usb_headset.h"
#include "voice.h"
#include "voice_audio.h"

// ---- voice: only the links from src/voice*.c to what is not ported
int cv_available(void) { return 0; }
const char *cv_state(void) { return "off"; }
void cv_set_tv(int tv) { (void)tv; }
void ga_tv_app_ready(void) {}

// ---- Go Live: the background program has the real ones (ps4/prx/share.c). A game freezes the app, so a core
// inside the app has nothing to show.
#define WEAK __attribute__((weak))
WEAK const char *bc_state(void) { return "off"; }
WEAK const char *bc_error(void) { return "Go Live needs the background program: turn on PayLoader Server in GoldHEN, then open Dcord again."; }
WEAK int bc_start(void) { return -1; }
WEAK void bc_stop(void) {}
WEAK void bc_forget_error(void) {}
WEAK void bc_set_sink(const bc_sink *to) { (void)to; }
WEAK void bc_request_keyframe(void) {}
WEAK int bc_paced(void) { return 0; }
WEAK void bc_profile(int *w, int *h, int *fps) { *w = 1280, *h = 720, *fps = 30; }
WEAK int bc_sound(void) { return 0; }
WEAK void bc_call_audio(const int16_t *stereo, int frames) { (void)stereo, (void)frames; }
WEAK const char *bc_seen(int *fps, int *kbps) { return *fps = *kbps = 0, ""; }
const char *bc_controller(void) { return "ok"; }
int bc_needs_pairing(void) { return 0; }
int32_t rp_foreground(void) { return -1; }
int32_t rp_used(void) { return -1; }
int rp_users(rp_user *out, int max) { (void)out, (void)max; return 0; }
int rp_use(int32_t user) { (void)user; return -1; }
int rp_pair(int32_t user, const char *pin) { (void)user, (void)pin; return -1; }
int rp_unpair(int32_t user) { (void)user; return -1; }
const char *rp_pair_state(void) { return "idle"; }
const char *rp_pair_error(void) { return ""; }

// ---- headsets
cJSON *hs_state_json(void) { return cJSON_CreateObject(); }
int hs_power(int on) { (void)on; return -1; }
int hs_scan(void) { return -1; }
int hs_connect(const char *a) { (void)a; return -1; }
int hs_disconnect(void) { return -1; }
int hs_forget(const char *a) { (void)a; return -1; }
size_t usb_headset_devices(usb_headset_device *out, size_t cap) { (void)out, (void)cap; return 0; }

// ---- the rest
int app_path_refresh(void) { return 0; }
int app_path_resolved(void) { return 0; }
const char *app_dir(void) { return "/app0"; }
void overlay_note_channel(const char *id) { (void)id; }
int overlay_reload(void) { return -1; }
// dcord's interface asks about the overlay; on the PS4 what matters is whether the core stays on in games.
const char *overlay_state(void) { return app_core_outlives() ? "resident" : "app"; }
cJSON *update_json(void) { return NULL; } // no object: the interface hides dcord's updates
void update_check(int force) { (void)force; }
int update_start(char *why, size_t cap) { snprintf(why, cap, "Not available on PS4."); return -1; }
int update_apply(void) { return -1; }
int update_restore(void) { return -1; }
int browser_auth_request(void) { return -1; }
void browser_auth_cancel(void) {}
int browser_auth_pending(void) { return login_waiting(); } // stops the QR code: the user signed in with the password

void log_app_activity(void) {}
void log_info_printf(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    LOG("%s", line);
}
