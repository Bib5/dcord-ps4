// SPDX-License-Identifier: AGPL-3.0-or-later
// A server joined while the program is already connected: the names of the people in voice are
// requested once, and channels come and go with the account's roles, without a reconnection.
#include "../../src/chat.c"
#include <assert.h>

void log_printf(const char *fmt, ...) { (void)fmt; }
static int muted, alerts, urgency;
static char said[400];
int prefs_get(const char *key) { return strcmp(key, "notify_voice") != 0 || !muted; }
static void alert(const char *context, const char *text, const char *icon, int urgent)
{
    assert(strncmp(icon, "https://cdn.discordapp.com/", 27) == 0);
    snprintf(said, sizeof said, "%s|%s", context, text);
    urgency = urgent, alerts++;
}
int notify_quiet_now(void) { return 0; }

static void event(const char *type, const char *json)
{
    cJSON *d = cJSON_Parse(json);
    assert(d);
    chat_dispatch(type, d);
    cJSON_Delete(d);
}
static int shown(const char *list, const char *id, const char *key) // -1: the channel is not listed
{
    cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(guild_of("50"), list))
        if (strcmp(str(c, "id"), id) == 0) return key ? cJSON_IsTrue(cJSON_GetObjectItem(c, key)) : 1;
    return -1;
}

