// SPDX-License-Identifier: AGPL-3.0-or-later
// A big account: READY as Discord sends it (compressed, many servers, most of it unused), through
// zstream.c, cJSON and chat.c. The background program lives in a system process with little memory,
// so this measures the peak, and checks that trimming changes nothing in what the app gets.
extern "C"
{
#include "chat.h"
#include "heap.h"
#include "log.h"
#include "zstream.h"
#include <cJSON.h>
}
#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

extern "C"
{
extern int zstream_trims; // 0 = keep everything (only for this test)
void log_printf(const char *, ...) {}
void gateway_poke(void) {}
int notify_quiet_now(void) { return 0; }
int prefs_get(const char *) { return 1; }
std::int64_t tls_now_ms(void) { return 0; }
}

static std::mt19937 rng(7);
static int pick(int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); }
static std::string id(int kind, int n) { return "11" + std::to_string(10000000000000000LL + kind * 100000000LL + n); }
static std::string q(const std::string &s) { return "\"" + s + "\""; }
static std::string words(int n)
{
    static const char *const some[] = {"general", "voice", "caf\\u00e9", "news \\\"now\\\"", "a,b:c", "{x}", "[y]", "back\\\\slash", "talk", "\\ud83c\\udfae"};
    std::string s;
    for (int i = 0; i < n; ++i)
        s += (i ? " " : "") + std::string(some[pick(10)]);
    return s;
}
template <class F> static std::string list(int n, F one)
{
    std::string s = "[";
    for (int i = 0; i < n; ++i)
        s += std::string(i ? "," : "") + one(i);
    return s + "]";
}
static std::string junk(int n) // what Discord adds and Dcord never reads
{
    return "{\"a\":[1,2.5,-3e4,true,false,null,{\"b\":\"" + words(n) + "\"}],\"c\":{}, \"d\" : [ ] }";
}
static std::string user(int n)
{
    return "{\"username\":\"user" + std::to_string(n) + "\",\"public_flags\":0,\"id\":" + q(id(1, n)) + ",\"global_name\":" + q(words(2)) +
           ",\"discriminator\":\"0\",\"clan\":{\"tag\":\"ABCD\",\"badge\":\"" + std::string(32, 'b') + "\"},\"avatar_decoration_data\":" + junk(1) + ",\"avatar\":\"" + std::string(32, 'a') + "\"}";
}

