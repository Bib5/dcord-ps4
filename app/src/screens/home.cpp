// ps5-discord - Home: who is around, what is live, what was said.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The framework's "TV Media Rows" Home (design/framework, approved comp
// .impeccable/mocks/decision/r3/crowded.png):
//   - a header with the page title, the tab chips (L1/R1) and the voice pill;
//   - Friends online: big round avatars, in-voice rings, status badges, a +N chip;
//   - Live rooms: the dominant row, scene cards with who is talking and Join;
//   - Recent conversations: four cards with previews and unread counts.
// One coral outline glides between rows on springs; each row scrolls on its
// own spring to keep its focused item in view, and sizes never shrink for a
// busy account: overflow becomes counts and a peeking card.

#include "core/inside.hpp"
#include "screens/home.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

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

// Header.
constexpr float kHeaderY = 34.0f;
constexpr float kHeaderH = 68.0f;
// Friends row.
constexpr float kFriendsLabel = 164.0f;
constexpr float kAvatarR = 78.0f;
constexpr float kAvatarCy = 268.0f;
constexpr float kAvatarStep = 232.0f;
constexpr int kFriendsShown = 7; // then a +N chip
// Live rooms row.
constexpr float kRoomsLabel = 480.0f;
constexpr float kRoomY = 502.0f;
constexpr float kRoomW = 562.0f;
constexpr float kRoomH = 262.0f;
constexpr float kGap = 22.0f;
// Recent conversations row.
constexpr float kRecentLabel = 840.0f;
constexpr float kRecentY = 860.0f;
constexpr float kRecentW = (kRowWidth - 3 * kGap) / 4.0f;
constexpr float kRecentH = 124.0f;

const char *const kTabNames[] = {"All", "Friends", "Servers", "DMs", "Mentions"};

// The number on a tab's chip: friend requests to answer, conversations and mentions to read.
int chip_count(const discord::Snapshot &s, int tab)
{
    return tab == static_cast<int>(HomeTab::friends)    ? static_cast<int>(s.asked_us.size())
           : tab == static_cast<int>(HomeTab::dms)      ? static_cast<int>(std::count_if(s.dms.begin(), s.dms.end(), [](const discord::Conversation &c) { return c.unread > 0 && !c.muted; }))
           : tab == static_cast<int>(HomeTab::mentions) ? s.mention_count
                                                        : 0;
}

// Friends in the order the row starts with: in voice, playing, online, idle.
std::vector<const discord::User *> ordered_friends(const discord::Snapshot &s)
{
    std::vector<const discord::User *> out;
    for (const discord::User &u : s.friends)
        if (u.presence != discord::Presence::offline)
            out.push_back(&u);
    auto rank = [](const discord::User *u) {
        if (!u->voice_room.empty())
            return 1;
        if (!u->activity.empty())
            return 2;
        return u->presence == discord::Presence::online ? 3 : 4;
    };
    std::stable_sort(out.begin(), out.end(), [&](auto *a, auto *b) { return rank(a) < rank(b); });
    return out;
}

// The things of `now`, those of `order` first and as there. Several times a frame: each place is looked up once.
template <class T> std::vector<const T *> settled(std::vector<const T *> now, const std::unordered_map<std::string, int> &order)
{
    std::vector<std::pair<int, const T *>> placed;
    placed.reserve(now.size());
    for (const T *t : now)
    {
        const auto at = order.find(t->id);
        placed.emplace_back(at != order.end() ? at->second : static_cast<int>(order.size()), t);
    }
    std::stable_sort(placed.begin(), placed.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (std::size_t i = 0; i < now.size(); ++i)
        now[i] = placed[i].second;
    return now;
}

// The new ones take the places after those already there.
template <class T> void settle(const std::vector<const T *> &now, std::unordered_map<std::string, int> &order)
{
    for (const T *t : now)
        order.try_emplace(t->id, static_cast<int>(order.size()));
}

void follow(const std::vector<discord::Conversation> &list, const std::string &held, int &index)
{
    if (held.empty() || (index >= 0 && index < static_cast<int>(list.size()) && list[static_cast<std::size_t>(index)].channel_id == held))
        return;
    const auto at = std::find_if(list.begin(), list.end(), [&](const discord::Conversation &c) { return c.channel_id == held; });
    if (at != list.end())
        index = static_cast<int>(at - list.begin());
}
std::string held_at(const std::vector<discord::Conversation> &list, int index)
{
    return index >= 0 && index < static_cast<int>(list.size()) ? list[static_cast<std::size_t>(index)].channel_id : std::string();
}

} // namespace