// The last event for the app, as it gets it.
static cJSON *last_event(void)
{
    static cJSON *kept;
    cJSON_Delete(kept);
    return kept = next_event ? cJSON_Parse(events[(next_event - 1) % EVENT_RING]) : NULL;
}
static int ping_of(const char *channel, const char *guild, const char *more)
{
    static int id = 5000;
    char m[600];
    snprintf(m, sizeof m, "{\"id\":\"%d\",\"channel_id\":\"%s\",%s%s%s\"type\":0,\"content\":\"x\",\"author\":{\"id\":\"3\",\"username\":\"dan\"}%s}", id++, channel, guild ? "\"guild_id\":\"" : "", guild ? guild : "",
             guild ? "\"," : "", more);
    event("MESSAGE_CREATE", m);
    return (int)json_int(last_event(), "ping", -9);
}
static void pings_and_typing(void)
{
    event("READY", "{\"user\":{\"id\":\"1\",\"username\":\"me\"},\"users\":[{\"id\":\"3\",\"username\":\"dan\",\"global_name\":\"Dan\"}],"
                   "\"private_channels\":[{\"id\":\"30\",\"type\":1,\"recipient_ids\":[\"3\"]},{\"id\":\"31\",\"type\":1,\"recipient_ids\":[\"4\"]}],"
                   "\"guilds\":[{\"id\":\"50\",\"properties\":{\"name\":\"A\",\"owner_id\":\"1\",\"default_message_notifications\":1},\"roles\":[],\"channels\":[{\"id\":\"51\",\"type\":0,\"name\":\"a\"},{\"id\":\"52\",\"type\":0,\"name\":\"b\"},{\"id\":\"53\",\"type\":0,\"name\":\"c\"}]},"
                   "{\"id\":\"60\",\"properties\":{\"name\":\"Quiet\",\"owner_id\":\"1\"},\"roles\":[],\"channels\":[{\"id\":\"61\",\"type\":0,\"name\":\"q\"}]}],"
                   "\"user_guild_settings\":{\"entries\":[{\"guild_id\":\"60\",\"muted\":true},{\"guild_id\":null,\"channel_overrides\":[{\"channel_id\":\"31\",\"muted\":true}]},"
                   "{\"guild_id\":\"50\",\"muted\":false,\"message_notifications\":3,\"channel_overrides\":[{\"channel_id\":\"52\",\"muted\":false,\"message_notifications\":0},{\"channel_id\":\"53\",\"muted\":true}]}]}}");
    const char *me = ",\"mentions\":[{\"id\":\"1\"}]";
    assert(ping_of("51", "50", "") == 0 && ping_of("52", "50", "") == 1 && ping_of("51", "50", me) == 2);
    assert(json_int(last_event(), "unread", -1) == -1 || json_int(last_event(), "unread", -1) == 1);
    assert(ping_of("53", "50", me) == -1 && ping_of("61", "60", me) == -1); // muted: whatever it says
    assert(ping_of("30", NULL, "") == 3 && ping_of("31", NULL, "") == -1);
    event("MESSAGE_ACK", "{\"channel_id\":\"51\",\"message_id\":\"5002\"}");
    assert(strcmp(str(last_event(), "t"), "ACK") == 0 && strcmp(str(last_event(), "message_id"), "5002") == 0);

    // Someone writes: with the name they have there; not us.
    event("TYPING_START", "{\"channel_id\":\"51\",\"guild_id\":\"50\",\"user_id\":\"7\",\"timestamp\":1,\"member\":{\"nick\":\"The Boss\",\"user\":{\"id\":\"7\",\"username\":\"x\"}}}");
    cJSON *e = last_event();
    assert(strcmp(str(e, "t"), "TYPING") == 0 && strcmp(str(e, "channel_id"), "51") == 0 && strcmp(str(e, "user_id"), "7") == 0 && strcmp(str(e, "name"), "The Boss") == 0);
    event("TYPING_START", "{\"channel_id\":\"30\",\"user_id\":\"3\",\"timestamp\":1}");
    assert(strcmp(str(last_event(), "name"), "Dan") == 0);
    const long before = next_event, tree_before = chat_tree_version();
    event("TYPING_START", "{\"channel_id\":\"30\",\"user_id\":\"1\",\"timestamp\":1}");
    assert(next_event == before && chat_tree_version() == tree_before);

    // The console's alerts do not read addresses out.
    static const char *const said_as[][2] = {{"https://cdn.discordapp.com/attachments/1/2/togif.gif", "sent a link"}, {"<https://a.b/c>", "sent a link"}, {"look https://a.b/c?d=e here", "look here"},
                                            {"https://a.b/c\nhttps://d.e", "sent a link"}, {"plain", "plain"}, {"a  b", "a  b"}};
    for (size_t i = 0; i < sizeof said_as / sizeof *said_as; i++) {
        cJSON *d = cJSON_CreateObject(), *a = cJSON_AddObjectToObject(d, "author");
        cJSON_AddStringToObject(d, "channel_id", "30"), cJSON_AddStringToObject(d, "content", said_as[i][0]);
        cJSON_AddStringToObject(a, "id", "3"), cJSON_AddStringToObject(a, "username", "dan");
        alert_text(d);
        cJSON_Delete(d);
        if (strcmp(alert_body, said_as[i][1]) != 0) printf("FAIL '%s' reads '%s'\n", said_as[i][0], alert_body), abort();
    }
    alert_title[0] = 0;
}

