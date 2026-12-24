// ps5-discord - Home's Friends, Servers, DMs and Mentions tabs.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Framework frames 02-04. Each tab is a page of cards laid out in page
// coordinates; focus moves to the nearest card in the pressed direction and
// the page scrolls on a spring to keep it in view. Leaving the top of a page
// goes back to the tab chips.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "discord/lists.hpp"
#include "screens/home.hpp"
#include "screens/style.hpp"
#include "ui/glyphs.hpp"

namespace screens
{

namespace
{

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;
using hui::Action;
using hui::Direction;

constexpr float kRight = 1920.0f - kMargin;
constexpr float kRowWidth = kRight - kMargin;
constexpr float kGap = 22.0f;
constexpr float kPageTop = Home::kPage.y + 20.0f; // below the header
constexpr float kPageBottom = Home::kPage.y + Home::kPage.h - 20.0f; // above the hints
constexpr float kSectionLabel = 58.0f;

// Friends tab.
constexpr int kFriendColumns = 4;
constexpr float kFriendW = (kRowWidth - (kFriendColumns - 1) * kGap) / kFriendColumns;
constexpr float kFriendH = 236.0f;
constexpr float kAddW = 300.0f, kAddH = 68.0f;
// Servers tab.
constexpr int kServerColumns = 3;
constexpr float kServerW = (kRowWidth - (kServerColumns - 1) * kGap) / kServerColumns;
constexpr float kServerH = 330.0f;
constexpr float kBannerH = 196.0f;
// DMs tab.
constexpr float kDmW = (kRowWidth - kGap) / 2.0f, kDmH = 104.0f, kDmGap = 14.0f;
// Mentions tab.
constexpr float kMentionH = 112.0f;
constexpr float kMentionGap = 12.0f;

enum class FriendGroup
{
    voice,
    online,
    away,
    offline, // last, so their DMs stay one Cross away
};

FriendGroup group_of(const discord::User &u)
{
    if (u.presence == discord::Presence::offline)
        return FriendGroup::offline;
    if (!u.voice_room.empty())
        return FriendGroup::voice;
    if (u.presence == discord::Presence::idle || u.presence == discord::Presence::dnd)
        return FriendGroup::away;
    return FriendGroup::online;
}

const char *group_name(FriendGroup g)
{
    switch (g)
    {
    case FriendGroup::voice:
        return "In voice";
    case FriendGroup::online:
        return "Online";
    case FriendGroup::away:
        return "Away";
    case FriendGroup::offline:
        return "Offline";
    }
    return "";
}

// Section headings of the Friends page: where each starts and how many it holds.
struct Section
{
    FriendGroup group;
    float y;
    int count;
};

constexpr float kRequestsY = kPageTop + 6.0f + kAddH + 14.0f + kSectionLabel;

std::vector<Section> friend_sections(const discord::Snapshot &s)
{
    std::vector<Section> out;
    float y = kRequestsY;
    if (const int requests = static_cast<int>(s.asked_us.size() + s.asked.size()); requests > 0) // they come first
        y += (requests + kFriendColumns - 1) / kFriendColumns * (kFriendH + kGap) + kSectionLabel + 18.0f;
    for (FriendGroup g : {FriendGroup::voice, FriendGroup::online, FriendGroup::away, FriendGroup::offline})
    {
        int count = 0;
        for (const discord::User &u : s.friends)
            if (u.is_friend && group_of(u) == g)
                ++count;
        if (count == 0)
            continue;
        out.push_back({g, y, count});
        const int rows = (count + kFriendColumns - 1) / kFriendColumns;
        y += rows * (kFriendH + kGap) + kSectionLabel + 18.0f;
    }
    return out;
}

int chip_dms(const discord::Snapshot &s)
{
    return static_cast<int>(std::count_if(s.dms.begin(), s.dms.end(), [](const discord::Conversation &c) { return c.unread > 0 && !c.muted; }));
}

void pill_button(DrawList &list, const Ink &ink, const Rect &r, const char *text, bool hot, bool voice_icon)
{
    list.rounded_rect(r, r.h * 0.5f, hot ? kCoral : kRaisedHigh);
    const Color ink_color = hot ? kOnCoral : kText;
    float tx = r.cx();
    if (voice_icon)
    {
        const float tw = ink.fonts.semibold.measure(text, 23.0f);
        speaking_bars(list, r.cx() - tw * 0.5f - 6.0f, r.cy(), 22.0f, ink_color);
        tx += 14.0f;
    }
    ui::text(list, ink.fonts.semibold, text, tx, r.cy() + 8.0f, 23.0f, ink_color, gfx::Align::center);
}

} // namespace

std::vector<Home::TabItem> Home::layout_tab(const discord::Snapshot &s) const
{
    std::vector<TabItem> items;
    switch (tab_)
    {
    case HomeTab::friends: {
        items.push_back({{kMargin, kPageTop + 6.0f, kAddW, kAddH}, 0, TabItem::Kind::add});
        const int first = static_cast<int>(s.asked_us.size()), all = first + static_cast<int>(s.asked.size());
        for (int i = 0; i < all; ++i)
            items.push_back({{kMargin + (i % kFriendColumns) * (kFriendW + kGap), kRequestsY + (i / kFriendColumns) * (kFriendH + kGap), kFriendW, kFriendH},
                             i < first ? i : i - first,
                             i < first ? TabItem::Kind::asked_us : TabItem::Kind::asked});
        for (const Section &section : friend_sections(s))
        {
            int n = 0;
            for (int i = 0; i < static_cast<int>(s.friends.size()); ++i)
            {
                const discord::User &u = s.friends[static_cast<std::size_t>(i)];
                if (!u.is_friend || group_of(u) != section.group)
                    continue;
                const int col = n % kFriendColumns;
                const int row = n / kFriendColumns;
                items.push_back({{kMargin + col * (kFriendW + kGap), section.y + row * (kFriendH + kGap), kFriendW,
                                  kFriendH},
                                 i});
                ++n;
            }
        }
        break;
    }
    case HomeTab::servers:
        for (int i = 0; i < static_cast<int>(s.guilds.size()); ++i)
            items.push_back({{kMargin + (i % kServerColumns) * (kServerW + kGap),
                              kPageTop + 6.0f + (i / kServerColumns) * (kServerH + kGap), kServerW, kServerH},
                             i});
        break;
    case HomeTab::dms:
        for (int i = 0; i < static_cast<int>(s.dms.size()); ++i)
            items.push_back({{kMargin + (i % 2) * (kDmW + kGap), kPageTop + kSectionLabel + (i / 2) * (kDmH + kDmGap), kDmW, kDmH}, i});
        break;
    case HomeTab::mentions:
        for (int i = 0; i < static_cast<int>(s.mentions.size()); ++i)
            items.push_back({{kMargin, kPageTop + kSectionLabel + i * (kMentionH + kMentionGap), kRowWidth, kMentionH}, i});
        break;
    default:
        break;
    }
    return items;
}

Rect Home::tab_focus_rect(const discord::Snapshot &s) const
{
    const std::vector<TabItem> items = layout_tab(s);
    const int t = static_cast<int>(tab_);
    if (items.empty()) // nothing to focus on the page: stay on its chip
        return item_rect(s, kChips, t);
    Rect r = items[static_cast<std::size_t>(std::clamp(tab_focus_[t], 0, static_cast<int>(items.size()) - 1))].rect;
    r.y -= tab_scroll_[t].whole();
    return r;
}

void Home::update_tab(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback)
{
    const std::vector<TabItem> items = layout_tab(s);
    const int t = static_cast<int>(tab_);
    int &focus = tab_focus_[t];
    focus = std::clamp(focus, 0, std::max(0, static_cast<int>(items.size()) - 1));

    if (input.nav != Direction::none && !items.empty())
    {
        const Rect from = items[static_cast<std::size_t>(focus)].rect;
        int dx = 0, dy = 0;
        switch (input.nav)
        {
        case Direction::up:
            dy = -1;
            break;
        case Direction::down:
            dy = 1;
            break;
        case Direction::left:
            dx = -1;
            break;
        case Direction::right:
            dx = 1;
            break;
        default:
            break;
        }
        // Nearest item whose centre lies in the pressed direction; sideways
        // distance counts double so moves stay in their row or column.
        int best = -1;
        float best_score = 1e9f;
        for (int i = 0; i < static_cast<int>(items.size()); ++i)
        {
            const Rect &r = items[static_cast<std::size_t>(i)].rect;
            const float ddx = r.cx() - from.cx();
            const float ddy = r.cy() - from.cy();
            const float along = dx != 0 ? ddx * dx : ddy * dy;
            const float across = dx != 0 ? std::fabs(ddy) : std::fabs(ddx);
            if (along <= 1.0f)
                continue;
            const float score = along + 2.0f * across;
            if (score < best_score)
            {
                best_score = score;
                best = i;
            }
        }
        if (best >= 0)
        {
            focus = best;
            feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(best % 6));
        }
        else if (dy < 0)
        {
            zone_ = kChips; // off the top of the page: back to the tabs
            feedback.play(hui::audio::Cue::focus, 0.96f);
        }
        else
        {
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        }
    }
    if (tab_ == HomeTab::friends && (input.is_pressed(Action::confirm) || input.is_pressed(Action::north)))
    {
        using Kind = TabItem::Kind;
        const TabItem &item = items[static_cast<std::size_t>(focus)];
        const bool yes = input.is_pressed(Action::confirm);
        const std::string id = item.kind == Kind::asked_us ? s.asked_us[static_cast<std::size_t>(item.ref)]
                               : item.kind == Kind::asked  ? s.asked[static_cast<std::size_t>(item.ref)]
                               : item.kind == Kind::entry  ? s.friends[static_cast<std::size_t>(item.ref)].id
                                                           : std::string();
        if (item.kind == Kind::add && yes)
        {
            adding_ = true;
            keys_.clear();
            keys_.open_field("Add a friend: their username", "", false);
            feedback.play(hui::audio::Cue::modal_open);
            return;
        }
        if (item.kind == Kind::asked_us && yes)
        {
            request_.emplace();
            request_->kind = discord::Request::Kind::friend_add;
            request_->user_id = id;
            feedback.play(hui::audio::Cue::select);
            return;
        }
        if (item.kind != Kind::add && !(item.kind == Kind::entry && yes))
        {
            discord::User who;
            who.id = id, who.name = "Someone";
            if (const discord::User *known = discord::find_user(s, id))
                who = *known;
            person_ = {who, tab_focus_rect(s)};
            feedback.play(hui::audio::Cue::modal_open);
            return;
        }
    }
    if (tab_ == HomeTab::dms && !items.empty() && input.is_pressed(Action::north))
    {
        const discord::Conversation &c = s.dms[static_cast<std::size_t>(items[static_cast<std::size_t>(focus)].ref)];
        const auto one = s.dm_by_user.find(c.user_id);
        const discord::User *who = one != s.dm_by_user.end() && one->second == c.channel_id ? discord::find_user(s, c.user_id) : nullptr; // not a group
        if (who != nullptr)
            person_ = {*who, tab_focus_rect(s)};
        feedback.play(who != nullptr ? hui::audio::Cue::modal_open : hui::audio::Cue::error);
        return;
    }
    if (input.is_pressed(Action::confirm) && !items.empty())
    {
        const int ref = items[static_cast<std::size_t>(focus)].ref;
        if (tab_ == HomeTab::dms)
            open_ = HomeOpen{"", s.dms[static_cast<std::size_t>(ref)].channel_id, {}};
        if (tab_ == HomeTab::mentions)
        {
            const discord::Mention &m = s.mentions[static_cast<std::size_t>(ref)];
            std::string guild;
            for (const discord::Guild &g : s.guilds)
                for (const discord::Channel &c : g.channels)
                    if (c.id == m.channel_id)
                        guild = g.id;
            open_ = HomeOpen{guild, m.channel_id, {}};
        }
        else if (tab_ == HomeTab::servers)
        {
            // The server's own page: its rooms and channels.
            open_ = HomeOpen{s.guilds[static_cast<std::size_t>(ref)].id, {}, {}};
        }
        else if (tab_ == HomeTab::friends && items[static_cast<std::size_t>(focus)].kind == TabItem::Kind::entry)
        {
            // Message: their DM, made first when there is none yet.
            const discord::User &u = s.friends[static_cast<std::size_t>(ref)];
            const auto dm = s.dm_by_user.find(u.id);
            open_ = HomeOpen{"", dm == s.dm_by_user.end() ? std::string() : dm->second, u.id};
        }
        feedback.play(open_ ? hui::audio::Cue::open : hui::audio::Cue::error);
    }