std::vector<const discord::User *> Home::people(const discord::Snapshot &s) const { return settled(ordered_friends(s), people_order_); }

std::vector<const discord::Room *> Home::rooms(const discord::Snapshot &s) const
{
    std::vector<const discord::Room *> all;
    for (const discord::Room &r : s.live_rooms)
        all.push_back(&r);
    return settled(std::move(all), rooms_order_);
}

// ---- focus -------------------------------------------------------------------

int Home::row_count(const discord::Snapshot &s, int zone) const
{
    switch (zone)
    {
    case kChips:
        return static_cast<int>(HomeTab::count);
    case kFriends: {
        const int shown = std::min<int>(kFriendsShown, static_cast<int>(std::count_if(s.friends.begin(), s.friends.end(), [](const discord::User &u) { return u.presence != discord::Presence::offline; })));
        return shown + (s.friends_online > shown ? 1 : 0);
    }
    case kRooms:
        return std::max<int>(1, static_cast<int>(s.live_rooms.size()));
    case kRecent:
        return static_cast<int>(s.recent.size());
    }
    return 0;
}

// Where an item sits now, scroll applied.
Rect Home::item_rect(const discord::Snapshot &s, int zone, int index) const
{
    switch (zone)
    {
    case kChips: {
        const float title_w = ink_.fonts.display.measure("Home", kTitleSize);
        float x = kMargin + title_w + 40.0f + 6.0f;
        const auto width = [&](int i)
        {
            const int n = chip_count(s, i);
            return ink_.fonts.semibold.measure(kTabNames[i], 25.0f) + 52.0f + (n > 0 ? count_badge_width(ink_, n) + 2.0f : 0.0f);
        };
        for (int i = 0; i < index; ++i)
            x += width(i) + 4.0f;
        return {x, kHeaderY + 6.0f, width(index), kHeaderH - 12.0f};
    }
    case kFriends: {
        const float cx = kMargin + kAvatarR + 10.0f + kAvatarStep * index - scroll_[kFriends].whole();
        return {cx - kAvatarR - 12.0f, kAvatarCy - kAvatarR - 12.0f, (kAvatarR + 12.0f) * 2, (kAvatarR + 12.0f) * 2};
    }
    case kRooms:
        if (s.live_rooms.empty()) // the one empty card spans the row
            return {kMargin, kRoomY, kRowWidth, kRoomH};
        return {kMargin + (kRoomW + kGap) * index - scroll_[kRooms].whole(), kRoomY, kRoomW, kRoomH};
    case kRecent:
        return {kMargin + (kRecentW + kGap) * index - scroll_[kRecent].whole(), kRecentY, kRecentW, kRecentH};
    }
    return {};
}

void Home::enter()
{
    placed_ = false;
    people_order_.clear(), rooms_order_.clear(), settled_at_ = -1;
    recent_held_.clear(), dm_held_.clear();
}

void Home::move(const discord::Snapshot &s, int dx, int dy, hui::ui::Feedback &feedback)
{
    if (dy != 0)
    {
        int zone = zone_ + dy;
        while (zone >= 0 && zone < kZones && row_count(s, zone) == 0)
            zone += dy;
        if (zone < 0 || zone >= kZones)
        {
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
            return;
        }
        // Keep roughly the same column when changing rows.
        const float x = item_rect(s, zone_, index_[zone_]).cx();
        int best = 0;
        float best_d = 1e9f;
        for (int i = 0; i < row_count(s, zone); ++i)
        {
            const float d = std::fabs(item_rect(s, zone, i).cx() - x);
            if (d < best_d)
            {
                best_d = d;
                best = i;
            }
        }
        if (zone != kChips)
            index_[zone] = best;
        zone_ = zone;
        feedback.play(hui::audio::Cue::focus, 0.96f + 0.03f * static_cast<float>(zone));
        return;
    }
    const int next = index_[zone_] + dx;
    if (next < 0 || next >= row_count(s, zone_))
    {
        feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        return;
    }
    index_[zone_] = next;
    feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(next));
}

