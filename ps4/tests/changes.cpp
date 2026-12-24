// SPDX-License-Identifier: AGPL-3.0-or-later
// Thousands of random events through the real core. The app changes its lists as each event says; the same
// account, read again as a whole, must look the same. And the core must not ask for such a reading.
#include "discord/client.hpp"
#include "discord/lists.hpp"

#include "fake_account.hpp"

#include <cJSON.h>

#include <algorithm>
#include <map>
#include <random>
#include <sstream>

using namespace discord;

static void event(const std::string &type, const std::string &json)
{
    cJSON *d = cJSON_Parse(json.c_str());
    if (d == nullptr)
        std::printf("not JSON: %s\n", json.c_str()), std::exit(1);
    chat_dispatch(type.c_str(), d);
    cJSON_Delete(d);
}

// Everything the screens take from the lists, as text. known: people of whom only their name matters.
static std::string said(const Snapshot &s, std::map<std::string, std::string> *known)
{
    std::ostringstream o;
    for (const Guild &g : s.guilds)
    {
        o << "server " << g.id << " unread " << g.unread << "\n";
        for (const Channel &c : g.channels)
            o << "  #" << c.id << " last " << c.last_ms << " unread " << c.has_unread << " " << c.unread << " " << c.mentioned << "\n";
        for (const Room &r : g.rooms)
        {
            o << "  room " << r.id << " " << r.member_count << ":";
            for (const std::string &id : r.member_ids)
                o << " " << id;
            o << "\n";
        }
    }
    for (const Room &r : s.live_rooms)
        o << "live " << r.id << " " << r.member_count << " " << r.member_ids.front() << "\n";
    for (const auto &[channel, seats] : s.seats)
        for (const VoiceSeat &v : seats)
            o << "seat " << channel << " " << v.user_id << " " << v.muted << v.deafened << v.streaming << "\n";
    o << "online " << s.friends_online << "\n";
    for (const User &u : s.friends)
        if (u.is_friend)
            o << "friend " << u.id << " " << u.name << " " << u.avatar_url << " " << static_cast<int>(u.presence) << " [" << u.activity << "] in [" << u.voice_room << "]\n";
        else if (known != nullptr)
            (*known)[u.id] = u.name + " " + u.avatar_url;
    for (const Conversation &c : s.dms)
        o << "dm " << c.channel_id << " " << c.time_ms << " " << c.unread << "\n";
    return o.str();
}

static std::string tree()
{
    char *const t = chat_tree_json();
    const std::string out = t;
    std::free(t);
    return out;
}