int main(void)
{
    char guild[32], ids[100][24];
    // Friends: on connecting, then as they change.
    chat_set_alert(alert);
    event("READY", "{\"user\":{\"id\":\"1\",\"username\":\"me\"},\"users\":[{\"id\":\"2\",\"username\":\"ana\"},{\"id\":\"3\",\"username\":\"dan\"}],\"guilds\":[],\"private_channels\":[],"
                   "\"relationships\":[{\"id\":\"2\",\"type\":1},{\"id\":\"3\",\"type\":4},{\"id\":\"4\",\"type\":2,\"user\":{\"id\":\"4\",\"username\":\"bad\"}}]}");
    assert(relation_of("2") == 1 && relation_of("3") == 4 && relation_of("4") == 2 && relation_of("5") == 0 && alerts == 0);
    event("RELATIONSHIP_ADD", "{\"id\":\"5\",\"type\":3,\"user\":{\"id\":\"5\",\"username\":\"newbie\",\"global_name\":\"Newbie\"},\"should_notify\":true}");
    assert(relation_of("5") == 3 && alerts == 1 && strcmp(said, "Newbie|sent you a friend request") == 0);
    event("RELATIONSHIP_ADD", "{\"id\":\"5\",\"type\":3}"); // once more: no second notice
    assert(alerts == 1);
    event("RELATIONSHIP_ADD", "{\"id\":\"5\",\"type\":1}"); // we accepted
    event("RELATIONSHIP_REMOVE", "{\"id\":\"5\",\"type\":3}"); // the request goes away, the friendship stays
    assert(relation_of("5") == 1 && alerts == 1);
    event("RELATIONSHIP_ADD", "{\"id\":\"3\",\"type\":1}"); // Dan accepted us
    assert(relation_of("3") == 1 && alerts == 2 && strcmp(said, "dan|accepted your friend request") == 0);
    event("RELATIONSHIP_REMOVE", "{\"id\":\"3\",\"type\":1}");
    event("RELATIONSHIP_UPDATE", "{\"id\":\"2\",\"nickname\":\"Annie\"}"); // no type: it stays what it was
    assert(relation_of("3") == 0 && relation_of("2") == 1 && cJSON_GetArraySize(cJSON_GetObjectItem(tree, "friends")) == 2 && alerts == 2);
    alerts = 0;
    event("READY", "{\"user\":{\"id\":\"1\",\"username\":\"me\"},\"users\":[{\"id\":\"2\",\"username\":\"ana\"}],\"guilds\":[],\"private_channels\":[]}");
    assert(chat_take_nameless(guild, ids, 100) == 0);

    // @everyone sees (1024) only channel 51; role 60 sees and writes (3072) and connects (1048576).
    event("GUILD_CREATE",
          "{\"id\":\"50\",\"properties\":{\"name\":\"Alt server\",\"owner_id\":\"9\"},"
          "\"roles\":[{\"id\":\"50\",\"name\":\"@everyone\",\"permissions\":\"1024\"},{\"id\":\"60\",\"name\":\"member\",\"permissions\":\"1051648\"}],"
          "\"members\":[{\"user\":{\"id\":\"1\"},\"roles\":[]}],"
          "\"channels\":[{\"id\":\"51\",\"type\":0,\"name\":\"reguli\",\"last_message_id\":\"700\"},"
          "{\"id\":\"52\",\"type\":0,\"name\":\"hidden\",\"permission_overwrites\":[{\"id\":\"50\",\"type\":0,\"allow\":\"0\",\"deny\":\"1024\"},{\"id\":\"60\",\"type\":0,\"allow\":\"1024\",\"deny\":\"0\"}]},"
          "{\"id\":\"53\",\"type\":2,\"name\":\"Voice\",\"user_limit\":4}],"
          "\"voice_states\":[{\"user_id\":\"2\",\"channel_id\":\"53\"},{\"user_id\":\"3\",\"channel_id\":\"53\"},{\"user_id\":\"4\",\"channel_id\":\"53\"}]}");
    assert(shown("channels", "51", "can_send") == 0 && shown("channels", "52", NULL) == -1 && shown("rooms", "53", "can_connect") == 0);

    // We know Ana; the other two are requested, only once.
    assert(chat_take_nameless(guild, ids, 100) == 2 && strcmp(guild, "50") == 0);
    assert(strcmp(ids[0], "3") == 0 && strcmp(ids[1], "4") == 0);
    assert(chat_take_nameless(guild, ids, 100) == 0);
    const long before = chat_tree_version();
    event("GUILD_MEMBERS_CHUNK", "{\"guild_id\":\"50\",\"members\":[{\"user\":{\"id\":\"3\",\"username\":\"dan\",\"global_name\":\"Dan\",\"avatar\":\"abc\"}}],\"not_found\":[\"4\"]}");
    assert(strcmp(display_name("3"), "Dan") == 0 && chat_tree_version() > before);
    assert(strcmp(str(cJSON_GetObjectItem(cJSON_GetObjectItem(tree, "users"), "3"), "avatar"), "abc") == 0);
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"4\",\"channel_id\":\"53\",\"self_mute\":true}");
    assert(chat_take_nameless(guild, ids, 100) == 0); // already requested, not found

    // A new message, then we get the role: the hidden channel and the right to connect appear, unread stays.
    event("MESSAGE_CREATE", "{\"id\":\"800\",\"channel_id\":\"51\",\"guild_id\":\"50\",\"type\":0,\"content\":\"hello\",\"author\":{\"id\":\"3\",\"username\":\"dan\"}}");
    event("GUILD_MEMBER_UPDATE", "{\"guild_id\":\"50\",\"user\":{\"id\":\"3\"},\"roles\":[\"60\"]}"); // someone else's
    assert(shown("channels", "52", NULL) == -1);
    event("GUILD_MEMBER_UPDATE", "{\"guild_id\":\"50\",\"user\":{\"id\":\"1\"},\"roles\":[\"60\"]}");
    assert(shown("channels", "51", "can_send") == 1 && shown("channels", "52", NULL) == 1 && shown("rooms", "53", "can_connect") == 1);
    assert(strcmp(str(find_channel("51"), "last_message_id"), "800") == 0);

    // The role changes, a channel changes, then the role goes away.
    event("GUILD_ROLE_UPDATE", "{\"guild_id\":\"50\",\"role\":{\"id\":\"60\",\"name\":\"member\",\"permissions\":\"1024\"}}");
    assert(shown("channels", "51", "can_send") == 0 && shown("rooms", "53", "can_connect") == 0 && shown("channels", "52", NULL) == 1);
    event("GUILD_ROLE_CREATE", "{\"guild_id\":\"50\",\"role\":{\"id\":\"61\",\"name\":\"fresh\",\"permissions\":\"8\"}}");
    assert(strcmp(str(cJSON_GetObjectItem(guild_of("50"), "roles"), "61"), "fresh") == 0);
    event("CHANNEL_DELETE", "{\"id\":\"51\",\"guild_id\":\"50\",\"type\":0}");
    event("GUILD_ROLE_DELETE", "{\"guild_id\":\"50\",\"role_id\":\"60\"}");
    assert(shown("channels", "51", NULL) == -1 && shown("channels", "52", NULL) == -1);
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(guild_of("50"), "rooms")) == 1);

    // News from the call: only about others and only in the channel we are in.
    chat_set_alert(alert);
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"2\",\"channel_id\":null}");
    assert(!alerts); // we are nowhere
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"1\",\"channel_id\":\"53\"}");
    assert(!alerts);
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"2\",\"channel_id\":\"53\"}");
    assert(alerts == 1 && urgency == 2 && strcmp(said, "Voice|ana joined the call") == 0);
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"2\",\"channel_id\":\"53\",\"self_mute\":true}");
    assert(alerts == 1); // only muted the microphone
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"2\",\"channel_id\":\"53\",\"self_stream\":true}");
    assert(alerts == 2 && strcmp(said, "Voice|ana is sharing their screen") == 0);
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"2\",\"channel_id\":\"53\"}");
    assert(alerts == 3 && strcmp(said, "Voice|ana stopped sharing their screen") == 0);
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"5\",\"channel_id\":\"99\",\"member\":{\"user\":{\"id\":\"5\",\"username\":\"ion\"}}}");
    assert(alerts == 3); // in another channel
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"5\",\"channel_id\":\"53\"}");
    assert(alerts == 4 && strcmp(said, "Voice|ion joined the call") == 0);
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"5\",\"channel_id\":\"99\"}");
    assert(alerts == 5 && strcmp(said, "Voice|ion left the call") == 0);
    muted = 1;
    event("VOICE_STATE_UPDATE", "{\"guild_id\":\"50\",\"user_id\":\"2\",\"channel_id\":null}");
    assert(alerts == 5); // turned off in Settings
    muted = 0;

    event("GUILD_DELETE", "{\"id\":\"50\"}");
    assert(!guild_of("50") && !cJSON_GetObjectItem(raw, "50"));
    chat_reset();
    pings_and_typing();
    puts("members_test: ok");
    return 0;
}