void Home::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback)
{
    time_ += dt;
    tab_since_ += dt;
    const HomeTab tab_was = tab_;
    if (adding_)
    {
        const Keyboard::Result result = keys_.update(input, dt, feedback);
        if (result == Keyboard::Result::none || result == Keyboard::Result::emoji)
            return;
        std::string name = keys_.text();
        std::erase_if(name, [](char c) { return c == ' ' || c == '@' || c == '\n'; });
        adding_ = false;
        if (result == Keyboard::Result::send && !name.empty())
        {
            request_.emplace();
            request_->kind = discord::Request::Kind::friend_add;
            request_->content = name;
        }
        return;
    }
    const float target = s.bt.state == "connecting" ? 1.0f : 0.0f;
    badge_open_.target = target;
    badge_open_.update(dt, 14.0f);
    if (settled_at_ != s.now_ms) // the account is a new one
    {
        settle(people(s), people_order_);
        settle(rooms(s), rooms_order_);
        settled_at_ = s.now_ms;
    }
    follow(s.recent, recent_held_, index_[kRecent]);
    follow(s.dms, dm_held_, tab_focus_[static_cast<int>(HomeTab::dms)]);
    for (int z = 0; z < kZones; ++z)
        index_[z] = std::clamp(index_[z], 0, std::max(0, row_count(s, z) - 1));

    if (input.is_pressed(Action::page_next) || input.is_pressed(Action::page_prev))
    {
        const int n = static_cast<int>(HomeTab::count);
        const int step = input.is_pressed(Action::page_next) ? 1 : -1;
        tab_ = static_cast<HomeTab>((static_cast<int>(tab_) + step + n) % n);
        index_[kChips] = static_cast<int>(tab_);
        if (zone_ != kChips)
            zone_ = tab_ == HomeTab::all ? kRooms : kFriends;
        feedback.play(hui::audio::Cue::tab, 1.0f, step * 0.3f);
    }
    if (tab_ != HomeTab::all && zone_ != kChips)
    {
        update_tab(s, input, dt, feedback);
    }
    else if (zone_ == kChips && tab_ != HomeTab::all)
    {
        // On the chips of a tab page: sideways picks a tab, down enters the page.
        if (input.nav == Direction::down)
        {
            zone_ = kFriends; // any zone other than chips means "in the page"
            feedback.play(hui::audio::Cue::focus, 1.0f);
        }
        else if (input.nav == Direction::left || input.nav == Direction::right)
            move(s, input.nav == Direction::left ? -1 : 1, 0, feedback);
        if (input.is_pressed(Action::confirm))
        {
            tab_ = static_cast<HomeTab>(index_[kChips]);
            feedback.play(hui::audio::Cue::tab);
        }
    }
    else
    {
        switch (input.nav)
        {
        case Direction::up:
            move(s, 0, -1, feedback);
            break;
        case Direction::down:
            move(s, 0, 1, feedback);
            break;
        case Direction::left:
            move(s, -1, 0, feedback);
            break;
        case Direction::right:
            move(s, 1, 0, feedback);
            break;
        default:
            break;
        }
        if (input.is_pressed(Action::confirm))
        {
            if (zone_ == kChips)
                tab_ = static_cast<HomeTab>(index_[kChips]);
            else if (zone_ == kRecent && index_[kRecent] < static_cast<int>(s.recent.size()))
            {
                const discord::Conversation &c = s.recent[static_cast<std::size_t>(index_[kRecent])];
                open_ = HomeOpen{c.guild_id, c.channel_id, {}};
            }
            else if (zone_ == kFriends)
            {
                // A friend's face: your DM with them (made first if there is none).
                const std::vector<const discord::User *> people = this->people(s);
                if (index_[kFriends] >= std::min<int>(kFriendsShown, static_cast<int>(people.size())) && !people.empty()) // "+8": all of them
                    show(HomeTab::friends);
                else if (index_[kFriends] < std::min<int>(kFriendsShown, static_cast<int>(people.size())))
                {
                    const discord::User &u = *people[static_cast<std::size_t>(index_[kFriends])];
                    const auto dm = s.dm_by_user.find(u.id);
                    open_ = HomeOpen{"", dm == s.dm_by_user.end() ? std::string() : dm->second, u.id};
                }
            }
            else if (zone_ == kRooms && index_[kRooms] < static_cast<int>(s.live_rooms.size()))
            {
                const discord::Room &room = *rooms(s)[static_cast<std::size_t>(index_[kRooms])];
                open_ = HomeOpen{room.guild_id, room.id, {}, true};
            }
            feedback.play(open_ ? hui::audio::Cue::open : tab_ != tab_was ? hui::audio::Cue::tab : hui::audio::Cue::select);
        }
        if (input.is_pressed(Action::north) && zone_ == kFriends)
            if (const std::vector<const discord::User *> people = this->people(s); index_[kFriends] < std::min<int>(kFriendsShown, static_cast<int>(people.size())))
            {
                person_ = {*people[static_cast<std::size_t>(index_[kFriends])], item_rect(s, kFriends, index_[kFriends])};
                feedback.play(hui::audio::Cue::modal_open);
            }
    }
    recent_held_ = held_at(s.recent, index_[kRecent]);
    dm_held_ = held_at(s.dms, tab_focus_[static_cast<int>(HomeTab::dms)]);
    // Scroll each row so its focused item is fully on screen, with a peek of the next.
    for (int z = kFriends; z < kZones; ++z)
    {
        const float item_x = item_rect(s, z, index_[z]).x + scroll_[z].target;
        const float item_w = item_rect(s, z, index_[z]).w;
        float target = scroll_[z].target;
        if (item_x - target < kMargin)
            target = item_x - kMargin;
        if (item_x - target + item_w > kRight)
            target = item_x + item_w - kRight;
        scroll_[z].target = std::max(0.0f, target);
        if (placed_)
            scroll_[z].update(dt, 17.0f);
        else
            scroll_[z].snap(scroll_[z].target);
    }
    placed_ = true;
    if (tab_ != tab_was)
    {
        tab_since_ = 0.0f;
        const int step = static_cast<int>(tab_) - static_cast<int>(tab_was), last = static_cast<int>(HomeTab::count) - 1;
        tab_way_ = (step > 0) != (std::abs(step) == last) ? 1.0f : -1.0f; // round the end is still the same way
    }
}

