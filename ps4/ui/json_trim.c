// SPDX-License-Identifier: AGPL-3.0-or-later
#include "json_trim.h"

#include <string.h>

// What is read of each kind of object, and the kind of what is inside. WHOLE keeps all of a value.
// An array has the kind of its elements.
enum { WHOLE, MESSAGE, READY, USER, GUILD, ROLE, CHANNEL, OVERWRITE, EMOJI, VOICE, MEMBER, DM, RELATION, NOTIFY, READS, CALL,
       MORE, PRESENCES, PRESENCE, ACTIVITY };
typedef struct {
    const char *key;
    int kind;
} rule;
static const rule *const rules[] = {
    [MESSAGE] = (const rule[]){{"t", WHOLE}, {"s", WHOLE}, {"op", WHOLE}, {"d", WHOLE}, {0}},
    [READY] = (const rule[]){{"user", USER}, {"users", USER}, {"guilds", GUILD}, {"merged_members", MEMBER}, {"private_channels", DM},
                             {"relationships", RELATION}, {"user_guild_settings", NOTIFY}, {"read_state", READS}, {"calls", CALL},
                             {"session_id", WHOLE}, {"resume_gateway_url", WHOLE}, {0}},
    [USER] = (const rule[]){{"id", WHOLE}, {"username", WHOLE}, {"global_name", WHOLE}, {"avatar", WHOLE}, {"premium_type", WHOLE}, {0}},
    // Its "properties" have the same fields, one level down.
    [GUILD] = (const rule[]){{"id", WHOLE}, {"unavailable", WHOLE}, {"properties", GUILD}, {"name", WHOLE}, {"icon", WHOLE}, {"banner", WHOLE},
                             {"splash", WHOLE}, {"owner_id", WHOLE}, {"member_count", WHOLE}, {"premium_tier", WHOLE},
                             {"default_message_notifications", WHOLE}, {"roles", ROLE}, {"channels", CHANNEL}, {"emojis", EMOJI},
                             {"stickers", EMOJI}, {"voice_states", VOICE}, {0}},
    [ROLE] = (const rule[]){{"id", WHOLE}, {"name", WHOLE}, {"permissions", WHOLE}, {"position", WHOLE}, {"color", WHOLE}, {0}},
    [CHANNEL] = (const rule[]){{"id", WHOLE}, {"name", WHOLE}, {"type", WHOLE}, {"position", WHOLE}, {"parent_id", WHOLE}, {"topic", WHOLE},
                               {"last_message_id", WHOLE}, {"user_limit", WHOLE}, {"permission_overwrites", OVERWRITE}, {0}},
    [OVERWRITE] = (const rule[]){{"id", WHOLE}, {"type", WHOLE}, {"allow", WHOLE}, {"deny", WHOLE}, {0}},
    [EMOJI] = (const rule[]){{"id", WHOLE}, {"name", WHOLE}, {"animated", WHOLE}, {"format_type", WHOLE}, {"available", WHOLE}, {0}},
    [VOICE] = (const rule[]){{"user_id", WHOLE}, {"guild_id", WHOLE}, {"channel_id", WHOLE}, {"session_id", WHOLE}, {"self_mute", WHOLE},
                             {"self_deaf", WHOLE}, {"mute", WHOLE}, {"deaf", WHOLE}, {"self_stream", WHOLE}, {"self_video", WHOLE},
                             {"member", MEMBER}, {0}},
    [MEMBER] = (const rule[]){{"user_id", WHOLE}, {"roles", WHOLE}, {"user", USER}, {0}},
    [DM] = (const rule[]){{"id", WHOLE}, {"type", WHOLE}, {"last_message_id", WHOLE}, {"recipient_ids", WHOLE}, {"name", WHOLE}, {0}},
    [RELATION] = (const rule[]){{"id", WHOLE}, {"type", WHOLE}, {"user", USER}, {0}},
    // {"entries": [...]}, or in the older form the bare list; the overrides share these fields.
    [NOTIFY] = (const rule[]){{"entries", NOTIFY}, {"guild_id", WHOLE}, {"channel_id", WHOLE}, {"muted", WHOLE}, {"mute_config", WHOLE},
                              {"message_notifications", WHOLE}, {"suppress_everyone", WHOLE}, {"suppress_roles", WHOLE},
                              {"channel_overrides", NOTIFY}, {0}},
    [READS] = (const rule[]){{"entries", READS}, {"id", WHOLE}, {"last_message_id", WHOLE}, {"mention_count", WHOLE}, {0}},
    [CALL] = (const rule[]){{"voice_states", VOICE}, {0}},
    [MORE] = (const rule[]){{"merged_presences", PRESENCES}, {"guilds", GUILD}, {0}},
    [PRESENCES] = (const rule[]){{"friends", PRESENCE}, {0}},
    [PRESENCE] = (const rule[]){{"user_id", WHOLE}, {"status", WHOLE}, {"activities", ACTIVITY}, {0}},
    [ACTIVITY] = (const rule[]){{"type", WHOLE}, {"name", WHOLE}, {0}},
};

