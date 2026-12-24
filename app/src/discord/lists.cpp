// SPDX-License-Identifier: AGPL-3.0-or-later
#include "discord/lists.hpp"

#include <algorithm>

namespace discord
{

namespace
{
constexpr std::size_t kRecent = 8;
const auto kNewest = [](const Conversation &a, const Conversation &b) { return a.time_ms > b.time_ms; };

Channel *channel_of(Snapshot &s, const std::string &guild, const std::string &id)
{
    for (Guild &g : s.guilds)
        if (guild.empty() || g.id == guild)
            for (Channel &c : g.channels)
                if (c.id == id)
                    return &c;
    return nullptr;
}
} // namespace

void list_recent(Snapshot &s)
{
    std::vector<Conversation> first, rest;
    s.unread_total = 0;
    for (Guild &g : s.guilds)
    {
        g.unread = 0;
        for (const Channel &c : g.channels)
        {
            if (c.muted)
                continue;
            g.unread += c.unread;
            if (c.unread == 0 && !(c.every && c.has_unread))
                continue;
            ++s.unread_total;
            Conversation conv;
            conv.channel_id = c.id;
            conv.guild_id = g.id;
            conv.title = c.unread > 0 ? "@you in #" + c.name : "#" + c.name;
            conv.preview = g.name;
            conv.time_ms = c.ping_ms != 0 ? c.ping_ms : c.last_ms;
            conv.unread = c.unread;
            conv.mention = c.unread > 0;
            first.push_back(std::move(conv));
        }
    }
    std::stable_sort(s.dms.begin(), s.dms.end(), kNewest);
    for (Conversation &d : s.dms)
    {
        d.preview = d.unread > 0 ? "New messages" : "Direct message";
        if (const auto known = s.messages.find(d.channel_id); known != s.messages.end() && known->second && !known->second->empty())
            if (const Message &last = known->second->back(); !preview_text(last).empty())
                d.preview = (last.author_id == s.me.id ? "You: " : "") + preview_text(last);
        const bool calls = d.unread > 0 && !d.muted;
        s.unread_total += calls ? 1 : 0;
        (calls ? first : rest).push_back(d);
    }
    // What is not read has its place for sure; then all of them by time, so that reading one moves nothing.
    std::stable_sort(first.begin(), first.end(), kNewest);
    if (first.size() > kRecent)
        first.resize(kRecent);
    for (std::size_t i = 0; i < rest.size() && first.size() < kRecent; ++i)
        first.push_back(std::move(rest[i]));
    std::stable_sort(first.begin(), first.end(), kNewest);
    s.recent = std::move(first);
}

bool note_message(Snapshot &s, const NewMessage &m)
{
    if (m.guild_id.empty())
    {
        const auto dm = std::find_if(s.dms.begin(), s.dms.end(), [&](const Conversation &c) { return c.channel_id == m.channel_id; });
        if (dm == s.dms.end())
            return false;
        dm->time_ms = std::max(dm->time_ms, m.ms);
        dm->unread = m.mine ? 0 : m.unread >= 0 ? std::max(1, m.unread) : dm->unread + 1;
    }
    else
    {
        Channel *c = channel_of(s, m.guild_id, m.channel_id);
        if (c == nullptr)
            return true; // a thread, or a channel we do not see: nothing of it is listed
        if (c->ping_ms == 0) // from here on only what calls for us moves it
            c->ping_ms = c->last_ms;
        c->last_ms = std::max(c->last_ms, m.ms);
        if (m.ping > 0)
            c->ping_ms = std::max(c->ping_ms, m.ms);
        c->has_unread = !m.mine && !c->muted;
        c->unread = m.mine ? 0 : m.unread >= 0 ? m.unread : c->unread + (m.ping >= 2 ? 1 : 0);
        c->mentioned = c->unread > 0;
    }
    list_recent(s);
    return true;
}

void note_read(Snapshot &s, const std::string &channel_id, std::int64_t ms)
{
    if (Channel *c = channel_of(s, {}, channel_id))
        c->has_unread = c->has_unread && ms < c->last_ms, c->unread = 0, c->mentioned = false;
    for (Conversation &d : s.dms)
        if (d.channel_id == channel_id)
            d.unread = 0;
    list_recent(s);
}

void list_live(Snapshot &s)
{
    s.live_rooms.clear();
    for (const Guild &g : s.guilds)
        for (const Room &r : g.rooms)
            if (r.member_count > 0)
                s.live_rooms.push_back(r);
    std::stable_sort(s.live_rooms.begin(), s.live_rooms.end(), [](const Room &a, const Room &b) { return a.member_count > b.member_count; });
}

void note_voice(Snapshot &s, const VoiceMove &m)
{
    for (auto &[channel, seats] : s.seats)
        std::erase_if(seats, [&](const VoiceSeat &seat) { return seat.user_id == m.user_id; });
    if (!m.channel_id.empty())
        s.seats[m.channel_id].push_back({m.user_id, m.muted, m.deafened, false, m.streaming});
    std::string place;
    bool changed = false;
    for (Guild &g : s.guilds)
        for (Room &r : g.rooms)
        {
            const bool left = std::erase(r.member_ids, m.user_id) > 0, here = r.id == m.channel_id;
            if (here)
                r.member_ids.push_back(m.user_id), place = r.name;
            r.member_count = static_cast<int>(r.member_ids.size());
            changed |= left || here;
        }
    if (changed)
        list_live(s);
    for (User &u : s.friends)
        if (u.id == m.user_id && u.is_friend)
            u.voice_room = place;
}

void note_presence(Snapshot &s, const std::string &user_id, Presence presence, const std::string &activity)
{
    for (User &u : s.friends)
        if (u.id == user_id && u.is_friend)
        {
            s.friends_online += (presence != Presence::offline) - (u.presence != Presence::offline);
            u.presence = presence;
            u.activity = activity.empty() ? activity : "Playing " + activity;
        }
}

void note_person(Snapshot &s, const User &u)
{
    const auto known = std::find_if(s.friends.begin(), s.friends.end(), [&](const User &f) { return f.id == u.id; });
    if (known != s.friends.end())
        known->name = u.name, known->avatar_url = u.avatar_url;
    else if (u.id != s.me.id && !u.id.empty())
        s.friends.push_back(u); // not a friend: Home skips them, lookups find them
}

std::vector<std::string> typing_in(const Snapshot &s, const std::string &channel_id, std::int64_t steady_ms)
{
    std::vector<std::string> names;
    if (const auto at = s.typing.find(channel_id); at != s.typing.end())
        for (const Typing &t : at->second)
            if (t.until_ms > steady_ms)
                names.push_back(t.name);
    return names;
}

} // namespace discord