// ---- drawing -----------------------------------------------------------------

void Home::draw_header(const discord::Snapshot &s, DrawList &list) const
{
    ui::text(list, ink_.fonts.display, "Home", kMargin, kTitleBaseline, kTitleSize, kText);

    // Tab chips in one pill.
    const Rect first = item_rect(s, kChips, 0);
    const Rect last = item_rect(s, kChips, static_cast<int>(HomeTab::count) - 1);
    list.rounded_rect({first.x - 6.0f, kHeaderY, last.x + last.w - first.x + 12.0f, kHeaderH}, kHeaderH * 0.5f,
                      kRaised);
    for (int i = 0; i < static_cast<int>(HomeTab::count); ++i)
    {
        const Rect r = item_rect(s, kChips, i);
        if (i == 0) // under the names
            list.rounded_rect(motion::to(motion::key("home-tab"), item_rect(s, kChips, static_cast<int>(tab_)), 26.0f), r.h * 0.5f, kRaisedHigh);
        const float on = motion::to(motion::key("home-tab-on", i), static_cast<int>(tab_) == i ? 1.0f : 0.0f);
        const float tx = r.x + 26.0f;
        const float tw = ui::text(list, ink_.fonts.semibold, kTabNames[i], tx, r.cy() + 9.0f, 25.0f, gfx::mix(kDim, kText, on));
        if (const int n = chip_count(s, i); n > 0)
            count_badge(list, ink_, n, tx + tw + 12.0f + count_badge_width(ink_, n), r.cy(), 34.0f, motion::key("home-tab-count", i));
    }

    if (s.remembered) // the account as it was: Discord is not there yet
    {
        const motion::Pop in(list, motion::key("home-connecting"), {1920.0f - kMargin - 218.0f, kHeaderY, 218.0f, kHeaderH});
        list.rounded_rect({1920.0f - kMargin - 218.0f, kHeaderY, 218.0f, kHeaderH}, kHeaderH * 0.5f, kRaised);
        spinner(list, 1920.0f - kMargin - 180.0f, kHeaderY + kHeaderH * 0.5f, 11.0f, time_);
        ui::text(list, ink_.fonts.regular, "Connecting…", 1920.0f - kMargin - 154.0f, kHeaderY + kHeaderH * 0.5f + 9.0f, 24.0f, kText);
        return;
    }
    const float voice_w = voice_pill(list, ink_, s.voice, kHeaderY, kHeaderH, last.x + last.w + 6.0f + 24.0f);
    float right = 1920.0f - kMargin - voice_w - (voice_w > 0.0f ? 16.0f : 0.0f);
    const float overlay_w = overlay_pill(list, ink_, s, right, kHeaderY, kHeaderH);
    right -= overlay_w + (overlay_w > 0.0f ? 16.0f : 0.0f);
    headset_badge(list, ink_, s.bt, right, kHeaderY, kHeaderH, badge_open_.value, time_);
}

