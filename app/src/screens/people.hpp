// ps5-discord - A server's members, anyone's profile, and what can be done about them.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "core/input.hpp"
#include "discord/request.hpp"
#include "screens/draw.hpp"
#include "ui/feedback.hpp"

namespace screens
{

// The list at the right of a server or a channel, in Discord's groups.
class Members
{
  public:
    explicit Members(const Ink &ink) : ink_(ink) {}

    // Asks for the list of a channel, and keeps it coming until close().
    void open(const std::string &guild_id, const std::string &channel_id, std::vector<discord::Request> &requests);
    void close(std::vector<discord::Request> &requests);
    const std::string &channel() const
    {
        return channel_id_;
    }
    // Up and Down walk it. Someone picked with Cross comes back.
    std::optional<discord::User> update(const discord::Snapshot &snapshot, const hui::InputFrame &input, hui::ui::Feedback &feedback,
                                        std::vector<discord::Request> &requests);
    void draw(const discord::Snapshot &snapshot, DrawList &list, const Rect &area, bool focused) const;

  private:
    const discord::MemberList *rows(const discord::Snapshot &s) const; // null while the first ones are on their way

    const Ink &ink_;
    std::string guild_id_, channel_id_;
    int focus_ = 0;
    int asked_ = 0; // the row the core knows we look at
    mutable float scroll_ = 0.0f, view_ = 700.0f; // view_: as tall as it was last drawn
};

// The card over the screen: banner, picture, who they are, roles, what we share.
class ProfileCard
{
  public:
    enum class Ask
    {
        message,
        call,
        more, // the PersonMenu, over the card
    };
    explicit ProfileCard(const Ink &ink) : ink_(ink) {}

    // known: what the screen has of them already, shown until the profile comes.
    void open(const discord::User &known, const std::string &guild_id, std::vector<discord::Request> &requests);
    bool active() const
    {
        return !user_.id.empty();
    }
    void close()
    {
        user_ = {};
    }
    // What was asked for, about user(); the card closes itself then, and on Circle.
    std::optional<Ask> update(const discord::Snapshot &snapshot, const hui::InputFrame &input, hui::ui::Feedback &feedback);
    const std::string &user() const
    {
        return last_;
    }
    void draw(const discord::Snapshot &snapshot, DrawList &list, float time) const;

  private:
    const Ink &ink_;
    discord::User user_;
    std::string guild_id_, last_;
};

// Discord's right-click menu for a person: beside whatever stands for them on screen.
class PersonMenu
{
  public:
    // What is left to the app; the rest goes out as requests from here.
    enum class Pick
    {
        watch,
        profile,
        message,
        call,
    };
    explicit PersonMenu(const Ink &ink) : ink_(ink) {}

    void open(const discord::User &who, const std::string &guild_id, const Rect &beside);
    bool active() const
    {
        return !user_.id.empty();
    }
    void close()
    {
        user_ = {};
    }
    std::optional<Pick> update(const discord::Snapshot &snapshot, const hui::InputFrame &input, hui::ui::Feedback &feedback,
                               std::vector<discord::Request> &requests);
    const discord::User &user() const // also after a pick closed the menu
    {
        return last_;
    }
    const std::string &guild() const
    {
        return guild_id_;
    }
    void draw(const discord::Snapshot &snapshot, DrawList &list) const;

  private:
    enum class Act
    {
        watch,
        profile,
        message,
        call,
        volume, // Left and Right
        mute,   // for us alone
        befriend,
        unfriend, // or turn down, take back
        block,
        unblock,
    };
    struct Row
    {
        Act act;
        std::string label;
        bool danger = false;
    };
    std::vector<Row> rows(const discord::Snapshot &snapshot) const;

    const Ink &ink_;
    discord::User user_, last_;
    std::string guild_id_;
    Rect beside_{};
    int focus_ = 0;
    std::optional<Act> asking_; // the question that is up
    int loud_ = 100;            // the volume to come back to when unmuted
};

} // namespace screens
