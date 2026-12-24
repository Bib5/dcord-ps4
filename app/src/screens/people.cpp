// ps5-discord - A server's members, and anyone's profile.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/people.hpp"

#include <optional>
#include <algorithm>

#include "discord/sample.hpp"
#include "core/tween.hpp"
#include "screens/embed.hpp"
#include "screens/rich_text.hpp"
#include "screens/style.hpp"
#include "ui/glyphs.hpp"

namespace screens
{

using namespace style;
namespace gfx = hui::gfx;
namespace ui = hui::ui;
using hui::Action;
using hui::Direction;
using Row = discord::MemberRow;

namespace
{

constexpr float kGroupH = 52.0f, kMemberH = 64.0f;
float height_of(const Row &r)
{
    return r.kind == Row::Kind::group ? kGroupH : kMemberH;
}

Color role_color(std::uint32_t color, Color fallback)
{
    return color != 0 ? Color::rgb(color) : fallback;
}

} // namespace

void Members::open(const std::string &guild_id, const std::string &channel_id, std::vector<discord::Request> &requests)
{
    if (guild_id == guild_id_ && channel_id == channel_id_)
        return;
    guild_id_ = guild_id, channel_id_ = channel_id;
    focus_ = asked_ = 0;
    scroll_ = 0.0f;
    discord::Request r;
    r.kind = discord::Request::Kind::members;
    r.guild_id = guild_id, r.channel_id = channel_id;
    requests.push_back(r);
}

void Members::close(std::vector<discord::Request> &requests)
{
    if (guild_id_.empty())
        return;
    guild_id_.clear(), channel_id_.clear();
    discord::Request r;
    r.kind = discord::Request::Kind::members;
    requests.push_back(r);
}

const discord::MemberList *Members::rows(const discord::Snapshot &s) const
{
    return s.members && s.members->guild_id == guild_id_ && !s.members->rows.empty() ? s.members.get() : nullptr;
}

std::optional<discord::User> Members::update(const discord::Snapshot &s, const hui::InputFrame &input, ui::Feedback &feedback,
                                             std::vector<discord::Request> &requests)
{
    const discord::MemberList *l = rows(s);
    if (l == nullptr)
        return std::nullopt;
    const int n = static_cast<int>(l->rows.size());
    const auto person = [&](int i) { return l->rows[static_cast<std::size_t>(i)].kind != Row::Kind::group; };
    focus_ = std::clamp(focus_, 0, n - 1);
    while (focus_ + 1 < n && !person(focus_)) // a heading takes no focus
        ++focus_;
    if (input.nav == Direction::up || input.nav == Direction::down || input.is_pressed(Action::page_next) || input.is_pressed(Action::page_prev))
    {
        const bool down = input.nav == Direction::down || input.is_pressed(Action::page_next);
        int steps = input.nav == Direction::none ? 10 : 1, at = focus_;
        for (int next = at + (down ? 1 : -1); next >= 0 && next < n && steps > 0; next += down ? 1 : -1)
            if (person(next))
                at = next, --steps;
        feedback.play(at != focus_ ? hui::audio::Cue::focus : hui::audio::Cue::error, 1.0f, 0.0f, at != focus_ ? 1.0f : 0.5f);
        focus_ = at;
    }
    if (focus_ > asked_ + 20 || focus_ + 20 < asked_) // more rows come as we go down
    {
        asked_ = focus_;
        discord::Request r;
        r.kind = discord::Request::Kind::members;
        r.guild_id = guild_id_, r.channel_id = channel_id_, r.value = focus_;
        requests.push_back(r);
    }
    float top = 0.0f;
    for (int i = 0; i < focus_; ++i)
        top += height_of(l->rows[static_cast<std::size_t>(i)]);
    const float above = focus_ > 0 && !person(focus_ - 1) ? kGroupH : 0.0f; // its heading stays in sight
    scroll_ = std::clamp(scroll_, std::max(0.0f, top + kMemberH + 12.0f - view_), std::max(0.0f, top - above));
    const Row &at = l->rows[static_cast<std::size_t>(focus_)];
    if (input.is_pressed(Action::confirm) && at.kind == Row::Kind::member)
    {
        feedback.play(hui::audio::Cue::open);
        return at.user;
    }
    return std::nullopt;
}

void Members::draw(const discord::Snapshot &s, DrawList &list, const Rect &area, bool focused) const
{
    list.rounded_rect(area, 24.0f, kRaised);
    const discord::MemberList *l = rows(s);
    ui::text(list, ink_.fonts.display, "Members", area.x + 26.0f, area.y + 54.0f, 32.0f, kText);
    if (l != nullptr)
        ui::text(list, ink_.fonts.regular, compact(l->online) + " online", area.x + area.w - 26.0f, area.y + 52.0f, 21.0f, kDim, gfx::Align::right);
    const Rect body{area.x, area.y + 78.0f, area.w, area.h - 90.0f};
    view_ = body.h;
    list.push_clip(body);
    const float scroll = motion::to(motion::key("members-scroll", guild_id_), scroll_, 20.0f);
    const float since = 0.7f * motion::since(motion::key("members-in", guild_id_, l != nullptr ? 2 : 1), 0.7f);
    float y = body.y - scroll;
    int order = 0;
    const int n = l != nullptr ? static_cast<int>(l->rows.size()) : 12; // empty places while it loads
    for (int i = 0; i < n && y < body.y + body.h; ++i)
    {
        static const Row kLoading;
        const Row &r = l != nullptr ? l->rows[static_cast<std::size_t>(i)] : kLoading;
        const float h = height_of(r);
        if (y + h > body.y)
        {
            const float cy = y + h * 0.5f;
            const motion::Enter in(list, order++, since, 30.0f, 0.0f);
            if (r.kind == Row::Kind::group)
                ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, r.name + " \xE2\x80\x94 " + std::to_string(r.count), 20.0f, area.w - 52.0f),
                         area.x + 26.0f, y + h - 12.0f, 20.0f, kDim);
            else if (r.kind == Row::Kind::loading)
            {
                list.circle(area.x + 50.0f, cy, 22.0f, kRaisedHigh);
                list.rounded_rect({area.x + 86.0f, cy - 9.0f, 120.0f + static_cast<float>(i * 37 % 90), 18.0f}, 9.0f, kRaisedHigh);
            }
            else
            {
                const bool away = r.user.presence == discord::Presence::offline;
                const Rect row{area.x + 12.0f, y + 3.0f, area.w - 24.0f, h - 6.0f};
                if (focused && i == focus_)
                    list.rounded_rect(row, 14.0f, kRaisedHigh);
                if (away)
                    list.push_opacity(0.5f);
                discord::User face = r.user;
                face.activity.clear();
                avatar(list, ink_, face, area.x + 50.0f, cy, 22.0f, !away);
                const float x = area.x + 86.0f, w = area.w - 86.0f - 24.0f, tag = r.bot ? 58.0f : 0.0f;
                const bool two = !r.user.activity.empty();
                const std::string name = fit(ink_.fonts.semibold, r.name, 23.0f, w - tag);
                const float nw = ui::text(list, ink_.fonts.semibold, name, x, cy + (two ? -3.0f : 8.0f), 23.0f, role_color(r.color, kText));
                if (r.bot)
                {
                    list.rounded_rect({x + nw + 8.0f, cy + (two ? -21.0f : -10.0f), 46.0f, 22.0f}, 4.0f, Color::rgb(0x5865f2));
                    ui::text(list, ink_.fonts.semibold, "APP", x + nw + 31.0f, cy + (two ? -4.0f : 7.0f), 16.0f, kText, gfx::Align::center);
                }
                if (two)
                    ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, r.user.activity, 18.0f, w), x, cy + 20.0f, 18.0f, kDim);
                if (away)
                    list.pop_opacity();
                if (focused && i == focus_)
                    focus_outline(list, row, 14.0f, 1.0f, {motion::key("members", guild_id_), 0.0f, scroll});
            }
        }
        y += h;
    }
    list.pop_clip();
}

