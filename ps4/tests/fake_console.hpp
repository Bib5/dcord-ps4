// SPDX-License-Identifier: AGPL-3.0-or-later
// For the tests that run the whole background program: a simulated live connection and sign-in, and
// a console with one game. The files "phone" and "game" in `root` say that they are there.
#pragma once
#include "fake_account.hpp"
#include "platform/ps5/system.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>

extern "C"
{
#include "../prx/game.h"
#include "browser_storage.h"
#include "gateway.h"
#include <sys/socket.h>
#include "remote_auth.h"
int resident_main(int argc, char **argv);

// ---- Discord: the live connection and the sign-in
static std::atomic<int> switching{0};
// Discord confirms joining 42; for a channel the account may not join it does not answer at all.
static void answer_join()
{
    voice_op4 op;
    if (!voice_take_request(&op) || std::strcmp(op.channel, "43") == 0)
        return;
    cJSON *state = cJSON_Parse(op.channel[0] ? "{\"user_id\":\"1\",\"session_id\":\"s\",\"guild_id\":\"40\",\"channel_id\":\"42\"}"
                                             : "{\"user_id\":\"1\",\"session_id\":\"s\",\"guild_id\":\"40\",\"channel_id\":null}");
    voice_on_state(state);
    cJSON_Delete(state);
    if (op.channel[0])
    {
        cJSON *server = cJSON_Parse("{\"token\":\"t\",\"endpoint\":null}"); // "to follow": the test has no voice server
        voice_on_server(server);
        cJSON_Delete(server);
    }
}
int gateway_run(const char *token)
{
    if (std::strcmp(token, "fake.token") != 0)
        return 4004;
    usleep(50000);
    fake_account();
    voice_set_self("1");
    for (; !switching; usleep(5000))
        answer_join();
    return GATEWAY_SWITCH;
}
void gateway_switch(int on) { switching = on; }
int gateway_switching(void) { return switching; }
void gateway_retry(void) {}
void gateway_watch_suspend(void) {}
void gateway_poke(void) {}
int gateway_subscribe(const char *) { return 0; }
int gateway_send(const char *) { return 0; }
void remote_auth_restart(void) {}
unsigned remote_auth_restarts(void) { return 0; }
int browser_auth_pending(void);
static std::string at(const char *file);
int remote_auth_login(char *out, std::size_t cap)
{
    status_state("login");
    // The phone approves after 1.2 s, so that the app gets to see the sign-in; only if there is a "phone".
    for (int i = 0; i < 1200; i += access(at("phone").c_str(), F_OK) == 0)
    {
        if (switching || browser_auth_pending())
            return -1;
        usleep(1000);
    }
    std::snprintf(out, cap, "fake.token");
    return 0;
}

// ---- the console: the app is open; a game runs while the file "game" exists
int game_firmware_ok(void) { return 1; }
void console_look(console_state *out)
{
    std::memset(out, 0, sizeof *out);
    out->app_present = 1;
    if (access(at("game").c_str(), F_OK) == 0)
        out->game = 1, std::strcpy(out->title, "CUSA00001");
}
std::int64_t game_last_sound(const console_state *) { return hui::sys::monotonic_us(); } // plays all the time
int game_load_plugin(const console_state *, const char *) { return 0; }
}

static char root[] = "/tmp/resident-test-XXXXXX";
static std::string at(const char *file) { return std::string(root) + "/" + file; }
static const bool typing_hook = (told_typing = [](const char *path) { if (std::strcmp(path, "/channels/30/typing") == 0) std::fclose(std::fopen(at("typing-30").c_str(), "w")); }, true);
