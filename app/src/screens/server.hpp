// ps5-discord - A server's own page: its banner, voice rooms and text channels.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "core/tween.hpp"
#include "screens/draw.hpp"
#include "screens/people.hpp"

namespace screens
{

class Server
{
  public:
    Server(const Ink &ink, Members &members) : ink_(ink), members_(members) {}

    void open(const std::string &guild_id);
    const std::string &guild() const
    {
        return guild_id_;
    }
    // Returns false when the screen asks to be left (Circle).
    bool update(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                std::vector<discord::Request> &requests);
    void draw(const discord::Snapshot &snapshot, DrawList &list) const;
    // The text channel under the focus; empty on a voice room.
    std::string focused(const discord::Snapshot &snapshot) const;
    // The channel Cross picked during the last update, once.
    std::optional<std::string> take_open()
    {
        std::optional<std::string> out = std::move(open_);
        open_.reset();
        return out;
    }
    // Someone picked in the list of members, once: their profile opens.
    std::optional<discord::User> take_person()
    {
        std::optional<discord::User> out = std::move(person_);
        person_.reset();
        return out;
    }
    // The voice room Cross picked during the last update, once (the app joins it).
    std::optional<std::string> take_room()
    {
        std::optional<std::string> out = std::move(room_);
        room_.reset();
        return out;
    }

  private:
    enum Zone : int
    {
        kRooms,
        kChannels,
        kZones,
    };
    const discord::Guild *find(const discord::Snapshot &snapshot) const;
    // Text channels by latest activity: where people are talking comes first.
    std::vector<const discord::Channel *> channels(const discord::Guild &guild) const;
    // Voice rooms with people in them first.
    std::vector<const discord::Room *> rooms(const discord::Guild &guild) const;
    int count(const discord::Guild &guild, int zone) const;
    Rect item_rect(int zone, int index) const; // on screen, scroll applied

    const Ink &ink_;
    Members &members_; // the column at the right (PS4)
    bool in_members_ = false;
    std::optional<discord::User> person_;
    std::string guild_id_;
    int zone_ = kChannels;
    std::array<int, kZones> index_{};
    std::array<hui::tween::Spring, kZones> scroll_{};
    std::optional<std::string> open_;
    std::optional<std::string> room_;
};

} // namespace screens