static std::string guild(int g, int channels, int roles)
{
    const std::string gid = id(2, g);
    std::string s = "{\"version\":17,\"threads\":" + list(8, [](int) { return junk(6); }) + ",\"stickers\":" +
                    list(10, [&](int i) { return "{\"type\":2,\"tags\":\"x\",\"name\":" + q(words(1)) + ",\"id\":" + q(id(3, g * 100 + i)) + ",\"format_type\":1,\"description\":" + q(words(8)) + ",\"available\":true}"; }) +
                    ",\"stage_instances\":[],\"roles\":" +
                    list(roles, [&](int i) { return "{\"unicode_emoji\":null,\"tags\":{},\"position\":" + std::to_string(i) + ",\"permissions\":\"" + std::to_string(i ? 104324161 : 3214336) + "\",\"name\":" + q(words(2)) + ",\"mentionable\":false,\"managed\":false,\"id\":" + q(i ? id(4, g * 1000 + i) : gid) + ",\"icon\":null,\"hoist\":true,\"flags\":0,\"colors\":" + junk(1) + ",\"color\":" + std::to_string(i * 77) + "}"; }) +
                    ",\"properties\":{\"verification_level\":3,\"features\":" + list(30, [](int) { return q("COMMUNITY_FEATURE"); }) + ",\"description\":" + q(words(12)) + ",\"name\":" + q(words(2)) + ",\"icon\":\"" + std::string(32, 'i') + "\",\"banner\":null,\"splash\":null,\"owner_id\":" + q(id(1, 5)) + ",\"premium_tier\":2,\"default_message_notifications\":1,\"id\":" + q(gid) + "}" +
                    ",\"premium_subscription_count\":14,\"member_count\":" + std::to_string(100 + g) + ",\"large\":true,\"lazy\":true,\"joined_at\":\"2020-01-01T00:00:00Z\",\"id\":" + q(gid) + ",\"guild_scheduled_events\":" + list(3, [](int) { return junk(10); }) +
                    ",\"emojis\":" + list(50, [&](int i) { return "{\"roles\":[],\"require_colons\":true,\"name\":\"emoji" + std::to_string(i) + "\",\"managed\":false,\"id\":" + q(id(5, g * 100 + i)) + ",\"available\":true,\"animated\":false}"; }) + ",\"data_mode\":\"full\",\"channels\":" +
                    list(channels, [&](int i) {
                        return "{\"version\":1,\"type\":" + std::to_string(i % 12 == 0 ? 4 : i % 5 == 4 ? 2 : 0) + ",\"topic\":" + (i % 3 ? "null" : q(words(12))) + ",\"rate_limit_per_user\":0,\"position\":" + std::to_string(i) + ",\"permission_overwrites\":" +
                               list(1 + pick(9), [&](int k) { return "{\"type\":0,\"id\":" + q(k ? id(4, g * 1000 + 1 + pick(roles)) : gid) + ",\"deny\":\"" + (k ? "0" : i % 4 == 3 ? "1024" : "0") + "\",\"allow\":\"" + (k ? "1024" : "0") + "\"}"; }) +
                               ",\"parent_id\":" + (i % 12 ? q(id(6, g * 1000 + i / 12 * 12)) : "null") + ",\"name\":" + q(words(2)) + ",\"last_pin_timestamp\":\"2026-01-01T00:00:00+00:00\",\"last_message_id\":" + q(id(7, g * 1000 + i)) + ",\"icon_emoji\":" + junk(1) + ",\"id\":" + q(id(6, g * 1000 + i)) + ",\"flags\":0" + (i % 5 == 4 ? ",\"user_limit\":5,\"bitrate\":64000" : "") + "}";
                    }) +
                    ",\"application_command_counts\":{\"1\":4,\"2\":0},\"activity_instances\":[]}";
    return s;
}

