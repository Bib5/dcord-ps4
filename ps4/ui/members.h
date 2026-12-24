// SPDX-License-Identifier: AGPL-3.0-or-later
// A channel's member list, as on the right of the PC client: Discord sends it in chunks of a hundred
// rows and then only the changes. One at a time, while someone looks at it.
#pragma once
#include <cJSON.h>

void members_event(cJSON *d); // GUILD_MEMBER_LIST_UPDATE
void members_reset(void);     // a new session: the subscription has to be sent again
// What has to be sent through the gateway (op 37), or NULL; the caller frees it.
cJSON *members_take_subscription(void);
// The list for the app, or {"version":n} if it already has this version. last: the last row it
// shows; past it the next ones are requested too. The caller frees it.
//   {"version","guild","channel","count","online","total","rows":[{"group","count"}|{"id","name",…}]}
char *members_json(const char *guild, const char *channel, int last, long version);
