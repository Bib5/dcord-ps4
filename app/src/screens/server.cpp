// ps5-discord - A server's own page, between the Servers tab and its chat.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
//   - a header with its icon, name and size, and the voice pill;
//   - its banner (or invite splash, else art);
//   - Voice rooms: who is in each, and Cross joins one;
//   - Text channels: by latest activity, with unread counts and the last line
//     when its history is already loaded.
// Up/Down pick the row, Left/Right walk it, Cross opens a channel.

#include "screens/server.hpp"

#include <algorithm>
#include <optional>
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
#ifdef DCORD_PS4
constexpr float kPeopleW = 400.0f, kPeopleGap = 30.0f; // the members, at the right
#else
constexpr float kPeopleW = 0.0f, kPeopleGap = 0.0f;
#endif
constexpr float kRowWidth = kRight - kMargin - kPeopleW - kPeopleGap;
constexpr float kGap = 22.0f;

constexpr float kIconR = 58.0f;
constexpr float kIconCy = 96.0f;
constexpr float kBannerY = 184.0f;
constexpr float kBannerH = 296.0f;
constexpr float kRoomsLabel = 540.0f;
constexpr float kRoomY = 562.0f;
constexpr float kRoomW = 560.0f;
constexpr float kRoomH = 210.0f;
constexpr float kChannelsLabel = 836.0f;
constexpr float kChannelY = 858.0f;
constexpr float kChannelW = 420.0f;
constexpr float kChannelH = 120.0f;

} // namespace

void Server::open(const std::string &guild_id)
{
    if (guild_id != guild_id_)
    {
        index_ = {};
        for (hui::tween::Spring &s : scroll_)
            s.snap(0.0f);
        zone_ = kChannels;
    }
    in_members_ = false;
    guild_id_ = guild_id;
}

const discord::Guild *Server::find(const discord::Snapshot &s) const
{
    for (const discord::Guild &g : s.guilds)
        if (g.id == guild_id_)
            return &g;
    return nullptr;
}

std::vector<const discord::Channel *> Server::channels(const discord::Guild &g) const
{
    std::vector<const discord::Channel *> out;
    for (const discord::Channel &c : g.channels)
        if (c.kind != discord::ChannelKind::voice)
            out.push_back(&c);
    std::stable_sort(out.begin(), out.end(), [](auto *a, auto *b) { return a->last_ms > b->last_ms; });
    return out;
}

std::vector<const discord::Room *> Server::rooms(const discord::Guild &g) const
{
    std::vector<const discord::Room *> out;
    for (const discord::Room &r : g.rooms)
        out.push_back(&r);
    std::stable_sort(out.begin(), out.end(), [](auto *a, auto *b) { return a->member_count > b->member_count; });
    return out;
}

int Server::count(const discord::Guild &g, int zone) const
{
    return zone == kRooms ? static_cast<int>(g.rooms.size()) : static_cast<int>(channels(g).size());
}

std::string Server::focused(const discord::Snapshot &s) const
{
    const discord::Guild *g = find(s);
    const auto at = static_cast<std::size_t>(index_[kChannels]);
    const std::vector<const discord::Channel *> all = g && zone_ == kChannels ? channels(*g) : std::vector<const discord::Channel *>{};
    return at < all.size() ? all[at]->id : std::string();
}

Rect Server::item_rect(int zone, int index) const
{
    const float w = zone == kRooms ? kRoomW : kChannelW;
    const float x = kMargin + static_cast<float>(index) * (w + kGap) - scroll_[static_cast<std::size_t>(zone)].whole();
    return zone == kRooms ? Rect{x, kRoomY, w, kRoomH} : Rect{x, kChannelY, w, kChannelH};
}