static std::string ready(int guilds, int channels, int roles, int users, int reads)
{
    return "{\"t\":\"READY\",\"s\":1,\"op\":0,\"d\":{\"v\":9,\"users\":" + list(users, [](int i) { return user(i + 2); }) + ",\"user_settings_proto\":\"" + std::string(60000, 'A') + "\",\"user_guild_settings\":{\"version\":9,\"partial\":false,\"entries\":" +
           list(guilds, [](int g) { return "{\"version\":3,\"suppress_roles\":false,\"suppress_everyone\":true,\"notify_highlights\":0,\"muted\":" + std::string(g % 2 ? "true" : "false") + ",\"mute_scheduled_events\":false,\"mute_config\":null,\"mobile_push\":true,\"message_notifications\":1,\"hide_muted_channels\":false,\"guild_id\":" + q(id(2, g)) + ",\"flags\":0,\"channel_overrides\":" + list(3, [&](int c) { return "{\"muted\":true,\"mute_config\":{\"selected_time_window\":-1,\"end_time\":null},\"message_notifications\":3,\"flags\":0,\"collapsed\":false,\"channel_id\":" + q(id(6, g * 1000 + c)) + "}"; }) + "}"; }) +
           "},\"user\":{\"verified\":true,\"username\":\"me\",\"premium_type\":2,\"phone\":null,\"mfa_enabled\":true,\"id\":" + q(id(1, 1)) + ",\"global_name\":\"Me\",\"flags\":0,\"email\":\"me@example.com\",\"bio\":" + q(words(20)) + ",\"avatar\":null}" +
           ",\"tutorial\":null,\"sessions\":" + list(3, [](int) { return junk(3); }) + ",\"session_type\":\"normal\",\"session_id\":\"0123456789abcdef\",\"resume_gateway_url\":\"wss://gateway.example\",\"relationships\":" +
           list(users / 4, [](int i) { return "{\"user_ignored\":false,\"type\":" + std::to_string(1 + i % 4) + ",\"since\":\"2020-01-01T00:00:00Z\",\"nickname\":null,\"is_spam_request\":false,\"id\":" + q(id(1, i + 2)) + "}"; }) +
           ",\"read_state\":{\"version\":5,\"partial\":false,\"entries\":" + list(reads, [](int i) { return "{\"mention_count\":" + std::to_string(i % 50 ? 0 : 3) + ",\"last_viewed\":3300,\"last_pin_timestamp\":\"1970-01-01T00:00:00+00:00\",\"last_message_id\":" + q(id(7, i)) + ",\"id\":" + q(id(6, i)) + ",\"flags\":1}"; }) +
           "},\"private_channels\":" + list(users / 5, [](int i) { return "{\"type\":1,\"safety_warnings\":[],\"recipient_ids\":[" + q(id(1, i + 2)) + "],\"last_message_id\":" + q(id(7, 900000 + i)) + ",\"is_spam\":false,\"id\":" + q(id(8, i)) + ",\"flags\":0}"; }) +
           ",\"merged_members\":" + list(guilds, [&](int g) { return "[{\"user_id\":" + q(id(1, 1)) + ",\"roles\":[" + q(id(4, g * 1000 + 1)) + "," + q(id(4, g * 1000 + 2)) + "],\"premium_since\":null,\"pending\":false,\"nick\":null,\"mute\":false,\"joined_at\":\"2020-01-01T00:00:00Z\",\"flags\":0,\"deaf\":false,\"avatar\":null}]"; }) +
           ",\"guilds\":" + list(guilds, [&](int g) { return g == 1 ? "{\"unavailable\":true,\"id\":" + q(id(2, g)) + "}" : guild(g, channels, roles); }) +
           ",\"guild_join_requests\":[],\"guild_experiments\":" + list(300, [](int) { return "[1,null,0,[[[[1,[{\"s\":0,\"e\":5000}]]],[]]],[],[],0,0]"; }) + ",\"experiments\":" + list(3000, [](int i) { return "[" + std::to_string(i * 1234567) + ",0,1,-1,0]"; }) +
           ",\"country_code\":\"XX\",\"consents\":{\"personalization\":{\"consented\":false}},\"connected_accounts\":" + list(6, [](int) { return junk(4); }) + ",\"auth_session_id_hash\":\"x\",\"api_code_version\":1,\"analytics_token\":\"" + std::string(90, 't') + "\"}}";
}
static std::string supplemental(int guilds, int users)
{
    return "{\"t\":\"READY_SUPPLEMENTAL\",\"s\":2,\"op\":0,\"d\":{\"merged_presences\":{\"guilds\":" + list(guilds, [](int) { return list(20, [](int) { return junk(5); }); }) + ",\"friends\":" +
           list(users / 4, [](int i) { return "{\"user_id\":" + q(id(1, i + 2)) + ",\"status\":\"online\",\"client_status\":{\"desktop\":\"online\"},\"activities\":[{\"type\":4,\"state\":\"hi\",\"name\":\"Custom Status\",\"id\":\"custom\"},{\"type\":0,\"timestamps\":{\"start\":1},\"name\":" + q(words(1)) + ",\"assets\":" + junk(2) + "}]}"; }) +
           "},\"merged_members\":" + list(guilds, [](int) { return junk(8); }) + ",\"lazy_private_channels\":[],\"guilds\":" +
           list(guilds, [](int g) { return "{\"voice_states\":" + list(g % 3, [&](int i) { return "{\"user_id\":" + q(id(1, 30 + i)) + ",\"suppress\":false,\"session_id\":\"s\",\"self_video\":false,\"self_stream\":true,\"self_mute\":false,\"self_deaf\":false,\"mute\":false,\"deaf\":false,\"channel_id\":" + q(id(6, g * 1000 + 4)) + "}"; }) + ",\"id\":" + q(id(2, g)) + ",\"embedded_activities\":[]}"; }) + ",\"disclose\":[]}}";
}

static std::vector<unsigned char> packed(z_stream &z, const std::string &text)
{
    std::vector<unsigned char> out(text.size() / 2 + 100000);
    z.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(text.data())), z.avail_in = static_cast<uInt>(text.size());
    z.next_out = out.data(), z.avail_out = static_cast<uInt>(out.size());
    assert(deflate(&z, Z_SYNC_FLUSH) == Z_OK && z.avail_in == 0 && z.avail_out > 0);
    out.resize(out.size() - z.avail_out);
    return out;
}

