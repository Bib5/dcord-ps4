// The game in front on this console, for Discord's "Playing ..." (gateway.c sends it).
#pragma once
#include <stddef.h>
#include <stdint.h>

// Discord application whose image proxy shows game covers, and whose icon shows when a
// game has none. "" = name only, no pictures. This one is dcord's own, kept with its author's
// permission (24 Dec 2026): the covers of the games you play are proxied through it, and where a game
// has no cover its icon stands in. Anyone who would rather use their own makes one on
// discord.com/developers and puts its number here; nothing else changes.
#define PLAYING_APP_ID "1565829739241807882" // dcord's, by abhi245y (unverified: no bot)

// The status Discord shows while you play: the game's name in bold, "Playing on PlayStation 4" under
// it, the firmware under that, the cover at the side and the time since it started. cover: "" for none.
// Returns an object the caller owns, to put in the presence.
struct cJSON *playing_activity(const char *name, const char *cover, int64_t since_ms);
// The console's software version, "14.02", for that third line. Set once at the start; "" says nothing.
void playing_set_firmware(const char *text);

// Running Big App's title, or "" for none, Dcord, system apps or a failed query.
// Returns 1 when that app is Dcord itself (open or suspended, not closed).
// No metadata lookup or shared cache; safe outside the gateway thread.
int playing_title(char title[16]);
#ifdef DCORD_PS4
// The game or app open now ("" for none) and the folder with each title's param file: told by
// the background program (ps4/prx/ingame.c), which watches the console's processes.
void playing_set(const char *title, const char *folder);
#endif
// The running game's title and name (empty name when metadata is missing).
// Gateway thread only: it keeps the last title's name.
void playing_now(char title[16], char *name, size_t cap);
// The game's cover as a Discord asset ("mp:external/..."), or "" while it is looked up (a
// thread of its own: Discord's game catalog, else orbispatches.com; images go through Discord's
// proxy) or when there is none.
// Kept for the last 16 titles asked about.
void playing_cover(const char *title, const char *token, char *out, size_t cap);
// The two replies, read (for the tests): the lookup's icon URL, Discord's asset path.
int playing_icon_url(const char *lookup_json, char *out, size_t cap);
int playing_asset(const char *assets_json, char *out, size_t cap);
// Streaming Discord catalog lookup. Zero-initialize with .name set (kept alive during
// feeding). Feed returns 0 once matched; URL returns 0 when found and it fits in out.
// Objects that cannot fit with a NUL in the 64 KiB buffer are skipped.
typedef struct {
    const char *name;
    char object[65536], id[32], hash[33], word[7];
    size_t used, depth;
    int started, string, escape, collecting, oversized;
} playing_catalog;
int playing_catalog_feed(playing_catalog *c, const void *data, size_t len);
int playing_catalog_url(const playing_catalog *c, char *out, size_t cap);
// A title's name from the console's metadata folder: dir/<title>/param.json (PS5), else
// param.sfo (PS4). English when there is one, else the title's own language. 0 when found.
int playing_title_name(const char *dir, const char *title, char *name, size_t cap);