// ---- the profile

void ProfileCard::open(const discord::User &known, const std::string &guild_id, std::vector<discord::Request> &requests)
{
    user_ = known;
    last_ = known.id;
    guild_id_ = guild_id;
    discord::Request r;
    r.kind = discord::Request::Kind::profile;
    r.user_id = known.id, r.guild_id = guild_id;
    requests.push_back(r);
}

std::optional<ProfileCard::Ask> ProfileCard::update(const discord::Snapshot &s, const hui::InputFrame &input, ui::Feedback &feedback)
{
    const bool me = user_.id == s.me.id;
    std::optional<Ask> out;
    if (input.is_pressed(Action::confirm) && !me)
        out = Ask::message;
    else if (input.is_pressed(Action::west) && !me)
        out = Ask::call;
    else if (input.is_pressed(Action::north) && !me)
    {
        feedback.play(hui::audio::Cue::modal_open);
        return Ask::more; // the card stays under it
    }
    if (out)
    {
        feedback.play(hui::audio::Cue::select);
        close();
    }
    else if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
    {
        feedback.play(hui::audio::Cue::modal_close);
        close();
    }
    return out;
}

void ProfileCard::draw(const discord::Snapshot &s, DrawList &list, float time) const
{
    if (!active())
        return;
    const discord::Profile *p = s.profile && s.profile->id == user_.id && s.profile->guild_id == guild_id_ ? s.profile.get() : nullptr;
    const bool ready = p != nullptr && p->state == discord::Profile::State::ready;
    const Rect card{420.0f, 90.0f, 1080.0f, 880.0f};
    const motion::Pop in(list, motion::key("profile", user_.id), card, 0.72f);
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);

    // The banner: their picture, else their colour. Its lower corners are the card's own.
    const Rect banner{card.x, card.y, card.w, 280.0f};
    const Color plain = ready && p->has_accent ? Color::rgb(p->accent) : kRaisedHigh;
    list.rounded_rect(banner, 28.0f, plain);
    list.rounded_rect({banner.x, banner.y + 40.0f, banner.w, banner.h - 40.0f}, 0.0f, plain);
    if (ready && !p->banner_url.empty() && ink_.art.remote)
        if (const hui::app::ArtSet::Remote pic = picture_of(ink_, p->banner_url, true, banner.w, banner.h); pic.texture != 0 && pic.w > 0 && pic.h > 0)
        {
            const float want = banner.w / banner.h, have = static_cast<float>(pic.w) / static_cast<float>(pic.h);
            const float u = have > want ? want / have : 1.0f, v = have > want ? 1.0f : have / want;
            const Rect uv{(1.0f - u) * 0.5f, (1.0f - v) * 0.5f, u, v};
            list.image(pic.texture, banner, uv, Color::rgb(0xffffff), 28.0f);
            const float k = 40.0f / banner.h; // straight at the bottom
            list.image(pic.texture, {banner.x, banner.y + banner.h - 40.0f, banner.w, 40.0f}, {uv.x, uv.y + uv.h * (1.0f - k), uv.w, uv.h * k},
                       Color::rgb(0xffffff));
        }

    const float left = card.x + 48.0f;
    discord::User face = user_;
    if (ready && !p->avatar_url.empty())
        face.avatar_url = p->avatar_url;
    face.voice_room.clear();
    list.circle(left + 84.0f, banner.y + banner.h, 94.0f, kRaised);
    avatar(list, ink_, face, left + 84.0f, banner.y + banner.h, 84.0f);

    // Badges, at the right of the picture.
    if (ready)
    {
        float x = card.x + card.w - 40.0f;
        for (auto b = p->badges.rbegin(); b != p->badges.rend(); ++b)
        {
            x -= 40.0f;
            if (const hui::app::ArtSet::Remote pic = ink_.art.remote ? ink_.art.remote(b->url) : hui::app::ArtSet::Remote{}; pic.texture != 0)
                list.image(pic.texture, {x, banner.y + banner.h + 22.0f, 34.0f, 34.0f}, gfx::kFullUv, Color::rgb(0xffffff));
            else
                list.circle(x + 17.0f, banner.y + banner.h + 39.0f, 14.0f, kRaisedHigh);
        }
    }
    float y = banner.y + banner.h + 150.0f;
    const std::string name = ready && !p->name.empty() ? p->name : user_.name;
    const float column = 590.0f;
    const float nw = ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, name, 46.0f, column - (ready && p->bot ? 90.0f : 0.0f)), left, y, 46.0f, kText);
    if (ready && p->bot)
    {
        list.rounded_rect({left + nw + 16.0f, y - 30.0f, 64.0f, 32.0f}, 6.0f, Color::rgb(0x5865f2));
        ui::text(list, ink_.fonts.semibold, "APP", left + nw + 48.0f, y - 6.0f, 22.0f, kText, gfx::Align::center);
    }
    y += 42.0f;
    if (ready)
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, p->username + (p->pronouns.empty() ? "" : "  ·  " + p->pronouns), 26.0f, column), left, y, 26.0f, kDim);
    y += 44.0f;
    if (!user_.activity.empty())
    {
        ui::paragraph(list, ink_.fonts.regular, user_.activity, left, y, 25.0f, column, 34.0f, kText, 2, gfx::Align::left);
        y += 34.0f * static_cast<float>(std::min<std::size_t>(2, ink_.fonts.regular.font->wrap(user_.activity, 25.0f, column).size())) + 14.0f;
    }
    if (p == nullptr)
        spinner(list, left + column * 0.5f, y + 90.0f, 34.0f, time);
    else if (!ready)
        ui::paragraph(list, ink_.fonts.regular, p->why.empty() ? "Discord did not give this profile." : p->why, left, y + 10.0f, 26.0f, column, 36.0f, kDim, 3,
                      gfx::Align::left);

    const auto heading = [&](const char *text, float x, float at) { ui::text(list, ink_.fonts.semibold, text, x, at, 21.0f, kDim); };
    if (ready && p->bio)
    {
        heading("About me", left, y);
        list.push_clip({left - 6.0f, y + 6.0f, column + 12.0f, card.y + card.h - 96.0f - y});
        TextLook look;
        look.size = 25.0f, look.line = 35.0f, look.k = 25.0f / 16.0f;
        draw_rich(list, ink_, *lay_out(ink_, *p->bio, column, look, s.now_ms, s.utc_offset_minutes), left, y + 14.0f, true);
        list.pop_clip();
    }

    // The right column: since when, their roles, what we have in common.
    if (ready)
    {
        const float x = left + column + 50.0f, w = card.x + card.w - 40.0f - x;
        float at = banner.y + banner.h + 112.0f;
        heading("Member since", x, at);
        const auto day = [&](std::int64_t ms) { return discord::time_text(ms / 1000, 'D', s.now_ms, s.utc_offset_minutes); };
        ui::text(list, ink_.fonts.regular, "Discord: " + day(p->created_ms), x, at + 34.0f, 23.0f, kText);
        at += 66.0f;
        if (p->joined_ms != 0)
        {
            ui::text(list, ink_.fonts.regular, "This server: " + day(p->joined_ms), x, at, 23.0f, kText);
            at += 34.0f;
        }
        at += 24.0f;
        if (!p->roles.empty())
        {
            heading("Roles", x, at);
            at += 16.0f;
            float rx = x;
            int row = 0;
            // The card ends above its buttons; what we have in common comes after the roles.
            const bool common = user_.id != s.me.id && (!p->mutual_guilds.empty() || p->mutual_friends > 0);
            const int most = std::max(1, static_cast<int>((card.y + card.h - 96.0f - (common ? 62.0f : 0.0f) - 34.0f - at) / 46.0f));
            for (std::size_t i = 0; i < p->roles.size(); ++i)
            {
                const std::string text = fit(ink_.fonts.regular, p->roles[i].name, 20.0f, w - 50.0f);
                const float pw = ink_.fonts.regular.measure(text, 20.0f) + 44.0f;
                if (rx > x && rx + pw > x + w)
                {
                    if (++row == most)
                    {
                        ui::text(list, ink_.fonts.regular, "+" + std::to_string(p->roles.size() - i), x, at + 70.0f, 20.0f, kDim);
                        at += 34.0f;
                        break;
                    }
                    rx = x, at += 46.0f;
                }
                list.rounded_rect({rx, at, pw, 38.0f}, 10.0f, kRaisedHigh);
                list.circle(rx + 19.0f, at + 19.0f, 7.0f, role_color(p->roles[i].color, kDim));
                ui::text(list, ink_.fonts.regular, text, rx + 34.0f, at + 26.0f, 20.0f, kText);
                rx += pw + 8.0f;
            }
            at += 38.0f + 44.0f;
        }
        if (user_.id != s.me.id && (!p->mutual_guilds.empty() || p->mutual_friends > 0))
        {
            const std::string friends = p->mutual_friends > 0 ? std::to_string(p->mutual_friends) + (p->mutual_friends == 1 ? " friend" : " friends") : "";
            const std::string servers = !p->mutual_guilds.empty() ? std::to_string(p->mutual_guilds.size()) + (p->mutual_guilds.size() == 1 ? " server" : " servers") : "";
            heading("In common", x, at);
            ui::text(list, ink_.fonts.regular, servers + (servers.empty() || friends.empty() ? "" : "  ·  ") + friends, x, at + 34.0f, 23.0f, kText);
            float gx = x + ink_.fonts.regular.measure(servers + (servers.empty() || friends.empty() ? "" : "  \xC2\xB7  ") + friends, 23.0f) + 36.0f;
            for (const std::string &id : p->mutual_guilds)
                if (const discord::Guild *g = discord::find_guild(s, id); g != nullptr && gx < x + w - 20.0f)
                {
                    art_circle(list, ink_, g->art, initial(g->name), gx, at + 26.0f, 17.0f, g->icon_url);
                    gx += 42.0f;
                }
        }
    }
    ui::Hint hints[4];
    int n = 0;
    if (user_.id != s.me.id)
    {
        hints[n++] = {ui::Button::cross, "Message"};
        hints[n++] = {ui::Button::square, "Call"};
        hints[n++] = {ui::Button::triangle, "More"};
    }
    hints[n++] = {ui::Button::circle, "Close"};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 44.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, n, card.x + card.w - 40.0f, true, layout);
}


