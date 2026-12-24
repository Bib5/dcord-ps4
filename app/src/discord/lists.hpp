// What is not read, and which conversations come first.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Kept up to date with each message, where it lands: the rest of the lists stays as it is, and the
// whole account is not asked for again.

#pragma once

#include "discord/model.hpp"

namespace discord
{

// Snapshot::recent, dms and the counts, from the channels and conversations. A channel is recent only
// when it called for us, by a mention or because every message in it counts, and never when it is muted.
void list_recent(Snapshot &s);

struct NewMessage
{
    std::string guild_id, channel_id;
    std::int64_t ms = 0;
    bool mine = false;
    int ping = 0;    // as Discord counts it: -1 muted, 0 only not read, 1 and up it calls for us
    int unread = -1; // how many mentions wait there now; -1 not said
};
// False: a conversation that the lists do not know yet.
bool note_message(Snapshot &s, const NewMessage &m);
// Read, here or on another device, up to a message of that time.
void note_read(Snapshot &s, const std::string &channel_id, std::int64_t ms);

// Someone joins a voice channel, moves, mutes, or leaves (no channel).
struct VoiceMove
{
    std::string user_id, channel_id;
    bool muted = false, deafened = false, streaming = false;
};
void note_voice(Snapshot &s, const VoiceMove &m);
// A friend comes, goes, or plays something else.
void note_presence(Snapshot &s, const std::string &user_id, Presence presence, const std::string &activity);
// The name and the face of someone, new to us or not.
void note_person(Snapshot &s, const User &u);
// Snapshot::live_rooms: the servers' voice channels that have someone in them, the fullest first.
void list_live(Snapshot &s);

// Who writes in a channel now (steady clock, ms), without those whose ten seconds are over.
std::vector<std::string> typing_in(const Snapshot &s, const std::string &channel_id, std::int64_t steady_ms);

} // namespace discord