// In a child: what the app would get, into a file; the peak on the way.
static void run(int trims, const std::vector<std::vector<unsigned char>> &messages, const char *file, int to)
{
    zstream_trims = trims;
    const auto from = std::chrono::steady_clock::now();
    zstream z;
    assert(zstream_init(&z) == 0);
    long kept = 0;
    for (const auto &m : messages)
    {
        assert(zstream_feed(&z, m.data(), m.size() / 2) == 0); // split, as on the network
        assert(zstream_feed(&z, m.data() + m.size() / 2, m.size() - m.size() / 2) == 1);
        kept += static_cast<long>(z.out_len);
        cJSON *j = cJSON_Parse(z.out);
        if (!j)
            _exit(3);
        zstream_drop(&z);
        chat_dispatch(cJSON_GetStringValue(cJSON_GetObjectItem(j, "t")), cJSON_GetObjectItem(j, "d"));
        cJSON_Delete(j);
    }
    zstream_free(&z);
    const heap_state heap = heap_look(); // as on the console: with ps4/prx/heap.c
    const long report[4] = {static_cast<long>(heap.most), static_cast<long>(heap.held), kept,
                            static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count())};
    char *tree = chat_tree_json();
    FILE *f = std::fopen(file, "w");
    std::fputs(tree, f);
    std::fclose(f);
    _exit(write(to, report, sizeof report) == sizeof report ? 0 : 4);
}
static std::string slurp(const char *file)
{
    std::string s;
    FILE *f = std::fopen(file, "r");
    char part[65536];
    for (size_t n; f && (n = std::fread(part, 1, sizeof part, f)) > 0;)
        s.append(part, n);
    if (f)
        std::fclose(f);
    const size_t at = s.find("\"version\":"); // the time of this run
    return at == std::string::npos ? s : s.erase(at, s.find_first_of(",}", at) - at);
}

int main()
{
    char dir[] = "/tmp/dcord-big-XXXXXX";
    assert(mkdtemp(dir));
    bool ok = true;
    const struct { const char *name; int guilds, channels, roles, users, reads; } accounts[] = {
        {"small", 3, 20, 5, 20, 50}, {"usual", 60, 80, 30, 1500, 4000}, {"huge", 180, 150, 60, 4000, 9000}};
    for (const auto &a : accounts)
    {
        const std::string first = ready(a.guilds, a.channels, a.roles, a.users, a.reads), second = supplemental(a.guilds, a.users);
        z_stream z = {};
        assert(deflateInit(&z, 6) == Z_OK);
        std::vector<std::vector<unsigned char>> messages{packed(z, first), packed(z, second)};
        deflateEnd(&z);
        std::string got[2];
        long report[2][4] = {};
        for (int trims = 0; trims < 2; ++trims)
        {
            int fds[2], status;
            assert(pipe(fds) == 0);
            const std::string file = std::string(dir) + "/" + std::to_string(trims);
            const pid_t child = fork();
            if (child == 0)
                run(trims, messages, file.c_str(), fds[1]);
            waitpid(child, &status, 0);
            close(fds[1]);
            assert(WIFEXITED(status) && WEXITSTATUS(status) == 0 && read(fds[0], report[trims], sizeof report[trims]) == sizeof report[trims]);
            close(fds[0]);
            got[trims] = slurp(file.c_str());
            unlink(file.c_str());
        }
        const double mb = 1 << 20;
        std::printf("%-6s %3d servers: %6.2f MB of text; whole: peak %6.1f MB, %4ld ms; trimmed: %5.2f MB of text, peak %5.1f MB, stays %5.1f MB, %4ld ms; the app's %.2f MB %s\n",
                    a.name, a.guilds, static_cast<double>(first.size() + second.size()) / mb, static_cast<double>(report[0][0]) / mb, report[0][3],
                    static_cast<double>(report[1][2]) / mb, static_cast<double>(report[1][0]) / mb, static_cast<double>(report[1][1]) / mb, report[1][3],
                    static_cast<double>(got[1].size()) / mb, got[0] == got[1] ? "the same" : "DIFFERENT");
        ok = ok && !got[0].empty() && got[0] == got[1];
    }
    rmdir(dir);
    std::puts(ok ? "big_account_test: ok" : "big_account_test: FAIL");
    return ok ? 0 : 1;
}