bool Server::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                    std::vector<discord::Request> &requests)
{
    const discord::Guild *g = find(s);
#ifdef DCORD_PS4
    // The members of its first text channel: who sees that one sees the server.
    const auto first = g ? std::find_if(g->channels.begin(), g->channels.end(), [](const discord::Channel &c) { return c.kind != discord::ChannelKind::voice; })
                         : std::vector<discord::Channel>::const_iterator{};
    if (g && first != g->channels.end())
        members_.open(guild_id_, first->id, requests);
    if (g && in_members_)
    {
        if (input.is_pressed(Action::back) || input.is_pressed(Action::north) || input.nav == Direction::left)
        {
            in_members_ = false;
            feedback.play(hui::audio::Cue::focus);
        }
        else
            person_ = members_.update(s, input, feedback, requests);
        return true;
    }
    if (g && input.is_pressed(Action::north))
    {
        in_members_ = true;
        feedback.play(hui::audio::Cue::focus);
        return true;
    }
#endif
    if (!g || input.is_pressed(Action::back))
    {
        feedback.play(hui::audio::Cue::back);
        return false; // also when the server is gone (left, or removed)
    }
    if (count(*g, zone_) == 0)
        zone_ = count(*g, kChannels) > 0 ? kChannels : kRooms;
    int &index = index_[static_cast<std::size_t>(zone_)];
    const int n = count(*g, zone_);
    index = std::clamp(index, 0, std::max(0, n - 1));

    if (input.nav == Direction::left || input.nav == Direction::right)
    {
        const int next = index + (input.nav == Direction::right ? 1 : -1);
        if (next >= 0 && next < n)
        {
            index = next;
            feedback.play(hui::audio::Cue::focus, input.nav == Direction::right ? 1.02f : 0.98f);
        }
        else if (kPeopleW > 0.0f && input.nav == Direction::right) // past the last card: the members
        {
            in_members_ = true;
            feedback.play(hui::audio::Cue::focus);
        }
        else
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
    }
    else if (input.nav == Direction::up || input.nav == Direction::down)
    {
        const int want = input.nav == Direction::up ? kRooms : kChannels;
        if (want != zone_ && count(*g, want) > 0)
        {
            zone_ = want;
            feedback.play(hui::audio::Cue::focus);
        }
        else
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
    }
    if (input.is_pressed(Action::confirm) && n > 0)
    {
        if (zone_ == kChannels)
        {
            open_ = channels(*g)[static_cast<std::size_t>(index_[kChannels])]->id;
            feedback.play(hui::audio::Cue::open);
        }
        else
        {
            room_ = rooms(*g)[static_cast<std::size_t>(index_[kRooms])]->id;
            feedback.play(hui::audio::Cue::open);
        }
    }

    // Each row scrolls to keep its focused card on screen.
    for (int z = 0; z < kZones; ++z)
    {
        hui::tween::Spring &scroll = scroll_[static_cast<std::size_t>(z)];
        const float w = z == kRooms ? kRoomW : kChannelW;
        const float x = static_cast<float>(index_[static_cast<std::size_t>(z)]) * (w + kGap);
        if (x - scroll.target < 0.0f)
            scroll.target = x;
        if (x + w - scroll.target > kRowWidth)
            scroll.target = x + w - kRowWidth;
        scroll.update(dt, 17.0f);
    }
    return true;
}