// ---- the menu

namespace
{
constexpr float kMenuW = 470.0f, kMenuHead = 96.0f, kMenuRow = 66.0f, kMenuPad = 12.0f, kVolumeRow = 104.0f;
constexpr int kLoudest = 200, kLoudStep = 10;

// The voice room both we and they are in now.
bool in_our_call(const discord::Snapshot &s, const std::string &id, bool *shares = nullptr)
{
    if (!s.voice.active())
        return false;
    const auto seats = s.seats.find(s.voice.channel_id);
    if (seats != s.seats.end())
        for (const discord::VoiceSeat &seat : seats->second)
            if (seat.user_id == id)
            {
                if (shares != nullptr)
                    *shares = seat.streaming;
                return true;
            }
    return false;
}
} // namespace

void PersonMenu::open(const discord::User &who, const std::string &guild_id, const Rect &beside)
{
    user_ = last_ = who;
    guild_id_ = guild_id;
    beside_ = beside;
    focus_ = 0;
    asking_.reset();
    loud_ = 100;
}

std::vector<PersonMenu::Row> PersonMenu::rows(const discord::Snapshot &s) const
{
    using discord::Relation;
    std::vector<Row> out;
    const bool me = user_.id == s.me.id;
    bool shares = false;
    const bool call = in_our_call(s, user_.id, &shares) && !me;
    const Relation what = discord::relation(s, user_.id);
    if (call && shares && ink_.art.stream != nullptr)
        out.push_back({Act::watch, "Watch their screen"});
    out.push_back({Act::profile, "Profile"});
    if (me)
        return out;
    out.push_back({Act::message, "Message"});
    if (!call && what == Relation::friends)
        out.push_back({Act::call, "Call"});
    if (call)
    {
        out.push_back({Act::volume, "User volume"});
        out.push_back({Act::mute, discord::volume_of(s, user_.id) == 0 ? "Unmute for me" : "Mute for me"});
    }
    switch (what)
    {
    case Relation::none:
        out.push_back({Act::befriend, "Add friend"});
        break;
    case Relation::asked_us:
        out.push_back({Act::befriend, "Accept friend request"});
        out.push_back({Act::unfriend, "Turn down friend request"});
        break;
    case Relation::asked:
        out.push_back({Act::unfriend, "Take back friend request"});
        break;
    case Relation::friends:
        out.push_back({Act::unfriend, "Remove friend", true});
        break;
    case Relation::blocked:
        break;
    }
    if (what == Relation::blocked)
        out.push_back({Act::unblock, "Unblock"});
    else
        out.push_back({Act::block, "Block", true});
    return out;
}

