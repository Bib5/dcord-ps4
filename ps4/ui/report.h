// SPDX-License-Identifier: AGPL-3.0-or-later
// "Share logs" in Settings, off until the user turns it on: once a day the programs' own logs go to the project, so that
// Dcord can be made to work on more consoles than the one it is tested on. They go to a small server of the project
// (tools/reports), which puts them into a repository on GitHub: the key to that repository is there, never in here.
//
// What goes is what report_write leaves in the file, and nothing else: lines of kinds that are on a list, without the
// numbers and addresses that could say who someone is. The file stays on the console, for whoever wants to read it.
#pragma once
#include <stdio.h>

typedef struct cJSON cJSON;

// Where they go, from the makefile (REPORT_URL). Without it the setting is not there.
#ifndef DCORD_REPORT_URL
#define DCORD_REPORT_URL ""
#endif
extern const char *report_url;
// The console, in a line: its firmware, and whether it is a PS4 Pro. The background program knows; NULL: not told.
extern void (*report_console)(char *out, size_t cap);

// One line of a log, cleaned in place. 0: it stays here. ours: the file has only lines without any text of others.
int report_line(char *line, int ours);
// Everything into `out`, from the logs under root ("/data"). seen: what each log was the last time, so that nothing goes
// twice; NULL sends them all. The number of lines from the logs.
enum { REPORT_LOGS = 12 };
int report_write(FILE *out, const char *root, unsigned long long seen[REPORT_LOGS]);

// The thread that sends. root: where the logs are; state: a file for when it was last done; files: as in app_core_start.
int report_start(const char *root, const char *state, void (*files)(int));
cJSON *report_json(void); // {available, state: "off" | "waiting" | "sending" | "sent" | "failed", at, kb, http}