// A row's heading, coming in with its row.
template <class Draw> void Home::enter_label(DrawList &list, int order, Draw draw) const
{
    const motion::Enter in(list, order, tab_since_);
    draw();
}

void Home::draw_friends(const discord::Snapshot &s, DrawList &list) const
{
    const std::vector<const discord::User *> people = this->people(s);
    enter_label(list, 0, [&] { row_label(list, ink_, kFriendsLabel, "Friends online", std::to_string(s.friends_online)); });
    if (people.empty())
    {
        ui::text(list, ink_.fonts.regular,
                 s.friends.empty() ? "Friends you add on Discord show up here." : "None of your friends are online.",
                 kMargin, kAvatarCy + 10.0f, kBodySize, kDim);
        return;
    }
    const int shown = std::min<int>(kFriendsShown, static_cast<int>(people.size()));
    for (int i = 0; i < row_count(s, kFriends); ++i)
    {
        const Rect r = item_rect(s, kFriends, i);
        const float cx = r.cx();
        if (r.x > 1920.0f || r.x + r.w < 0.0f)
            continue;
        const motion::Enter in(list, 1 + i, tab_since_, 26.0f, 0.0f);
        if (i >= shown) // the +N chip
        {
            const Rect chip{cx - kAvatarR * 0.82f, kAvatarCy - kAvatarR * 0.82f, kAvatarR * 1.64f, kAvatarR * 1.64f};
            const motion::Lift up(list, motion::key("home-friend", "more"), chip, kAvatarR * 0.82f, zone_ == kFriends && index_[kFriends] == i);
            list.rounded_rect(chip, kAvatarR * 0.82f, kRaised);
            ui::text(list, ink_.fonts.semibold, "+" + std::to_string(s.friends_online - shown), cx, kAvatarCy + 13.0f,
                     38.0f, kText, gfx::Align::center);
            continue;
        }
        const discord::User &u = *people[static_cast<std::size_t>(i)];
        {
            const motion::Lift up(list, motion::key("home-friend", u.id), r.inset(12.0f), kAvatarR, zone_ == kFriends && index_[kFriends] == i);
            avatar(list, ink_, u, cx, kAvatarCy, kAvatarR);
        }
        const float name_y = kAvatarCy + kAvatarR + 46.0f;
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, u.name, kNameSize, kAvatarStep - 16.0f), cx, name_y,
                 kNameSize, kText, gfx::Align::center);
        const std::string status = fit(ink_.fonts.regular, status_line(u), kMetaSize, kAvatarStep - 40.0f);
        const float sw = ink_.fonts.regular.measure(status, kMetaSize);
        const Color dot = u.presence == discord::Presence::idle ? kIdle : kOnline;
        list.circle(cx - sw * 0.5f - 12.0f, name_y + 26.0f, 6.0f, dot);
        ui::text(list, ink_.fonts.regular, status, cx - sw * 0.5f + 2.0f, name_y + 33.0f, kMetaSize, kDim);
    }
}