enum { VALUE, KEY, IN_KEY, COLON, DROPPED, AFTER };

void json_trim_start(json_trim *t)
{
    memset(t, 0, sizeof *t);
    t->next = MESSAGE;
}

static const rule *find(int kind, const char *key)
{
    const rule *r = rules[kind];
    while (r->key && strcmp(r->key, key) != 0)
        r++;
    return r->key ? r : NULL;
}

// The first byte of a value that is copied (take 1) or dropped (-1) whole.
static void begin(json_trim *t, int take, char c)
{
    t->take = take;
    t->quoted = c == '"';
    t->deep = c == '{' || c == '[';
    t->bare = !t->quoted && !t->deep;
    t->escaped = 0;
}

static size_t put(const json_trim *t, char *out, size_t w, char c)
{
    if (t->text && (c == '"' || c == '\\')) out[w++] = '\\';
    out[w++] = c;
    return w;
}

size_t json_trim_feed(json_trim *t, char *out, const char *in, size_t n)
{
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        const char c = in[i];
        if (t->whole) {
            memcpy(out + w, in + i, n - i);
            return w + n - i;
        }
        if (t->take && t->bare && (c == ',' || c == '}' || c == ']')) {
            t->take = 0; // a number ends with what comes after it, read below
            t->state = AFTER;
        }
        if (t->take) {
            if (t->take > 0) w = put(t, out, w, c);
            if (t->quoted) {
                if (t->escaped) t->escaped = 0;
                else if (c == '\\') t->escaped = 1;
                else if (c == '"') t->quoted = 0;
                else if (t->naming && t->type_len < (int)sizeof t->type - 1) t->type[t->type_len++] = c;
            } else if (c == '"') {
                t->quoted = 1;
            } else if (c == '{' || c == '[') {
                t->deep++;
            } else if (c == '}' || c == ']') {
                t->deep--;
            }
            if (!t->quoted && !t->deep && !t->bare) t->take = t->naming = 0, t->state = AFTER;
            continue;
        }
        if (t->state != IN_KEY && (c == ' ' || c == '\n' || c == '\t' || c == '\r')) continue;
        const int d = t->depth;
        if (t->state == DROPPED) {
            begin(t, -1, c);
        } else if ((c == '}' || c == ']') && d && t->state != IN_KEY && t->state != COLON) {
            w = put(t, out, w, c);
            t->state = AFTER;
            if (t->text == d) t->text = 0, w = put(t, out, w, '"');
            if (--t->depth == 0) t->whole = 1;
        } else if (t->state == VALUE) {
            if (d && t->in[d].array) {
                if (t->in[d].some) w = put(t, out, w, ',');
                t->in[d].some = 1;
                t->next = t->in[d].kind;
            } else if (t->next == CHANNEL && c == '[') {
                w = put(t, out, w, '"');
                t->text = d + 1;
            }
            w = put(t, out, w, c);
            if (t->next && (c == '{' || c == '[') && d + 1 < (int)(sizeof t->in / sizeof *t->in)) {
                t->depth++;
                t->in[d + 1].kind = (unsigned char)t->next, t->in[d + 1].array = c == '[', t->in[d + 1].some = 0;
                t->state = c == '[' ? VALUE : KEY;
            } else {
                begin(t, 1, c);
            }
        } else if (t->state == AFTER && c == ',') {
            t->state = t->in[d].array ? VALUE : KEY;
        } else if (t->state == KEY && c == '"') {
            t->key_len = 0;
            t->state = IN_KEY;
        } else if (t->state == IN_KEY) {
            // A key that is too long, or has an escape in it, is none of ours.
            if (c == '"' && !t->escaped) t->key[t->key_len < JSON_TRIM_KEY ? t->key_len : 0] = 0, t->state = COLON;
            else if (t->key_len < JSON_TRIM_KEY - 1 && c != '\\' && !t->escaped) t->key[t->key_len++] = c;
            else t->key_len = JSON_TRIM_KEY;
            t->escaped = c == '\\' && !t->escaped;
        } else if (t->state == COLON && c == ':') {
            const rule *r = find(t->in[d].kind, t->key);
            t->state = r ? VALUE : DROPPED;
            if (!r) continue;
            t->next = r->kind;
            if (t->in[d].some) w = put(t, out, w, ',');
            t->in[d].some = 1;
            w = put(t, out, w, '"');
            memcpy(out + w, t->key, (size_t)t->key_len);
            w += (size_t)t->key_len;
            w = put(t, out, w, '"');
            w = put(t, out, w, ':');
            if (t->in[d].kind != MESSAGE) continue;
            t->naming = t->key[0] == 't';
            if (t->key[0] != 'd') continue;
            t->next = strcmp(t->type, "READY") == 0 ? READY : strcmp(t->type, "READY_SUPPLEMENTAL") == 0 ? MORE : WHOLE;
            t->whole = !t->next;
        } else {
            out[w++] = c; // not JSON: cJSON says so
            t->whole = 1;
        }
    }
    return w;
}