int main()
{
    std::string users, friends, dms, guilds;
    for (int i = 2; i < 40; ++i)
        users += std::string(i > 2 ? "," : "") + "{\"id\":\"" + std::to_string(i) + "\",\"username\":\"user" + std::to_string(i) + "\"}";
    for (int i = 2; i < 14; ++i)
        friends += std::string(i > 2 ? "," : "") + "{\"id\":\"" + std::to_string(i) + "\",\"type\":1}";
    for (int i = 0; i < 6; ++i)
        dms += std::string(i ? "," : "") + "{\"id\":\"" + std::to_string(300 + i) + "\",\"type\":1,\"recipient_ids\":[\"" + std::to_string(2 + 3 * i) + "\"],\"last_message_id\":\"" + std::to_string(1190000000000000000 + i) + "\"}";
    for (int g = 1; g <= 5; ++g)
    {
        const std::string id = std::to_string(1000 * g);
        std::string channels;
        for (int c = 1; c <= 8; ++c)
            channels += std::string(c > 1 ? "," : "") + "{\"id\":\"" + std::to_string(1000 * g + c) + "\",\"type\":" + (c % 2 ? "0" : "2") + ",\"name\":\"c" + std::to_string(c) + "\",\"last_message_id\":\"1190000000000000000\"}";
        guilds += std::string(g > 1 ? "," : "") + "{\"id\":\"" + id + "\",\"properties\":{\"name\":\"S" + id + "\",\"owner_id\":\"1\"},\"roles\":[],\"channels\":[" + channels + "]}";
    }
    chat_set_token("fake.token");
    event("READY", "{\"user\":{\"id\":\"1\",\"username\":\"me\"},\"users\":[" + users + "],\"relationships\":[" + friends + "],\"private_channels\":[" + dms + "],\"guilds\":[" + guilds + "]}");
    Snapshot s;
    read_account(s, tree());
    std::mt19937 dice(7);
    const auto roll = [&](int n) { return static_cast<int>(dice() % static_cast<unsigned>(n)); };
    const auto one_of = [&](std::initializer_list<const char *> all) { return std::string(all.begin()[roll(static_cast<int>(all.size()))]); };
    long next = 0;
    {
        cJSON *const t = cJSON_Parse(tree().c_str());
        next = static_cast<long>(cJSON_GetObjectItem(t, "next")->valuedouble);
        cJSON_Delete(t);
    }
    std::free(chat_changes_json(next, -1, 0)); // the app listens
    const long version = chat_tree_version();
    std::map<std::string, int> did;
    long id = 1190000000000100000;
    for (int step = 0; step < 6000; ++step)
    {
        const std::string who = std::to_string(1 + roll(60)), guild = std::to_string(1000 * (1 + roll(5))), room = std::to_string(std::stoi(guild) + 2 * (1 + roll(4)));
        std::string type;
        switch (roll(6))
        {
        case 0:
        case 1:
            type = "VOICE_STATE_UPDATE";
            event(type, "{\"user_id\":\"" + who + "\",\"guild_id\":\"" + guild + "\",\"channel_id\":" + (roll(3) == 0 ? "null" : "\"" + room + "\"") + ",\"self_mute\":" + one_of({"true", "false"}) + ",\"self_deaf\":" + one_of({"true", "false"}) +
                            (roll(4) == 0 ? ",\"self_stream\":true" : "") + (roll(2) == 0 ? ",\"member\":{\"user\":{\"id\":\"" + who + "\",\"username\":\"name" + std::to_string(roll(3)) + "-" + who + "\"}}" : "") + "}");
            break;
        case 2:
            type = "PRESENCE_UPDATE";
            event(type, "{\"user\":{\"id\":\"" + who + "\"},\"status\":\"" + one_of({"online", "idle", "dnd", "offline"}) + "\",\"activities\":[" + (roll(2) ? "{\"type\":0,\"name\":\"Game " + std::to_string(roll(3)) + "\"}" : "") + "]}");
            break;
        case 3:
            type = "GUILD_MEMBERS_CHUNK";
            event(type, "{\"guild_id\":\"" + guild + "\",\"members\":[{\"user\":{\"id\":\"" + who + "\",\"username\":\"chunk-" + who + "\",\"avatar\":\"a" + std::to_string(roll(3)) + "\"}}]}");
            break;
        case 4:
        {
            type = "MESSAGE_CREATE";
            const bool dm = roll(3) == 0;
            const int author = dm ? 2 + 3 * roll(6) : 1 + roll(30);
            const std::string in = dm ? "\"channel_id\":\"" + std::to_string(300 + (author - 2) / 3) + "\"" : "\"guild_id\":\"" + guild + "\",\"channel_id\":\"" + std::to_string(std::stoi(guild) + 1 + 2 * roll(4)) + "\"";
            event(type, "{\"id\":\"" + std::to_string(id += 1 << 22) + "\"," + in + ",\"type\":0,\"content\":\"hello\",\"author\":{\"id\":\"" + std::to_string(roll(8) == 0 ? 1 : author) + "\",\"username\":\"x\"}" +
                            (roll(4) == 0 ? ",\"mentions\":[{\"id\":\"1\"}]" : "") + "}");
            break;
        }
        default:
            type = "MESSAGE_ACK";
            event(type, "{\"channel_id\":\"" + (roll(3) == 0 ? std::to_string(300 + roll(6)) : std::to_string(std::stoi(guild) + 1 + 2 * roll(4))) + "\",\"message_id\":\"" + std::to_string(id) + "\"}");
        }
        ++did[type];
        char *const changes = chat_changes_json(next, -1, 0);
        cJSON *const all = cJSON_Parse(changes), *e;
        next = static_cast<long>(cJSON_GetObjectItem(all, "next")->valuedouble);
        cJSON_ArrayForEach(e, cJSON_GetObjectItem(all, "events"))
        {
            char *const text = cJSON_PrintUnformatted(e);
            read_change(s, text);
            std::free(text);
        }
        cJSON_Delete(all);
        std::free(changes);
        Snapshot whole;
        read_account(whole, tree());
        std::map<std::string, std::string> here, there;
        const std::string got = said(s, &here), want = said(whole, &there);
        const bool names = std::all_of(there.begin(), there.end(), [&](const auto &p) { const auto at = here.find(p.first); return at != here.end() && at->second == p.second; });
        if (got != want || !names || chat_tree_version() != version)
        {
            std::printf("FAIL step %d, %s: %s\n", step, type.c_str(), got != want ? "the lists differ" : !names ? "a name differs" : "the core asks for everything to be read");
            std::istringstream a(got), b(want);
            for (std::string x, y; !std::getline(a, x).fail() + !std::getline(b, y).fail() > 0; x.clear(), y.clear())
                if (x != y)
                    std::printf("  here  %s\n  whole %s\n", x.c_str(), y.c_str());
            return 1;
        }
    }
    for (const auto &[type, n] : did)
        std::printf("     %5d %s\n", n, type.c_str());
    std::printf("OK   after each of 6000 events the lists are those of the account read again\n");

    // What the lists cannot take from an event still asks for everything.
    event("CHANNEL_UPDATE", "{\"id\":\"1001\",\"guild_id\":\"1000\",\"type\":0,\"name\":\"renamed\"}");
    const bool asks = chat_tree_version() == version + 1;
    std::printf("%s a renamed channel asks for the account\n", asks ? "OK  " : "FAIL");
    return asks ? 0 : 1;
}
