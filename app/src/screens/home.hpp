// ps5-discord - Home: who is around, what is live, what was said.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "app/concept.hpp"
#include "core/tween.hpp"
#include "discord/request.hpp"
#include "screens/draw.hpp"
#include "screens/keyboard.hpp"

namespace screens
{

enum class HomeTab : int
{
    all,
    friends,
    servers,
    dms,
    mentions,
    count,
};

// Where Home asks the app to go after Cross.
struct HomeOpen
{
    std::string guild_id; // empty for a DM
    std::string channel_id; // empty: the server's page, or the DM with user_id once it exists
    std::string user_id;
    bool join = false; // a live room: join its voice (channel_id, guild_id)
};

class Home
{
  public:
    explicit Home(const Ink &ink) : ink_(ink), keys_(ink) {}

    void enter();
    void update(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt,
                hui::ui::Feedback &feedback);
    void draw(const discord::Snapshot &snapshot, DrawList &list) const;

    HomeTab tab() const
    {
        return tab_;
    }
    void show(HomeTab tab)
    {
        tab_ = tab;
        index_[kChips] = static_cast<int>(tab);
        zone_ = kFriends;
        tab_focus_[static_cast<int>(tab)] = 0;
    }
    static constexpr Rect kPage{0.0f, 112.0f, 1920.0f, 903.0f}; // where a tab's list shows, between the header and the hints
    // The sheets that are up, a bit each: one that closes fades away.
    unsigned sheets() const
    {
        return adding_ ? 1u : 0u;
    }
    // Typing a username to add: every button is the keyboard's.
    bool typing() const
    {
        return adding_;
    }
    // A friend picked with Triangle, and where they are, once.
    std::optional<std::pair<discord::User, Rect>> take_person()
    {
        return std::exchange(person_, std::nullopt);
    }
    // A friend request to send or accept, once.
    std::optional<discord::Request> take_request()
    {
        return std::exchange(request_, std::nullopt);
    }
    // The channel Cross picked during the last update, once.
    std::optional<HomeOpen> take_open()
    {
        std::optional<HomeOpen> out = std::move(open_);
        open_.reset();
        return out;
    }

  private:
    enum Zone : int
    {
        kChips,
        kFriends,
        kRooms,
        kRecent,
        kZones,
    };

    // Friends and live rooms, each in the place it had when Home came up: they come, go and change, but
    // the rest does not jump around.
    std::vector<const discord::User *> people(const discord::Snapshot &snapshot) const;
    std::vector<const discord::Room *> rooms(const discord::Snapshot &snapshot) const;
    std::unordered_map<std::string, int> people_order_, rooms_order_;
    std::int64_t settled_at_ = -1; // Snapshot::now_ms then
    // The conversation under the focus: when a message moves it, the focus goes with it.
    std::string recent_held_, dm_held_;
    int row_count(const discord::Snapshot &snapshot, int zone) const;
    Rect item_rect(const discord::Snapshot &snapshot, int zone, int index) const;
    void move(const discord::Snapshot &snapshot, int dx, int dy, hui::ui::Feedback &feedback);

    float time_ = 0.0f;       // the headset badge's spinner
    hui::tween::Spring badge_open_; // the headset badge: 0 round, 1 "Connecting headset…"
    void draw_header(const discord::Snapshot &snapshot, DrawList &list) const;
    template <class Draw> void enter_label(DrawList &list, int order, Draw draw) const;
    void draw_friends(const discord::Snapshot &snapshot, DrawList &list) const;
    void draw_rooms(const discord::Snapshot &snapshot, DrawList &list) const;
    void draw_recent(const discord::Snapshot &snapshot, DrawList &list) const;

    // Friends, Servers, DMs and Mentions tabs (home_tabs.cpp): a page of items in
    // page coordinates, focus moving to the nearest item in the pressed direction.
    struct TabItem
    {
        enum class Kind
        {
            entry,
            add,      // the "Add friend" button
            asked_us, // a request to answer: ref is into the snapshot's asked_us
            asked,    // ours, still waiting: into asked
        };
        Rect rect; // before vertical scroll
        int ref;   // index into the snapshot's friends, guilds, dms or mentions
        Kind kind = Kind::entry;
    };
    std::vector<TabItem> layout_tab(const discord::Snapshot &snapshot) const;
    void update_tab(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt,
                    hui::ui::Feedback &feedback);
    void draw_tab(const discord::Snapshot &snapshot, DrawList &list) const;
    Rect tab_focus_rect(const discord::Snapshot &snapshot) const;

    const Ink &ink_;
    HomeTab tab_ = HomeTab::all;
    int zone_ = kRooms; // the live rooms row is the screen's dominant element
    std::array<int, kZones> index_{};
    std::array<hui::tween::Spring, kZones> scroll_{}; // horizontal offset per row
    float tab_since_ = 10.0f; // seconds since the tab changed, and which way it went
    float tab_way_ = 1.0f;
    bool placed_ = false;
    std::array<int, static_cast<int>(HomeTab::count)> tab_focus_{};
    std::array<hui::tween::Spring, static_cast<int>(HomeTab::count)> tab_scroll_{};
    std::optional<HomeOpen> open_;
    Keyboard keys_;
    bool adding_ = false;
    std::optional<std::pair<discord::User, Rect>> person_;
    std::optional<discord::Request> request_;
};

} // namespace screens
