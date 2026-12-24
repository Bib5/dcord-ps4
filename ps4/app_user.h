// SPDX-License-Identifier: AGPL-3.0-or-later
// The session belongs to the app, which runs as user 1. Programs sent through the PayLoader
// start as root, but without the right to bypass another user's permissions, so they work
// with it as user 1 too. The permissions stay 0700 and 0600.
#pragma once

// Hands the folder (and the session in it, if any) to the app and goes on as its user.
// Call it after the log is open and before other threads start. 0 on success.
int app_user_enter(const char *dir, const char *session);