std::optional<PersonMenu::Pick> PersonMenu::update(const discord::Snapshot &s, const hui::InputFrame &input, ui::Feedback &feedback,
                                                   std::vector<discord::Request> &requests)
{
    const auto ask = [&](discord::Request::Kind kind, int value = 0)
    {
        discord::Request r;
        r.kind = kind;
        r.user_id = user_.id;
        r.value = value;
        requests.push_back(r);
    };
    if (asking_)
    {
        if (input.is_pressed(Action::confirm))
        {
            ask(*asking_ == Act::block ? discord::Request::Kind::block : discord::Request::Kind::friend_remove);
            feedback.play(hui::audio::Cue::select);
            close();
        }
        else if (input.is_pressed(Action::back))
        {
            asking_.reset();
            feedback.play(hui::audio::Cue::modal_close);
        }
        return {};
    }
    const std::vector<Row> list = rows(s);
    const int n = static_cast<int>(list.size());
    focus_ = std::clamp(focus_, 0, n - 1);
    if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
    {
        feedback.play(hui::audio::Cue::modal_close);
        close();
        return {};
    }
    if (input.nav == Direction::up || input.nav == Direction::down)
    {
        focus_ = (focus_ + (input.nav == Direction::down ? 1 : n - 1)) % n;
        feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(focus_));
    }
    const Row &row = list[static_cast<std::size_t>(focus_)];
    const int now = discord::volume_of(s, user_.id);
    if (row.act == Act::volume && (input.nav == Direction::left || input.nav == Direction::right))
    {
        const int next = std::clamp((now + kLoudStep / 2) / kLoudStep * kLoudStep + (input.nav == Direction::right ? kLoudStep : -kLoudStep), 0, kLoudest);
        if (next == now)
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        else
        {
            ask(discord::Request::Kind::volume, next);
            feedback.play(hui::audio::Cue::slider);
        }
    }
    if (!input.is_pressed(Action::confirm))
        return {};
    switch (row.act)
    {
    case Act::watch:
    case Act::profile:
    case Act::message:
    case Act::call:
        feedback.play(hui::audio::Cue::select);
        close();
        return row.act == Act::watch ? Pick::watch : row.act == Act::profile ? Pick::profile : row.act == Act::message ? Pick::message : Pick::call;
    case Act::volume:
        if (now != 100) // Cross: as they are
            ask(discord::Request::Kind::volume, 100);
        feedback.play(hui::audio::Cue::toggle);
        break;
    case Act::mute:
        if (now != 0)
            loud_ = now;
        ask(discord::Request::Kind::volume, now == 0 ? loud_ : 0);
        feedback.play(hui::audio::Cue::toggle);
        break;
    case Act::befriend:
        ask(discord::Request::Kind::friend_add);
        feedback.play(hui::audio::Cue::select);
        close();
        break;
    case Act::unfriend:
    case Act::block:
        if (row.danger)
        {
            asking_ = row.act;
            feedback.play(hui::audio::Cue::modal_open);
            break;
        }
        [[fallthrough]];
    case Act::unblock:
        ask(discord::Request::Kind::friend_remove);
        feedback.play(hui::audio::Cue::select);
        close();
        break;
    }
    return {};
}