    // Keep the focused item between the header and the hints.
    hui::tween::Spring &scroll = tab_scroll_[t];
    if (!items.empty())
    {
        const Rect r = items[static_cast<std::size_t>(focus)].rect;
        float target = scroll.target;
        if (r.y - target < kPageTop + 8.0f)
            target = r.y - kPageTop - 8.0f;
        if (r.y + r.h - target > kPageBottom)
            target = r.y + r.h - kPageBottom;
        scroll.target = std::max(0.0f, target);
    }
    scroll.update(dt, 17.0f);
}

void Home::draw_tab(const discord::Snapshot &s, DrawList &list) const
{
    const std::vector<TabItem> items = layout_tab(s);
    const int t = static_cast<int>(tab_);
    const float scroll = tab_scroll_[t].whole();
    const bool content_focus = zone_ != kChips;
    // A page comes in from the side its tab is on, the first time with the whole screen.
    const float since = std::min(tab_since_, motion::way() == motion::Way::none ? 10.0f : motion::opened());
    const float from = tab_since_ < 1.0f ? 64.0f * tab_way_ : 0.0f, below = tab_since_ < 1.0f ? 0.0f : 22.0f;
    int order = 0;
    list.begin_page(kPage, 0.0f, scroll, kGround);

    const Rect empty{kMargin, kPageTop + 10.0f, kRowWidth, 200.0f};
    if (tab_ == HomeTab::friends && items.size() == 1)
        empty_note(list, ink_, {empty.x, empty.y + kAddH + 20.0f, empty.w, empty.h}, "No friends yet", "Friends you add on Discord show up here.");
    else if (tab_ == HomeTab::dms && items.empty())
        empty_note(list, ink_, empty, "No conversations", "People you write with show up here.");
    else if (tab_ == HomeTab::mentions && items.empty())
        empty_note(list, ink_, empty, "No mentions", "Messages that mention you show up here.");
    else if (tab_ == HomeTab::friends)
    {
        const motion::Enter labels(list, 0, since, from, below);
        if (!s.asked_us.empty() || !s.asked.empty())
            row_label(list, ink_, kRequestsY - 22.0f - scroll, "Friend requests", s.asked_us.empty() ? "" : std::to_string(s.asked_us.size()) + " to answer", true);
        for (const Section &section : friend_sections(s))
            row_label(list, ink_, section.y - 22.0f - scroll, group_name(section.group), std::to_string(section.count));
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            Rect r = items[i].rect;
            r.y -= scroll;
            if (r.y > 1080.0f || r.y + r.h < 0.0f)
                continue;
            const bool focused = content_focus && static_cast<int>(i) == tab_focus_[t];
            using Kind = TabItem::Kind;
            if (items[i].kind == Kind::add)
                continue; // below: also on the empty page
            const motion::Enter in(list, ++order, since, 0.0f, below);
            if (items[i].kind != Kind::entry)
            {
                const bool theirs = items[i].kind == Kind::asked_us;
                const discord::User *who = discord::find_user(s, (theirs ? s.asked_us : s.asked)[static_cast<std::size_t>(items[i].ref)]);
                discord::User face = who != nullptr ? *who : discord::User{};
                face.voice_room.clear();
                list.rounded_rect(r, kCardRadius, kRaised);
                avatar(list, ink_, face, r.x + 86.0f, r.y + 88.0f, 62.0f, false);
                ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, face.name.empty() ? "Someone" : face.name, 30.0f, r.w - 190.0f), r.x + 172.0f,
                         r.y + 76.0f, 30.0f, kText);
                ui::text(list, ink_.fonts.regular, theirs ? "Wants to be friends" : "Request sent", r.x + 172.0f, r.y + 112.0f, 23.0f, kDim);
                pill_button(list, ink_, {r.x + 20.0f, r.y + r.h - 76.0f, r.w - 40.0f, 56.0f}, theirs ? "Accept" : "Waiting for them", theirs && focused, false);
                continue;
            }
            const discord::User &u = s.friends[static_cast<std::size_t>(items[i].ref)];
            list.rounded_rect(r, kCardRadius, kRaised);
            avatar(list, ink_, u, r.x + 86.0f, r.y + 88.0f, 62.0f);
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, u.name, 30.0f, r.w - 190.0f), r.x + 172.0f,
                     r.y + 64.0f, 30.0f, kText);
            float line_y = r.y + 100.0f;
            if (!u.voice_room.empty())
            {
                ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, u.voice_room, 23.0f, r.w - 190.0f),
                         r.x + 172.0f, line_y, 23.0f, kDim);
                line_y += 32.0f;
            }
            const Color dot = u.presence == discord::Presence::offline ? kFaint
                              : u.presence == discord::Presence::idle  ? kIdle
                                                                       : kOnline;
            list.circle(r.x + 180.0f, line_y - 8.0f, 6.0f, dot);
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, status_line(u), 23.0f, r.w - 210.0f),
                     r.x + 196.0f, line_y, 23.0f, kDim);
            // Message always; Join only when there is a room to join.
            const bool joinable = !u.voice_room.empty();
            const float bw = joinable ? (r.w - 3 * 20.0f) * 0.5f : r.w - 40.0f;
            const Rect message{r.x + 20.0f, r.y + r.h - 76.0f, bw, 56.0f};
            pill_button(list, ink_, message, "Message", false, false);
            if (joinable)
                pill_button(list, ink_, {message.x + bw + 20.0f, message.y, bw, 56.0f}, "Join", focused, true);
        }
    }
    else if (tab_ == HomeTab::servers)
    {
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            Rect r = items[i].rect;
            r.y -= scroll;
            if (r.y > 1080.0f || r.y + r.h < 0.0f)
                continue;
            const discord::Guild &g = s.guilds[static_cast<std::size_t>(items[i].ref)];
            const motion::Enter in(list, order++, since, from, below);
            const motion::Lift up(list, motion::key("home-server", g.id), r, kCardRadius, content_focus && static_cast<int>(i) == tab_focus_[t]);
            list.rounded_rect(r, kCardRadius, kRaised);
            list.push_clip({r.x, r.y, r.w, kBannerH});
            scene(list, ink_, g.art, {r.x, r.y, r.w, kBannerH + kCardRadius}, kCardRadius, g.banner_url);
            list.pop_clip();
            const float icx = r.x + 72.0f;
            const float icy = r.y + kBannerH + 8.0f;
            list.circle(icx, icy, 60.0f, kRaised);
            art_circle(list, ink_, g.art + 2, initial(g.name), icx, icy, 54.0f, g.icon_url);
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, g.name, 31.0f, r.w - 250.0f), r.x + 148.0f,
                     r.y + kBannerH + 52.0f, 31.0f, kText);
            int live = 0;
            for (const discord::Room &room : s.live_rooms)
                live += room.guild_id == g.id ? 1 : 0;
            // Member presence is not tracked per server yet; the member count stands in.
            const std::string line = std::to_string(live) + (live == 1 ? " live room · " : " live rooms · ") +
                                     (g.online > 0 ? std::to_string(g.online) + " online"
                                                   : compact(g.members) + " members");
            const float badge = g.unread > 0 ? count_badge_width(ink_, g.unread, 44.0f) + 30.0f : 0.0f;
            list.circle(r.x + 156.0f, r.y + kBannerH + 88.0f, 6.0f, kOnline);
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 23.0f, r.w - 196.0f - badge),
                     r.x + 172.0f, r.y + kBannerH + 96.0f, 23.0f, kDim);
            if (g.unread > 0)
                count_badge(list, ink_, g.unread, r.x + r.w - 26.0f, r.y + kBannerH + 66.0f, 44.0f, motion::key("home-server-unread", g.id));
        }
    }
    else if (tab_ == HomeTab::dms)
    {
        const int unread = chip_dms(s);
        row_label(list, ink_, kPageTop + kSectionLabel - 22.0f - scroll, "Direct messages", unread > 0 ? std::to_string(unread) + " unread" : std::to_string(s.dms.size()), true);
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            Rect r = items[i].rect;
            r.y -= scroll;
            if (r.y > 1080.0f || r.y + r.h < 0.0f)
                continue;
            const discord::Conversation &c = s.dms[static_cast<std::size_t>(items[i].ref)];
            const bool calls = c.unread > 0 && !c.muted;
            const motion::Enter in(list, order++, since, from, below);
            list.rounded_rect(r, 16.0f, kRaised);
            const auto one = s.dm_by_user.find(c.user_id);
            const discord::User *who = one != s.dm_by_user.end() && one->second == c.channel_id ? discord::find_user(s, c.user_id) : nullptr;
            if (who != nullptr)
            {
                discord::User face = *who;
                face.voice_room.clear();
                avatar(list, ink_, face, r.x + 60.0f, r.cy(), 36.0f, face.is_friend);
            }
            else // a group
            {
                list.circle(r.x + 60.0f, r.cy(), 36.0f, kRaisedHigh);
                ui::text(list, ink_.fonts.semibold, initial(c.title), r.x + 60.0f, r.cy() + 13.0f, 36.0f, kText, gfx::Align::center);
            }
            const float x = r.x + 118.0f;
            const std::string when = ago(s.now_ms, c.time_ms);
            ui::text(list, ink_.fonts.regular, when, r.x + r.w - 24.0f, r.y + 42.0f, 20.0f, kDim, gfx::Align::right);
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, c.title, 27.0f, r.w - 118.0f - 40.0f - ink_.fonts.regular.measure(when, 20.0f)), x, r.y + 46.0f, 27.0f,
                     kText);
            const float badge = calls ? count_badge(list, ink_, c.unread, r.x + r.w - 24.0f, r.y + 74.0f, 34.0f, motion::key("home-dm-unread", c.channel_id)) + 14.0f : 0.0f;
            const bool writes = !discord::typing_in(s, c.channel_id, now).empty();
            std::string line = writes ? "is typing\xE2\x80\xA6" : c.preview;
            std::replace(line.begin(), line.end(), '\n', ' ');
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 23.0f, r.w - 118.0f - 24.0f - badge), x, r.y + 80.0f, 23.0f,
                     writes ? kCoral : calls ? kText : kDim);
        }
    }
    else if (tab_ == HomeTab::mentions)
    {
        int unread = 0;
        for (const discord::Mention &m : s.mentions)
            unread += m.unread ? 1 : 0;
        row_label(list, ink_, kPageTop + kSectionLabel - 22.0f - scroll, "Mentions",
                  unread > 0 ? std::to_string(unread) + " unread" : std::string(), true);
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            Rect r = items[i].rect;
            r.y -= scroll;
            if (r.y > 1080.0f || r.y + r.h < 0.0f)
                continue;
            const discord::Mention &m = s.mentions[static_cast<std::size_t>(items[i].ref)];
            const bool focused = content_focus && static_cast<int>(i) == tab_focus_[t];
            const motion::Enter in(list, order++, since, from, below);
            list.rounded_rect(r, 16.0f, kRaised);
            list.push_opacity(m.unread ? 1.0f : 0.72f);
            if (m.unread)
                list.circle(r.x + 32.0f, r.cy(), 8.0f, kCoral);
            const discord::User *known = discord::find_user(s, m.author_id);
            if (const discord::User *author = known ? known : (m.author.name.empty() ? nullptr : &m.author))
            {
                discord::User face = *author;
                face.voice_room.clear();
                avatar(list, ink_, face, r.x + 106.0f, r.cy(), 40.0f);
                const float nx = r.x + 168.0f;
                const float nw = ui::text(list, ink_.fonts.semibold, author->name, nx, r.y + 44.0f, 25.0f, kText);
                ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, m.context, 21.0f, r.w - 600.0f),
                         nx + nw + 18.0f, r.y + 44.0f, 21.0f, kDim);
            }
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, m.content, 29.0f, r.w - 520.0f), r.x + 168.0f,
                     r.y + 88.0f, 29.0f, kText);
            ui::text(list, ink_.fonts.regular, ago(s.now_ms, m.time_ms), r.x + r.w - 220.0f, r.y + 46.0f, 20.0f, kDim,
                     gfx::Align::right);
            const Rect jump{r.x + r.w - 150.0f, r.cy() - 28.0f, 126.0f, 56.0f};
            list.rounded_rect(jump, 28.0f, focused ? kCoral : kRaisedHigh);
            ui::text(list, ink_.fonts.semibold, "Jump", jump.cx(), jump.cy() + 9.0f, 25.0f, focused ? kOnCoral : kText,
                     gfx::Align::center);
            list.pop_opacity();
        }
    }
    if (tab_ == HomeTab::friends)
    {
        const Rect r{kMargin, kPageTop + 6.0f - scroll, kAddW, kAddH};
        pill_button(list, ink_, r, "+  Add friend", content_focus && tab_focus_[t] == 0, false);
    }
    list.end_page();
}

} // namespace screens