void Home::draw_rooms(const discord::Snapshot &s, DrawList &list) const
{
    enter_label(list, 3, [&] { row_label(list, ink_, kRoomsLabel, "Live rooms", std::to_string(s.live_rooms.size())); });
    if (s.live_rooms.empty())
    {
        const motion::Enter in(list, 4, tab_since_);
        empty_note(list, ink_, {kMargin, kRoomY, kRowWidth, kRoomH}, "No one is in voice right now",
                   "Rooms with people in them show up here.");
        return;
    }
    const std::vector<const discord::Room *> live = rooms(s);
    for (int i = 0; i < static_cast<int>(live.size()); ++i)
    {
        const Rect r = item_rect(s, kRooms, i);
        if (r.x > 1920.0f || r.x + r.w < 0.0f)
            continue;
        const discord::Room &room = *live[static_cast<std::size_t>(i)];
        const bool focused = zone_ == kRooms && index_[kRooms] == i;
        const motion::Enter in(list, 4 + 2 * i, tab_since_);
        const motion::Lift up(list, motion::key("home-room", room.id), r, kCardRadius, focused);
        room_scene(list, ink_, room.art, r, kCardRadius, room.art_url);
        // Room icon: coral bars in a dark disc.
        list.circle(r.x + 62.0f, r.y + 64.0f, 34.0f, Color::rgb(0x16181d, 0.78f));
        speaking_bars(list, r.x + 62.0f, r.y + 64.0f, 34.0f, kCoral);
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, room.guild_name, 34.0f, r.w - 140.0f),
                 r.x + 112.0f, r.y + 62.0f, 34.0f, kText);
        const std::string sub = room.name + " · " + std::to_string(room.member_count) + " talking";
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, sub, 24.0f, r.w - 140.0f), r.x + 112.0f,
                 r.y + 98.0f, 24.0f, Color::rgb(0xd8dbe2));
        // Who is in it.
        const float ay = r.y + r.h - 54.0f;
        float ax = r.x + 54.0f;
        int drawn = 0;
        for (const std::string &id : room.member_ids)
        {
            if (drawn == 4)
                break;
            if (const discord::User *u = discord::find_user(s, id))
            {
                list.circle(ax, ay, 30.0f, kGround);
                discord::User face = *u;
                face.voice_room.clear(); // no ring inside a room card
                avatar(list, ink_, face, ax, ay, 26.0f, false);
                list.circle(ax + 18.0f, ay + 18.0f, 8.0f, kGround);
                list.circle(ax + 18.0f, ay + 18.0f, 5.5f, kOnline);
                ax += 52.0f;
                ++drawn;
            }
        }
        if (room.member_count > drawn)
        {
            list.circle(ax, ay, 30.0f, Color::rgb(0x16181d, 0.85f));
            ui::text(list, ink_.fonts.semibold, "+" + std::to_string(room.member_count - drawn), ax, ay + 8.0f, 22.0f,
                     kText, gfx::Align::center);
        }
        if (const float shown = motion::to(motion::key("home-join", room.id), focused ? 1.0f : 0.0f, 24.0f); shown > 0.01f)
        {
            list.push_opacity(shown);
            const Rect join{r.x + r.w - 178.0f, ay - 30.0f + 14.0f * (1.0f - shown), 150.0f, 60.0f};
            list.rounded_rect(join, 30.0f, kCoral);
            ui::text(list, ink_.fonts.semibold, "Join", join.cx(), join.cy() + 10.0f, 27.0f, kOnCoral, gfx::Align::center);
            list.pop_opacity();
        }
    }
}

