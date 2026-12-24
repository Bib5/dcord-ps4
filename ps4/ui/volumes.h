// SPDX-License-Identifier: AGPL-3.0-or-later
// How loud we hear each person in the call: 0 (muted, only for us) .. 200 percent.
#pragma once
#include <cJSON.h>

#define VOLUME_MAX 200
void volumes_start(const char *folder); // folder/volume.txt, one line each, "id percent"
void volumes_set(const char *user, int percent);
int volumes_get(const char *user); // 100 if we did not change it; called by the voice engine every 20 ms
cJSON *volumes_json(void);         // {"id": percent}, only the changed ones
