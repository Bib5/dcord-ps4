// SPDX-License-Identifier: AGPL-3.0-or-later
// The sign-in with e-mail or phone and password, next to the QR code. The password goes only to
// Discord: it is not written to files or to the log. The answers are JSON for the app (free them):
//   {"result":"ok"}, {"result":"code","totp":…,"sms":…,"backup":…},
//   {"result":"captcha"|"refused","message":…}
#pragma once
#include <stddef.h>

char *login_password(const char *login, const char *password);
char *login_code(const char *kind, const char *code); // kind: totp, sms or backup
char *login_sms(void);                                // asks for the code by SMS
int login_waiting(void);                              // a token is waiting for the session's thread
int login_take(char *token, size_t cap);              // 1 if there was one; it leaves here