void Home::draw_recent(const discord::Snapshot &s, DrawList &list) const
{
    enter_label(list, 7, [&] {
        row_label(list, ink_, kRecentLabel, "Recent conversations", s.unread_total > 0 ? std::to_string(s.unread_total) + " unread" : std::string(), true);
    });
    for (int i = 0; i < static_cast<int>(s.recent.size()); ++i)
    {
        const Rect r = item_rect(s, kRecent, i);
        if (r.x > 1920.0f || r.x + r.w < 0.0f)
            continue;
        const discord::Conversation &c = s.recent[static_cast<std::size_t>(i)];
        const motion::Enter in(list, 8 + i, tab_since_);
        const motion::Lift up(list, motion::key("home-recent", c.channel_id), r, 16.0f, zone_ == kRecent && index_[kRecent] == i);
        list.rounded_rect(r, 16.0f, c.mention ? kMentionTint : kRaised);
        const float icx = r.x + 54.0f;
        const float icy = r.cy();
        const discord::User *person = c.guild_id.empty() ? discord::find_user(s, c.user_id) : nullptr;
        if (person)
        {
            discord::User face = *person;
            face.voice_room.clear();
            avatar(list, ink_, face, icx, icy, 32.0f, false);
        }
        else
        {
            list.circle(icx, icy, 32.0f, c.mention ? kMentionDisc : kRaisedHigh);
            ui::text(list, ink_.fonts.semibold, c.mention ? "@" : "#", icx, icy + 13.0f, 38.0f,
                     c.mention ? kCoral : kText, gfx::Align::center);
        }
        const float tx = r.x + 102.0f;
        const std::string when = ago(s.now_ms, c.time_ms);
        const float when_w = ink_.fonts.regular.measure(when, 19.0f);
        ui::text(list, ink_.fonts.regular, when, r.x + r.w - 22.0f, r.y + 44.0f, 19.0f, kDim, gfx::Align::right);
        const std::string &title = c.title;
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, title, 25.0f, r.w - 102.0f - when_w - 34.0f), tx,
                 r.y + 46.0f, 25.0f, kText);
        float badge_w = 0.0f;
        if (c.unread > 0)
            badge_w = count_badge(list, ink_, c.unread, r.x + r.w - 22.0f, r.y + 84.0f, 36.0f, motion::key("home-unread", c.channel_id)) + 12.0f;
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, c.preview, 23.0f, r.w - 102.0f - 22.0f - badge_w), tx,
                 r.y + 92.0f, 23.0f, Color::rgb(0xc9cdd6));
    }
}

void Home::draw(const discord::Snapshot &s, DrawList &list) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kGround);
    draw_header(s, list);
    if (tab_ == HomeTab::all)
    {
        draw_friends(s, list);
        draw_rooms(s, list);
        draw_recent(s, list);
    }
    else
    {
        draw_tab(s, list);
    }

    // The focus outline glides over everything.
    const bool in_tab = tab_ != HomeTab::all && zone_ != kChips;
    Rect f = in_tab ? tab_focus_rect(s) : item_rect(s, zone_, index_[zone_]);
    motion::Scrolled scroll;
    if (in_tab)
    {
        scroll = {motion::key("home-page", static_cast<int>(tab_)), 0.0f, tab_scroll_[static_cast<int>(tab_)].whole()};
        if (tab_ == HomeTab::servers)
            f = motion::lifted(f);
    }
    else if (zone_ != kChips)
    {
        scroll = {motion::key("home-row", zone_), scroll_[zone_].whole(), 0.0f};
        if (zone_ != kRooms || !s.live_rooms.empty())
            f = motion::lifted(f);
    }
    float radius = kCardRadius + 4.0f;
    if ((tab_ == HomeTab::mentions || tab_ == HomeTab::dms) && zone_ != kChips)
        radius = 20.0f;
    else if (tab_ == HomeTab::friends && zone_ != kChips && tab_focus_[static_cast<int>(tab_)] == 0) // Add friend
        radius = f.h * 0.5f;
    else if (zone_ == kFriends && tab_ == HomeTab::all)
        radius = f.w * 0.5f;
    else if (zone_ == kChips)
        radius = f.h * 0.5f;
    if (in_tab)
        list.push_clip(kPage); // on its way it stays in the list, as the cards do
    focus_outline(list, f, radius, 1.0f, scroll);
    if (in_tab)
        list.pop_clip();

    ui::Hint hints[6] = {
        {ui::Button::cross, "Select"},
        {ui::Button::circle, hui::g_leave_to != nullptr ? hui::g_leave_to : "Quit"},
        {ui::Button::l1, "Tabs", ui::Button::r1},
        {ui::Button::options, "Settings"},
    };
    int count = 4;
    if (s.voice.active())
        hints[count++] = {ui::Button::square, "Voice"};
    if (zone_ == kFriends && (tab_ == HomeTab::friends || tab_ == HomeTab::all || tab_ == HomeTab::dms))
        hints[count++] = {ui::Button::triangle, "Options"};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, count, kRight, true, layout);
    if (adding_)
        keys_.draw(list);
}

} // namespace screens