void Server::draw(const discord::Snapshot &s, DrawList &list) const
{
    const discord::Guild *g = find(s);
    if (!g)
        return;

    std::optional<motion::Enter> part(std::in_place, list, 0);
    // Header.
    art_circle(list, ink_, g->art, initial(g->name), kMargin + kIconR, kIconCy, kIconR, g->icon_url);
    list.ring(kMargin + kIconR, kIconCy, kIconR + 3.0f, 3.0f, kLine);
    const float tx = kMargin + kIconR * 2.0f + 32.0f;
    const float title_w = s.voice.active() ? 1000.0f : 1600.0f;
    ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, g->name, 60.0f, title_w), tx, kIconCy - 4.0f, 60.0f, kText);
    const std::vector<const discord::Channel *> chans = channels(*g);
    std::string sub = compact(g->members) + " members";
    if (g->unread > 0)
        sub += " · " + std::to_string(g->unread) + " mentions";
    ui::text(list, ink_.fonts.regular, sub, tx, kIconCy + 44.0f, 27.0f, kDim);
    voice_dock(list, ink_, s, 46.0f, 64.0f, kRight);

    // Banner.
    part.emplace(list, 1);
    const Rect banner{kMargin, kBannerY, kRowWidth, kBannerH};
    scene(list, ink_, g->art, banner, kCardRadius, g->banner_url);
    list.gradient_rect({banner.x, banner.y + banner.h * 0.55f, banner.w, banner.h * 0.45f}, kCardRadius,
                       Color::rgb(0x16181d, 0.0f), Color::rgb(0x16181d, 0.45f));

    // Voice rooms.
    part.emplace(list, 3);
    row_label(list, ink_, kRoomsLabel, "Voice rooms", std::to_string(g->rooms.size()));
    if (g->rooms.empty())
        empty_note(list, ink_, {kMargin, kRoomY, kRowWidth, kRoomH}, "No voice rooms you can see",
                   "Rooms you can join show up here.");
    part.reset();
    const std::vector<const discord::Room *> rs = rooms(*g);
    LateOutline late;
    for (int i = 0; i < static_cast<int>(rs.size()); ++i)
    {
        const Rect r = item_rect(kRooms, i);
        if (r.x > 1920.0f || r.x + r.w < 0.0f)
            continue;
        const discord::Room &room = *rs[static_cast<std::size_t>(i)];
        const bool focused = zone_ == kRooms && index_[kRooms] == i && !in_members_;
        const bool empty = room.member_count == 0;
        const motion::Enter coming(list, 4 + i);
        std::optional<motion::Lift> up(std::in_place, list, motion::key("server-room", room.id), r, kCardRadius, focused);
        if (empty)
            list.push_opacity(0.55f);
        room_scene(list, ink_, room.art, r, kCardRadius, room.art_url);
        list.circle(r.x + 58.0f, r.y + 58.0f, 32.0f, Color::rgb(0x16181d, 0.8f));
        speaking_bars(list, r.x + 58.0f, r.y + 58.0f, 30.0f, empty ? kDim : kCoral);
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, room.name, 32.0f, r.w - 130.0f), r.x + 106.0f,
                 r.y + 56.0f, 32.0f, kText);
        // Who is in it; who is talking needs the voice connection itself.
        const std::string in = empty ? std::string("Empty") : std::to_string(room.member_count) + " in room";
        ui::text(list, ink_.fonts.regular, in, r.x + 106.0f, r.y + 90.0f, 24.0f, Color::rgb(0xd8dbe2));
        const float ay = r.y + r.h - 50.0f;
        float ax = r.x + 52.0f;
        int drawn = 0;
        for (const std::string &id : room.member_ids)
        {
            if (drawn == 4)
                break;
            if (const discord::User *u = discord::find_user(s, id))
            {
                list.circle(ax, ay, 30.0f, kGround);
                discord::User face = *u;
                face.voice_room.clear();
                avatar(list, ink_, face, ax, ay, 26.0f, false);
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
        if (const float shown = motion::to(motion::key("server-join", room.id), focused ? 1.0f : 0.0f, 24.0f); shown > 0.01f)
        {
            // Cross joins the focused room; the room's own screen follows it.
            list.push_opacity(shown);
            const bool here = s.voice.active() && s.voice.channel_id == room.id;
            const Rect join{r.x + r.w - 236.0f, ay - 28.0f + 14.0f * (1.0f - shown), 208.0f, 56.0f};
            list.rounded_rect(join, 28.0f, Color::rgb(0x16181d, 0.85f));
            ui::text(list, ink_.fonts.semibold, here ? "In call" : "Join", join.cx(), join.cy() + 9.0f, 24.0f,
                     here ? kOnline : kText, gfx::Align::center);
            list.pop_opacity();
        }
        if (empty)
            list.pop_opacity();
        up.reset();
        if (focused)
            late = {motion::lifted(r), kCardRadius + 4.0f, 1.0f, {motion::key("server-row", kRooms), scroll_[kRooms].whole(), 0.0f}};
    }

    // Text channels.
    part.emplace(list, 6);
    row_label(list, ink_, kChannelsLabel, "Text channels", std::to_string(chans.size()));
    part.reset();
    for (int i = 0; i < static_cast<int>(chans.size()); ++i)
    {
        const Rect r = item_rect(kChannels, i);
        if (r.x > 1920.0f || r.x + r.w < 0.0f)
            continue;
        const discord::Channel &c = *chans[static_cast<std::size_t>(i)];
        const bool focused = zone_ == kChannels && index_[kChannels] == i && !in_members_;
        const motion::Enter in(list, 7 + i);
        std::optional<motion::Lift> up(std::in_place, list, motion::key("server-channel", c.id), r, 16.0f, focused);
        list.rounded_rect(r, 16.0f, c.mentioned ? kMentionTint : kRaised);
        const float icx = r.x + 52.0f, icy = r.cy();
        list.circle(icx, icy, 30.0f, c.mentioned ? kMentionDisc : kRaisedHigh);
        ui::text(list, ink_.fonts.semibold, c.mentioned ? "@" : "#", icx, icy + 13.0f, 36.0f, c.mentioned ? kCoral : kText,
                 gfx::Align::center);
        const float x = r.x + 98.0f;
        const std::string when = c.last_ms > 0 ? ago(s.now_ms, c.last_ms) : std::string();
        const float when_w = ink_.fonts.regular.measure(when, 19.0f);
        ui::text(list, ink_.fonts.regular, when, r.x + r.w - 20.0f, r.y + 44.0f, 19.0f, kDim, gfx::Align::right);
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, c.name, 25.0f, r.w - 98.0f - when_w - 32.0f), x,
                 r.y + 46.0f, 25.0f, c.has_unread || c.mentioned ? kText : kDim);
        // The last line when its history is loaded, else what the channel is for.
        std::string line = c.topic.empty() ? c.category : c.topic;
        if (const auto it = s.messages.find(c.id); it != s.messages.end() && it->second && !it->second->empty())
        {
            const discord::Message &m = it->second->back();
            const discord::User *u = discord::find_user(s, m.author_id);
            line = (u ? u->name : m.author_name) + ": " + discord::preview_text(m);
        }
        for (char &ch : line)
            if (ch == '\n')
                ch = ' ';
        float badge_w = 0.0f;
        if (c.unread > 0)
            badge_w = count_badge(list, ink_, c.unread, r.x + r.w - 20.0f, r.y + 84.0f, 34.0f, motion::key("server-unread", c.id)) + 12.0f;
        else if (c.has_unread)
        {
            list.circle(r.x + r.w - 30.0f, r.y + 84.0f, 6.0f, kText);
            badge_w = 28.0f;
        }
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 22.0f, r.w - 98.0f - 20.0f - badge_w), x,
                 r.y + 90.0f, 22.0f, Color::rgb(0xc9cdd6));
        up.reset();
        if (focused)
            late = {motion::lifted(r), 20.0f, 1.0f, {motion::key("server-row", kChannels), scroll_[kChannels].whole(), 0.0f}};
    }
    late.draw(list);

#ifdef DCORD_PS4
    // The rows slide under the members' column.
    list.rounded_rect({kMargin + kRowWidth + 8.0f, kBannerY - 20.0f, 1920.0f, 1000.0f - kBannerY + 20.0f}, 0.0f, kGround);
    members_.draw(s, list, {kRight - kPeopleW, kBannerY, kPeopleW, kChannelY + kChannelH - kBannerY}, in_members_);
#endif
    ui::Hint hints[4] = {{ui::Button::cross, in_members_ ? "Profile" : "Select"}, {ui::Button::circle, "Back"}};
    int count = 2;
#ifdef DCORD_PS4
    hints[count++] = {ui::Button::triangle, in_members_ ? "Channels" : "Members"};
#endif
    if (s.voice.active())
        hints[count++] = {ui::Button::square, "Voice"};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, count, kRight, true, layout);
}

} // namespace screens