void PersonMenu::draw(const discord::Snapshot &s, DrawList &list) const
{
    if (!active())
        return;
    const std::vector<Row> all = rows(s);
    float h = kMenuHead + 2.0f * kMenuPad;
    for (const Row &row : all)
        h += row.act == Act::volume ? kVolumeRow : kMenuRow;
    const bool right = beside_.x + beside_.w + 24.0f + kMenuW < 1920.0f - 40.0f;
    const Rect card{right ? beside_.x + beside_.w + 24.0f : std::max(40.0f, beside_.x - 24.0f - kMenuW),
                    std::clamp(beside_.cy() - h * 0.4f, 40.0f, 1040.0f - h), kMenuW, h};
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, Color::rgb(0x0d0e12, 0.45f * motion::since(motion::key("person-shade"), 0.16f)));
    std::optional<motion::Slide> in(std::in_place, list, motion::key("person", user_.id), right ? -46.0f : 46.0f, 0.0f, 24.0f); // out of whom it is about
    list.shadow(card, 22.0f, 40.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 22.0f, kRaised);
    discord::User face = user_;
    if (const discord::User *fresh = discord::find_user(s, user_.id))
        face = *fresh;
    face.voice_room.clear();
    avatar(list, ink_, face, card.x + 56.0f, card.y + 52.0f, 30.0f, false);
    ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, face.name, 29.0f, kMenuW - 130.0f), card.x + 102.0f, card.y + 62.0f, 29.0f, kText);
    list.rounded_rect({card.x + 24.0f, card.y + kMenuHead - 1.0f, card.w - 48.0f, 1.0f}, 0.0f, kLine);
    float y = card.y + kMenuHead + kMenuPad;
    LateOutline late;
    for (int i = 0; i < static_cast<int>(all.size()); ++i)
    {
        const Row &row = all[static_cast<std::size_t>(i)];
        const float lit = motion::to(motion::key("person-row", i), i == focus_ ? 1.0f : 0.0f, 28.0f);
        const Rect r{card.x + kMenuPad, y, card.w - 2.0f * kMenuPad, row.act == Act::volume ? kVolumeRow : kMenuRow};
        y += r.h;
        const bool on = i == focus_;
        list.rounded_rect(r, 14.0f, kRaisedHigh.with_alpha(lit));
        ui::text(list, ink_.fonts.semibold, row.label, r.x + 24.0f + 5.0f * lit, r.y + 42.0f, 27.0f, row.danger ? kDnd : kText);
        if (row.act == Act::volume)
        {
            const int now = discord::volume_of(s, user_.id);
            const float x = r.x + 24.0f, w = r.w - 48.0f, t = motion::to(motion::key("person-volume", user_.id), static_cast<float>(now) / kLoudest, 28.0f), cy = r.y + 74.0f;
            ui::text(list, ink_.fonts.regular, std::to_string(now) + "%", r.x + r.w - 24.0f, r.y + 42.0f, 25.0f, kDim, gfx::Align::right);
            list.rounded_rect({x, cy - 4.0f, w, 8.0f}, 4.0f, on ? kLine : kRaisedHigh);
            if (now > 0)
                list.rounded_rect({x, cy - 4.0f, std::max(8.0f, w * t), 8.0f}, 4.0f, kCoral);
            list.rounded_rect({x + w * 0.5f - 1.0f, cy - 9.0f, 2.0f, 18.0f}, 1.0f, kFaint); // 100%
            list.circle(x + w * t, cy, 12.0f, Color::rgb(0xffffff));
        }
        if (on)
            late = {r, 14.0f, 1.0f};
    }
    late.draw(list);
    in.reset();
    if (asking_)
    {
        const std::string name = face.name;
        if (*asking_ == Act::block)
            confirm_card(list, ink_, "Block " + name + "?", "They can't message you or ask to be friends, and Discord hides what they write.", "Block");
        else
            confirm_card(list, ink_, "Remove " + name + "?", name + " leaves your friends list. You can send a new request later.", "Remove");
    }
}

} // namespace screens
