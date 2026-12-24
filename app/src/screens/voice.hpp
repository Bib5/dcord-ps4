// ps5-discord - The voice room (a server room or a DM call) and the incoming call.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "discord/request.hpp"
#include "screens/draw.hpp"

namespace discord
{
struct AudioDeviceChoice;
}

namespace screens
{

// A voice room: who is in it, how the connection is, and the controls: Mute, Deafen,
// Audio, Go Live and Leave; on PS4, Watch in place of Audio and Go Live.
class VoiceRoom
{
  public:
    explicit VoiceRoom(const Ink &ink) : ink_(ink) {}

    // The room to show: a server room or DM call, joined or being joined.
    void open(const std::string &channel_id);
    const std::string &channel() const
    {
        return channel_;
    }
    // Returns false when the screen is left (Circle, or Leave).
    bool update(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt,
                hui::ui::Feedback &feedback, std::vector<discord::Request> &requests);
    void draw(const discord::Snapshot &snapshot, DrawList &list) const;
    // The sheets that are up, a bit each: one that closes fades away.
    unsigned sheets() const
    {
        return (need_pair_ ? 1u : 0u) | (need_replug_ ? 2u : 0u) | (audio_open_ ? 4u : 0u) | (watching_.empty() ? 0u : 8u);
    }
    // Someone's face picked with Cross, and where it is, once.
    std::optional<std::pair<discord::User, Rect>> take_person()
    {
        return std::exchange(person_, std::nullopt);
    }
    void watch(const std::string &user_id);
    // The room is not on screen any more: the stream being watched stops.
    void stop_watching();
    // The user asked to open Settings (to pair Go Live); reading clears it.
    bool take_settings()
    {
        const bool v = open_settings_;
        open_settings_ = false;
        return v;
    }

  private:
    void draw_stream(const discord::Snapshot &snapshot, DrawList &list) const;

    const Ink &ink_;
    std::string channel_;
    std::string watching_;       // whose screen share fills the screen; "" for the room itself
    float watch_controls_ = 0.0f; // seconds the name and the hints stay over the picture
    int focus_ = 0; // index into the controls
    int face_ = -1; // ... or into the people above them
    std::optional<std::pair<discord::User, Rect>> person_;
    bool need_pair_ = false;     // the note: Go Live is not paired yet
    bool need_replug_ = false;   // the question: the controller should be replugged first
    bool open_settings_ = false;
    bool audio_open_ = false, audio_list_ = false;
    bool relay_prompt_ = false, relay_input_ = false, relay_wait_ = false, relay_pending_ = false;
    std::uint64_t relay_seen_ = 0, relay_reply_ = 0;
    float relay_notice_ = 0.0f, relay_wait_left_ = 0.0f;
    struct AudioFocus
    {
        int choice = -1;
        int vid = 0;
        int pid = 0;
        std::string bt_name;
    };
    int find_audio_focus(const std::vector<discord::AudioDeviceChoice> &devices) const;
    void set_audio_focus(const discord::AudioDeviceChoice &device);
    int audio_row_ = 0, audio_at_ = 0;
    AudioFocus audio_focus_;
};

// The incoming call over whatever is on screen: the caller, Cross to answer, Circle to decline.
void draw_incoming(DrawList &list, const Ink &ink, const discord::Snapshot &snapshot, const discord::Call &call);

// The name of a room or DM call, for titles.
std::string room_title(const discord::Snapshot &snapshot, const std::string &channel_id);

} // namespace screens
