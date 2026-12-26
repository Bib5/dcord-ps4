// ps5-discord - The voice room and the incoming call (framework frames 10a, 10).
// SPDX-License-Identifier: AGPL-3.0-or-later
//
//   - the title (room or friend), who is in it and for how long, and the
//     connection pill (state, then the ping);
//   - the faces: speaking ring, muted and deafened badges, Ringing for a call
//     that has not been answered yet;
//   - Mute, Deafen, Audio, Go Live (the game, through Remote Play) and Leave. On PS4, where
//     neither exists, Watch takes the place of Audio and Go Live.
// Up goes to the people; Cross on one opens their menu.
// Square mutes, Triangle deafens, Circle goes back and leaves the call running.
// Audio opens the connected input/output device choices. Watch fills the screen with someone's
// screen share; L1 and R1 go to the others, Circle back to the room.

#include "screens/voice.hpp"

#include <optional>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "screens/style.hpp"
#include "discord/audio_devices.hpp"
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

// "Live · 720p at 60 fps · 4.1 Mbit/s · 2 watching": what really goes out.
std::string live_line(const discord::Voice &v)
{
    std::string line = "Live";
    if (!v.broadcast_note.empty())
        return line + " · " + v.broadcast_note;
    if (v.broadcast_fps > 0)
        line += " · " + std::to_string(v.broadcast_lines) + "p at " + std::to_string(v.broadcast_fps) + " fps · " +
                std::to_string(v.broadcast_kbps / 1000) + "." + std::to_string(v.broadcast_kbps / 100 % 10) + " Mbit/s";
    constexpr const char *kSound[] = {"", " · with sound", " · no sound from the PS4", " · sound off: the call was in it"};
    line += kSound[v.broadcast_sound];
    if (v.viewers > 0)
        line += " · " + std::to_string(v.viewers) + " watching";
    return line;
}

constexpr float kCellW = (1920.0f - 2.0f * kMargin) / 6.0f;
constexpr int kCols = 6;
constexpr float kRowY = 316.0f; // first row's centre
constexpr float kRowGap = 262.0f; // room for a face, its name and its state
constexpr float kFaceR = 76.0f;
constexpr std::size_t kMaxCells = 12; // up to 11 faces, then a "+N" chip
constexpr float kCtrlY = 860.0f;
constexpr float kCtrlR = 62.0f;
constexpr float kWatchControls = 4.0f;

// What follows kControls is not on this console's screen.
#ifdef DCORD_PS4
constexpr float kCtrlX[] = {480.0f, 720.0f, 960.0f, 1200.0f, 1440.0f};
enum Control : int
{
    kMute,
    kDeafen,
    kShare, // Go Live
    kWatch,
    kLeave,
    kControls,
    kAudio,
};
#else
constexpr float kCtrlX[] = {480.0f, 720.0f, 960.0f, 1200.0f, 1440.0f};
enum Control : int
{
    kMute,
    kDeafen,
    kAudio,
    kShare, // Go Live
    kLeave,
    kControls,
    kWatch,
};
#endif

struct Face
{
    discord::User user;
    bool ringing = false;
    bool muted = false;
    bool deaf = false;
    bool live = false; // sharing their screen
};

// A person in the room; a stranger shows as "Someone" until their name is known.
discord::User person_for(const discord::Snapshot &s, const std::string &id)
{
    if (const discord::User *u = discord::find_user(s, id))
        return *u;
    discord::User u;
    u.id = id;
    u.name = "Someone";
    return u;
}

const discord::Call *call_in(const discord::Snapshot &s, const std::string &channel)
{
    for (const discord::Call &call : s.calls)
        if (call.channel_id == channel)
            return &call;
    return nullptr;
}

// Everyone in the room: those in voice, then those a call still rings.
std::vector<Face> faces_in(const discord::Snapshot &s, const std::string &channel)
{
    std::vector<Face> out;
    if (const auto seats = s.seats.find(channel); seats != s.seats.end())
        for (const discord::VoiceSeat &seat : seats->second)
        {
            discord::User who = person_for(s, seat.user_id);
            who.speaking = seat.speaking; // the seat knows (strangers have no User entry to flag)
            out.push_back({who, false, seat.muted, seat.deafened, seat.streaming});
        }
    if (const discord::Call *call = call_in(s, channel))
        for (const std::string &id : call->ringing)
            if (std::none_of(out.begin(), out.end(), [&](const Face &f) { return f.user.id == id; }))
                out.push_back({person_for(s, id), true, false, false});
    return out;
}

// Whose screen can be watched here, in the order of the room.
std::vector<std::string> sharing(const discord::Snapshot &s, const std::string &channel)
{
    std::vector<std::string> out;
    if (const auto seats = s.seats.find(channel); seats != s.seats.end())
        for (const discord::VoiceSeat &seat : seats->second)
            if (seat.streaming && seat.user_id != s.me.id)
                out.push_back(seat.user_id);
    return out;
}

// The first person drawn: the rows follow the one in focus in a big room.
std::size_t first_shown(std::size_t people, int face)
{
    if (people <= kMaxCells || face < 0)
        return 0;
    const int row = face / kCols;
    return static_cast<std::size_t>(std::max(0, row - 1) * kCols);
}

void face_centre(std::size_t cell, float &cx, float &cy)
{
    cx = kMargin + kFaceR + static_cast<float>(cell % kCols) * kCellW;
    cy = kRowY + static_cast<float>(cell / kCols) * kRowGap;
}

// The other person, while a call we started is still ringing them; empty otherwise.
std::string calling_who(const discord::Snapshot &s, const std::string &channel)
{
    const discord::Call *call = call_in(s, channel);
    if (!call)
        return {};
    for (const std::string &id : call->ringing)
        if (id != s.me.id)
            return person_for(s, id).name;
    return {};
}

// 42:10, or 1:02:03 past an hour.
std::string elapsed_text(std::int64_t ms)
{
    const long total = static_cast<long>(std::max<std::int64_t>(0, ms) / 1000);
    char out[32]; // GCC's format-truncation check needs room for any long; hours are capped too
    if (total >= 3600)
        std::snprintf(out, sizeof out, "%ld:%02ld:%02ld", std::min(total / 3600, 99999L), (total % 3600) / 60,
                      total % 60);
    else
        std::snprintf(out, sizeof out, "%ld:%02ld", total / 60, total % 60);
    return out;
}

// The connection pill's words.
std::string connection_text(const discord::Voice &v)
{
    switch (v.state)
    {
    case discord::VoiceState::idle:
        return "Not connected";
    case discord::VoiceState::joining:
        return "Joining…";
    case discord::VoiceState::connecting:
        return "Connecting…";
    case discord::VoiceState::securing:
        return "Securing…";
    case discord::VoiceState::connected:
        return v.ping_ms > 0 ? "Connected · " + std::to_string(v.ping_ms) + " ms" : std::string("Connected");
    case discord::VoiceState::error:
        return "Connection lost";
    }
    return {};
}

Color connection_dot(const discord::Voice &v)
{
    switch (v.state)
    {
    case discord::VoiceState::connected:
        return kOnline;
    case discord::VoiceState::error:
        return kDnd;
    case discord::VoiceState::idle:
        return kFaint;
    default:
        return kIdle;
    }
}

// A small round badge on a face: the icon drawn by icon on a ground-coloured disc.
template <typename Icon>
void badge(DrawList &list, float cx, float cy, float r, Icon icon)
{
    list.circle(cx, cy, r + 5.0f, kGround);
    list.circle(cx, cy, r, kRaisedHigh);
    icon(list, cx, cy, r * 1.25f);
}

// A monitor with its stand: the screen share the milestone does not have yet.
void monitor(DrawList &list, float cx, float cy, float s, Color c)
{
    list.bordered_rect({cx - s * 0.5f, cy - s * 0.4f, s, s * 0.66f}, s * 0.08f, Color::rgb(0, 0.0f), s * 0.07f, c);
    list.line(cx, cy + s * 0.26f, cx, cy + s * 0.44f, s * 0.07f, c);
    list.line(cx - s * 0.25f, cy + s * 0.44f, cx + s * 0.25f, cy + s * 0.44f, s * 0.07f, c);
}

// An eye: for looking at a screen, where a monitor would promise sharing one.
void eye(DrawList &list, float cx, float cy, float s, Color c)
{
    // Two lids: arcs of large circles that meet at the corners, s wide and 0.6 s tall.
    constexpr float kPi = 3.14159265f, kHalf = 1.0808f;
    const float r = s * 0.5667f, off = s * 0.2667f, thick = s * 0.08f;
    list.arc(cx, cy + off, r + thick * 0.5f, thick, 2.0f * kPi - kHalf, 2.0f * kHalf, c);
    list.arc(cx, cy - off, r + thick * 0.5f, thick, kPi - kHalf, 2.0f * kHalf, c);
    list.circle(cx, cy, s * 0.14f, c);
}

void draw_face(DrawList &list, const Ink &ink, const Face &f, float cx, float cy, int volume, bool focused)
{
    const float r = kFaceR + 6.0f * motion::to(motion::key("face-focus", f.user.id), focused ? 1.0f : 0.0f);
    if (f.ringing)
        list.push_opacity(0.5f);
    const bool speaking = f.user.speaking && !f.ringing;
    speaking_ring(list, motion::key("face-ring", f.user.id), speaking, cx, cy, r + 7.0f, 5.0f);
    discord::User face = f.user;
    face.voice_room.clear(); // the room's own ring says who is talking, not the green "in voice"
    avatar(list, ink, face, cx, cy, r, false, kFaceR); // r grows while it has the focus; the picture is the same one
    if (f.live)
    {
        const Rect tag{cx + kFaceR * 0.72f - 36.0f, cy - kFaceR * 0.72f - 18.0f, 72.0f, 36.0f};
        list.rounded_rect({tag.x - 5.0f, tag.y - 5.0f, tag.w + 10.0f, tag.h + 10.0f}, 15.0f, kGround);
        list.rounded_rect(tag, 10.0f, kDnd);
        ui::text(list, ink.fonts.semibold, "LIVE", tag.cx(), tag.cy() + 8.0f, 23.0f, kText, gfx::Align::center);
    }
    if (const float up = motion::to(motion::key("face-muted", f.user.id), f.muted ? 1.0f : 0.0f, 24.0f); up > 0.02f)
        badge(list, cx + kFaceR * 0.72f, cy + kFaceR * 0.72f, 22.0f * up,
              [](DrawList &l, float x, float y, float s) { mic_off(l, x, y, s, kDim); });
    if (const float up = motion::to(motion::key("face-deaf", f.user.id), f.deaf ? 1.0f : 0.0f, 24.0f); up > 0.02f)
        badge(list, cx - kFaceR * 0.72f, cy + kFaceR * 0.72f, 22.0f * up,
              [](DrawList &l, float x, float y, float s) { headphones(l, x, y, s, kDim, true); });
    ui::text(list, ink.fonts.semibold, fit(ink.fonts.semibold, f.user.name, 28.0f, kCellW - 30.0f), cx,
             cy + kFaceR + 46.0f, 28.0f, kText, gfx::Align::center);
    const char *status = f.ringing ? "Ringing…"
                         : speaking ? "Speaking"
                         : volume == 0 ? "Muted for you"
                         : f.deaf   ? "Deafened"
                         : f.muted  ? "Muted"
                                    : "In voice";
    ui::text(list, ink.fonts.regular, status, cx, cy + kFaceR + 78.0f, 23.0f, kDim, gfx::Align::center);
    if (f.ringing)
        list.pop_opacity();
}

} // namespace

std::string room_title(const discord::Snapshot &s, const std::string &channel)
{
    if (s.voice.active() && s.voice.channel_id == channel && !s.voice.room_name.empty())
        return s.voice.room_name;
    for (const discord::Guild &g : s.guilds)
        for (const discord::Room &r : g.rooms)
            if (r.id == channel)
                return r.name;
    for (const auto &[user_id, dm] : s.dm_by_user)
        if (dm == channel)
            if (const discord::User *u = discord::find_user(s, user_id))
                return u->name;
    if (const discord::Call *call = call_in(s, channel); call && !call->peer_id.empty())
        return person_for(s, call->peer_id).name;
    return "Voice";
}

int VoiceRoom::find_audio_focus(const std::vector<discord::AudioDeviceChoice> &devices) const
{
    if (audio_focus_.choice < 0)
        return -1;
    for (std::size_t i = 0; i < devices.size(); ++i)
    {
        const auto &d = devices[i];
        if (d.choice != audio_focus_.choice)
            continue;
        if (d.choice == 4 && (d.vid != audio_focus_.vid || d.pid != audio_focus_.pid))
            continue;
        if (d.choice == 3 && d.name != audio_focus_.bt_name)
            continue;
        return static_cast<int>(i);
    }
    return -1;
}

void VoiceRoom::set_audio_focus(const discord::AudioDeviceChoice &device)
{
    audio_focus_.choice = device.choice;
    audio_focus_.vid = device.choice == 4 ? device.vid : 0;
    audio_focus_.pid = device.choice == 4 ? device.pid : 0;
    audio_focus_.bt_name = device.choice == 3 ? device.name : std::string();
}

void VoiceRoom::stop_watching()
{
    if (watching_.empty())
        return;
    watching_.clear();
    ink_.art.stream->watch("");
}

void VoiceRoom::watch(const std::string &user_id)
{
    if (ink_.art.stream == nullptr)
        return;
    watching_ = user_id;
    watch_controls_ = kWatchControls;
    ink_.art.stream->watch(user_id);
}

void VoiceRoom::open(const std::string &channel_id)
{
    stop_watching();
    channel_ = channel_id;
    focus_ = kMute;
    face_ = -1;
    audio_open_ = audio_list_ = relay_prompt_ = false;
    audio_focus_ = {};
}

bool VoiceRoom::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                       std::vector<discord::Request> &requests)
{
    const discord::Voice &v = s.voice;
    const bool live = v.active();
    relay_notice_ = std::max(0.0f, relay_notice_ - dt);
    if (relay_wait_ && (relay_wait_left_ -= dt) <= 0.0f)
    {
        relay_wait_ = false;
        relay_notice_ = 5.0f;
    }
    if (s.overlay_pick.seq != relay_seen_)
    {
        relay_seen_ = s.overlay_pick.seq;
        // Only a pick this app sent: the core keeps the last result for its whole run.
        if (relay_wait_ && s.overlay_pick.result == "failed") relay_notice_ = 5.0f;
        relay_wait_ = false;
    }
    if (relay_wait_ && s.relay_pick_reply != relay_reply_ && !s.relay_pick_error.empty())
    {
        relay_wait_ = false;
        relay_notice_ = 5.0f;
    }
    if (s.overlay_pick.result == "failed" && relay_pending_)
    {
        // A pending pick can finish without changing its sequence.
        relay_notice_ = 5.0f;
    }
    relay_pending_ = s.overlay_pick.result == "pending";
    if (relay_prompt_)
    {
        if (input.is_pressed(Action::back))
        {
            relay_prompt_ = false;
            feedback.play(hui::audio::Cue::modal_close);
        }
        else if (input.is_pressed(Action::confirm))
        {
            discord::Request r;
            r.kind = discord::Request::Kind::relay_pick;
            r.content = relay_input_ ? "input" : "output";
            requests.push_back(r);
            relay_reply_ = s.relay_pick_reply;
            relay_wait_ = true;
            relay_wait_left_ = 30.0f;
            relay_prompt_ = false;
            relay_notice_ = 0.0f;
            feedback.play(hui::audio::Cue::toggle);
        }
        return true;
    }
    if (audio_open_)
    {
        const bool input_device = audio_row_ == 0;
        const auto devices = discord::audio_devices(s, input_device);
        const int n = static_cast<int>(devices.size());
        const int focused_idx = audio_list_ ? find_audio_focus(devices) : -1;
        if (focused_idx >= 0)
            audio_at_ = focused_idx;
        if (input.is_pressed(Action::back))
        {
            if (audio_list_)
            {
                audio_list_ = false;
                audio_focus_ = {};
            }
            else
                audio_open_ = false;
            feedback.play(hui::audio::Cue::back);
        }
        else if (input.nav == Direction::up || input.nav == Direction::down)
        {
            const int move = input.nav == Direction::down ? 1 : -1;
            if (audio_list_)
            {
                if (n > 0)
                {
                    if (focused_idx >= 0)
                        audio_at_ = (focused_idx + move + n) % n;
                    else if (move > 0)
                        audio_at_ = audio_at_ >= 0 && audio_at_ < n ? audio_at_ : 0;
                    else
                        audio_at_ = audio_at_ > 0 ? std::min(audio_at_ - 1, n - 1) : n - 1;
                    set_audio_focus(devices[audio_at_]);
                }
            }
            else
                audio_row_ ^= 1;
            feedback.play(hui::audio::Cue::focus);
        }
        else if (input.is_pressed(Action::confirm))
        {
            if (!audio_list_)
            {
                audio_list_ = true;
                audio_at_ = discord::audio_device_selected(s, input_device, devices);
                if (audio_at_ >= 0 && audio_at_ < n)
                    set_audio_focus(devices[audio_at_]);
                else
                    audio_focus_ = {};
            }
            else if (focused_idx >= 0)
            {
                const auto &d = devices[focused_idx];
                if (relay_wait_ || s.overlay_pick.result == "pending") return true;
                if (d.choice == 1 && !s.prefs.overlay)
                {
                    relay_prompt_ = true;
                    relay_input_ = input_device;
                    audio_list_ = false;
                    audio_focus_ = {};
                    audio_at_ = discord::audio_device_selected(s, input_device, devices);
                    feedback.play(hui::audio::Cue::focus);
                    return true;
                }
                auto pref = [&](const char *key, int value) {
                    discord::Request r;
                    r.kind = discord::Request::Kind::set_pref;
                    r.content = key;
                    r.value = value;
                    requests.push_back(r);
                };
                if (d.choice == 4)
                {
                    pref(input_device ? "usb_in_vid" : "usb_out_vid", d.vid);
                    pref(input_device ? "usb_in_pid" : "usb_out_pid", d.pid);
                }
                pref(input_device ? "microphone" : "speaker", d.choice);
                audio_list_ = false;
                audio_focus_ = {};
                feedback.play(hui::audio::Cue::toggle);
            }
        }
        return true;
    }
    if (v.backend != "remote_play")
        need_pair_ = need_replug_ = false;
    if (need_pair_) // the note over the room: Cross opens Settings, Circle closes it
    {
        if (input.is_pressed(Action::confirm))
        {
            need_pair_ = false;
            open_settings_ = true;
        }
        else if (input.is_pressed(Action::back))
        {
            need_pair_ = false;
            feedback.play(hui::audio::Cue::modal_close);
        }
        return true;
    }
    auto go_live = [&](bool on) {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_broadcast;
        r.on = on;
        requests.push_back(r);
    };
    if (need_replug_) // the question over the room: Cross goes live anyway, Circle waits
    {
        if (input.is_pressed(Action::confirm))
        {
            need_replug_ = false;
            go_live(true);
            feedback.play(hui::audio::Cue::toggle);
        }
        else if (input.is_pressed(Action::back))
        {
            need_replug_ = false;
            feedback.play(hui::audio::Cue::modal_close);
        }
        return true;
    }
    auto set = [&](bool mute, bool deaf) {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_set;
        r.mute = mute;
        r.deaf = deaf;
        requests.push_back(r);
        feedback.play(hui::audio::Cue::toggle);
    };
    if (!watching_.empty())
    {
        discord::StreamView &stream = *ink_.art.stream;
        const auto now = stream.now().state;
        watch_controls_ = input.pressed != 0 || input.nav != Direction::none ? kWatchControls : std::max(0.0f, watch_controls_ - dt);
        if (input.is_pressed(Action::back) || !live || now == discord::StreamView::State::ended)
        {
            stop_watching();
            feedback.play(hui::audio::Cue::back);
            return true;
        }
        const std::vector<std::string> people = sharing(s, v.channel_id);
        const bool next = input.is_pressed(Action::page_next), other = people.size() > 1 || (people.size() == 1 && people[0] != watching_);
        if ((next || input.is_pressed(Action::page_prev)) && other)
        {
            const std::size_t n = people.size(), at = static_cast<std::size_t>(std::find(people.begin(), people.end(), watching_) - people.begin());
            watching_ = people[at == n ? 0 : (at + (next ? 1 : n - 1)) % n];
            stream.watch(watching_);
            feedback.play(hui::audio::Cue::focus);
        }
        else if (input.is_pressed(Action::confirm) && now == discord::StreamView::State::failed)
        {
            stream.watch(watching_);
            feedback.play(hui::audio::Cue::select);
        }
        if (input.is_pressed(Action::west))
            set(!(v.muted || v.system_mute), v.deafened);
        if (input.is_pressed(Action::north))
            set(v.muted || v.system_mute, !v.deafened);
        return true;
    }
    const std::vector<Face> people = faces_in(s, live ? v.channel_id : channel_);
    const int count = static_cast<int>(people.size());
    face_ = std::min(face_, count - 1);
    if (face_ >= 0) // among the people
    {
        const int step = input.nav == Direction::left ? -1 : input.nav == Direction::right ? 1 : input.nav == Direction::up ? -kCols : input.nav == Direction::down ? kCols : 0;
        const bool last_row = face_ / kCols == (count - 1) / kCols;
        const int next = input.nav == Direction::down && !last_row ? std::min(face_ + step, count - 1) : face_ + step;
        if (input.is_pressed(Action::back) || (input.nav == Direction::down && last_row))
        {
            face_ = -1;
            feedback.play(hui::audio::Cue::focus, 0.96f);
        }
        else if (step != 0 && next >= 0 && next < count)
        {
            face_ = next;
            feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(face_ % kCols));
        }
        else if (step != 0)
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        else if (input.is_pressed(Action::confirm) || input.is_pressed(Action::menu))
        {
            float cx, cy;
            face_centre(static_cast<std::size_t>(face_) - first_shown(people.size(), face_), cx, cy);
            person_ = {people[static_cast<std::size_t>(face_)].user, Rect{cx - kFaceR, cy - kFaceR, 2.0f * kFaceR, 2.0f * kFaceR}};
            feedback.play(hui::audio::Cue::modal_open);
        }
        if (input.is_pressed(Action::west) && live)
            set(!(v.muted || v.system_mute), v.deafened);
        if (input.is_pressed(Action::north) && live)
            set(v.muted || v.system_mute, !v.deafened);
        return true;
    }
    if (input.is_pressed(Action::back))
    {
        feedback.play(hui::audio::Cue::back);
        return false; // the call goes on, on the screen behind
    }
    if (input.nav == Direction::up && count > 0)
    {
        // The face nearest above the control, on the last row.
        const int row = (count - 1) / kCols;
        face_ = row * kCols;
        for (int i = face_; i < count; ++i)
        {
            float cx, cy, bx;
            face_centre(static_cast<std::size_t>(i % kCols), cx, cy);
            face_centre(static_cast<std::size_t>(face_ % kCols), bx, cy);
            if (std::fabs(cx - kCtrlX[focus_]) < std::fabs(bx - kCtrlX[focus_]))
                face_ = i;
        }
        feedback.play(hui::audio::Cue::focus);
        return true;
    }
    if (input.nav == Direction::left || input.nav == Direction::right)
    {
        int next = focus_ + (input.nav == Direction::right ? 1 : -1);
        if (next >= 0 && next < kControls)
        {
            focus_ = next;
            feedback.play(hui::audio::Cue::focus, 1.0f + 0.02f * static_cast<float>(focus_));
        }
        else
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
    }
    if (input.is_pressed(Action::west) && live)
        set(!(v.muted || v.system_mute), v.deafened);
    if (input.is_pressed(Action::north) && live)
        set(v.muted || v.system_mute, !v.deafened); // keep the system mute as is
    if (false && input.is_pressed(Action::page_prev) && live) // parked with controller audio
    {
        discord::Request r;
        r.kind = discord::Request::Kind::voice_output;
        r.tv = !v.output_tv;
        requests.push_back(r);
        feedback.play(hui::audio::Cue::toggle);
    }
    if (input.is_pressed(Action::confirm))
    {
        if (focus_ == kMute && live)
            set(!(v.muted || v.system_mute), v.deafened);
        else if (focus_ == kDeafen && live)
            set(v.muted || v.system_mute, !v.deafened); // keep the system mute as is
        else if (focus_ == kWatch)
        {
            const std::vector<std::string> people = sharing(s, v.channel_id);
            if (live && !people.empty() && ink_.art.stream != nullptr)
            {
                watch(people.front());
                feedback.play(hui::audio::Cue::modal_open);
            }
            else
                feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        }
        else if (focus_ == kAudio)
        {
            audio_open_ = true;
            audio_list_ = false;
            audio_focus_ = {};
            audio_row_ = 0;
            feedback.play(hui::audio::Cue::modal_open);
        }
        else if (focus_ == kShare && live && v.backend == "remote_play" && !v.paired &&
                 v.broadcast != "live" && v.broadcast != "starting")
        {
            need_pair_ = true;
            feedback.play(hui::audio::Cue::modal_open);
        }
        else if (focus_ == kShare && live && v.backend == "remote_play" &&
                 v.broadcast != "live" && v.broadcast != "starting" &&
                 (v.replug == "replug" || v.replug == "unknown"))
        {
            need_replug_ = true;
            feedback.play(hui::audio::Cue::modal_open);
        }
        else if (focus_ == kShare && live)
        {
            go_live(v.broadcast != "live" && v.broadcast != "starting");
            feedback.play(hui::audio::Cue::toggle);
        }
        else if (focus_ == kLeave)
        {
            discord::Request r;
            r.kind = discord::Request::Kind::voice_leave;
            requests.push_back(r);
            feedback.play(hui::audio::Cue::back);
            return false;
        }
    }
    return true;
}

// Someone's screen, as large as it fits; the name and the hints come back with any button.
void VoiceRoom::draw_stream(const discord::Snapshot &s, DrawList &list) const
{
    using State = discord::StreamView::State;
    const discord::StreamView::Now now = ink_.art.stream->now();
    const discord::User who = person_for(s, watching_);
    const Color shade = Color::rgb(0, 0.88f), clear = Color::rgb(0, 0.0f);
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, Color::rgb(0));
    if (now.texture != 0 && now.w > 0 && now.h > 0)
    {
        const float k = std::min(1920.0f / static_cast<float>(now.w), 1080.0f / static_cast<float>(now.h));
        // Whole, even pixels: the PS4 puts the picture there itself (Video::fit in ps4/ui/video.cpp).
        const float w = 2.0f * std::round(static_cast<float>(now.w) * k * 0.5f), h = 2.0f * std::round(static_cast<float>(now.h) * k * 0.5f);
        list.image(now.texture, {2.0f * std::floor((1920.0f - w) * 0.25f), 2.0f * std::floor((1080.0f - h) * 0.25f), w, h}, gfx::kFullUv, Color::rgb(0xffffff));
    }
    const bool muted = s.voice.muted || s.voice.system_mute;
    if (now.state != State::live)
    {
        list.rounded_rect({0, 0, 1920, 1080}, 0.0f, Color::rgb(0, 0.6f));
        const bool failed = now.state == State::failed;
        discord::User face = who;
        face.voice_room.clear();
        avatar(list, ink_, face, 960.0f, 440.0f, kFaceR, false);
        ui::text(list, ink_.fonts.semibold,
                 fit(ink_.fonts.semibold, failed ? "Can’t show " + who.name + "’s screen" : "Opening " + who.name + "’s screen…", 40.0f, 1500.0f), 960.0f,
                 600.0f, 40.0f, kText, gfx::Align::center);
        if (failed)
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, now.why, 28.0f, 1600.0f), 960.0f, 652.0f, 28.0f, kDim, gfx::Align::center);
    }
    else if (watch_controls_ <= 0.0f)
    {
        if (muted || s.voice.deafened) // what others hear stays in sight
            badge(list, 1920.0f - 64.0f, 1080.0f - 64.0f, 26.0f, [&](DrawList &l, float x, float y, float size)
                  { s.voice.deafened ? headphones(l, x, y, size, kText, true) : mic_off(l, x, y, size, kDnd); });
        return;
    }
    std::optional<motion::Slide> part(std::in_place, list, motion::key("stream-top"), 0.0f, -90.0f);
    list.rounded_rect({0, 0, 1920, 130}, 0.0f, shade); // the picture behind may be text too
    list.gradient_rect({0, 130, 1920, 60}, 0.0f, shade, clear);
    part.emplace(list, motion::key("stream-foot"), 0.0f, 90.0f);
    list.gradient_rect({0, 930, 1920, 60}, 0.0f, clear, shade);
    list.rounded_rect({0, 990, 1920, 90}, 0.0f, shade);
    part.emplace(list, motion::key("stream-name"), 0.0f, -90.0f);
    if (now.state == State::live)
    {
        ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, who.name, 48.0f, 1300.0f), kMargin, kTitleBaseline, 48.0f, kText);
        std::string line = "Sharing their screen · " + std::to_string(now.w) + "×" + std::to_string(now.h);
        if (muted || s.voice.deafened)
            line += s.voice.deafened ? " · You’re deafened" : " · You’re muted";
        ui::text(list, ink_.fonts.regular, line, kMargin, 126.0f, 26.0f, kDim);
    }
    part.emplace(list, motion::key("stream-hints"), 0.0f, 90.0f);
    ui::Hint hints[6];
    int n = 0;
    if (now.state == State::failed)
        hints[n++] = {ui::Button::cross, "Try again"};
    hints[n++] = {ui::Button::circle, "Back"};
    hints[n++] = {ui::Button::square, muted ? "Unmute" : "Mute"};
    hints[n++] = {ui::Button::triangle, s.voice.deafened ? "Undeafen" : "Deafen"};
    if (sharing(s, s.voice.channel_id).size() > 1)
        hints[n++] = {ui::Button::l1, "Other screens", ui::Button::r1};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, n, 1920.0f - kMargin, true, layout);
}

void VoiceRoom::draw(const discord::Snapshot &s, DrawList &list) const
{
    if (!watching_.empty())
        return draw_stream(s, list);
    const discord::Voice &v = s.voice;
    const bool muted = v.muted || v.system_mute;
    const std::string channel = v.active() ? v.channel_id : channel_;
    const bool dm = v.active() ? v.dm() : call_in(s, channel) != nullptr;
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kGround);

    // Title and what the room is doing.
    ui::text(list, ink_.fonts.display, fit(ink_.fonts.display, room_title(s, channel), 60.0f, 1200.0f), kMargin,
             kTitleBaseline, 60.0f, kText);
    const std::string calling = calling_who(s, channel);
    const bool here = v.active() && v.channel_id == channel;
    if (!calling.empty())
        ui::text(list, ink_.fonts.regular, "Calling " + calling + "…", kMargin, 150.0f, 28.0f, kDim);
    else if (here)
    {
        list.circle(kMargin + 9.0f, 140.0f, 9.0f, kCoral);
        const std::string line = std::to_string(v.member_count) + (dm ? " in call" : " in voice") +
                                 (v.state == discord::VoiceState::connected ? " · " + elapsed_text(s.now_ms - v.since_ms)
                                                                              : std::string());
        ui::text(list, ink_.fonts.regular, line, kMargin + 28.0f, 150.0f, 28.0f, kDim);
        if (v.state == discord::VoiceState::connected)
        {
            // The meter sits after the line: "Mic" then the bar.
            const float x = kMargin + 28.0f + ink_.fonts.regular.measure(line, 28.0f) + 40.0f;
            ui::text(list, ink_.fonts.regular, "Mic", x, 150.0f, 24.0f, kDim);
            mic_meter(list, x + 66.0f, 143.0f, 200.0f, v.mic_level, muted);
        }
    }
    else
        ui::text(list, ink_.fonts.regular, "Not in voice", kMargin, 150.0f, 28.0f, kDim);
    if (here && v.state == discord::VoiceState::error)
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, v.error, 26.0f, 1300.0f), kMargin, 196.0f, 26.0f,
                 kDnd);
    else if (here && !v.broadcast.empty() && v.broadcast != "off")
    {
        // Go Live: what it is doing, or why it stopped.
        const bool failed = v.broadcast == "error";
        const std::string line = v.broadcast == "live" && v.effective_owner == "remote_play"
                                     ? "Live · controller mic, speaker and game input"
                                 : v.broadcast == "live" && v.effective_owner == "controller"
                                     ? "Live · call audio on the controller"
                                 : v.broadcast == "live"     ? live_line(v)
                                 : v.broadcast == "starting" ? "Going live…"
                                                             : v.broadcast_error;
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 26.0f, 1300.0f), kMargin, 196.0f, 26.0f,
                 failed ? kDnd : kDim);
    }
    else if (false && here) // parked with controller audio
    {
        // Where the call's audio is.
        const bool missing = v.controller == "missing";
        const std::string line = v.controller == "on" ? "Audio on the controller"
                                 : missing ? "Plug the controller in by USB to use its mic and speaker"
                                           : "Audio on the TV · in a game it moves to a USB controller";
        const bool failed = missing;
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, line, 26.0f, 1300.0f), kMargin, 196.0f, 26.0f,
                 failed ? kDnd : kDim);
    }

    // The connection, always in the top right.
    const std::string link = here ? connection_text(v) : std::string("Not connected");
    const float right = 1920.0f - kMargin;
    const float pw = ink_.fonts.regular.measure(link, 24.0f) + 84.0f;
    const Rect pill{right - pw, 46.0f, pw, 64.0f};
    list.rounded_rect(pill, 32.0f, kRaised);
    list.circle(pill.x + 36.0f, pill.cy(), 9.0f, here ? connection_dot(v) : kFaint);
    ui::text(list, ink_.fonts.regular, link, pill.x + 60.0f, pill.cy() + 9.0f, 24.0f, kText);

    // Faces.
    const std::vector<Face> people = faces_in(s, channel);
    const bool chip = people.size() > kMaxCells && face_ < 0;
    const std::size_t from = first_shown(people.size(), face_);
    const std::size_t shown = chip ? kMaxCells - 1 : std::min(people.size() - from, kMaxCells);
    for (std::size_t i = 0; i < shown; ++i)
    {
        const std::string &id = people[from + i].user.id;
        const bool focused = static_cast<int>(from + i) == face_;
        float cx, cy;
        face_centre(i, cx, cy);
        {
            // Who comes in grows into place; when someone goes, the others glide over, or grow anew on another row.
            const motion::Key row = i / kCols + 1;
            const Rect cell{cx - kCellW * 0.5f + 8.0f, cy - kFaceR - 22.0f, kCellW - 16.0f, 2.0f * kFaceR + 122.0f};
            const motion::Enter in(list, static_cast<int>(i));
            const motion::Pop pop(list, motion::key("face", id, row), cell);
            draw_face(list, ink_, people[from + i], motion::to(motion::key("face-x", id, row), cx, 14.0f), cy,
                      discord::volume_of(s, id), focused);
        }
        if (focused)
            focus_outline(list, {cx - kCellW * 0.5f + 8.0f, cy - kFaceR - 22.0f, kCellW - 16.0f, 2.0f * kFaceR + 122.0f}, 24.0f, 1.0f);
    }
    if (chip)
    {
        const std::size_t i = shown;
        const float cx = kMargin + kFaceR + static_cast<float>(i % kCols) * kCellW;
        const float cy = kRowY + static_cast<float>(i / kCols) * kRowGap;
        list.circle(cx, cy, kFaceR, kRaised);
        ui::text(list, ink_.fonts.semibold, "+" + std::to_string(people.size() - shown), cx, cy + 14.0f, 40.0f, kText,
                 gfx::Align::center);
    }

    // Controls. Mute and Deafen need a connection, Watch someone who shares.
    const bool usable = v.active();
    const std::vector<std::string> screens = sharing(s, channel);
    LateOutline late;
    for (int c = 0; c < kControls; ++c)
    {
        const float x = kCtrlX[c];
        const bool lit = c == kMute ? muted : c == kDeafen ? v.deafened : c == kShare ? v.broadcast == "live" : false;
        const float alpha = (c == kWatch && screens.empty()) || (!usable && c != kLeave) ? 0.4f : 1.0f;
        const motion::Enter in(list, 4 + c, -1.0f, 0.0f, 40.0f);
        // Faint by its colours, not see-through: an icon's pieces would show where they meet.
        const float there = motion::to(motion::key("control-usable", c), alpha, 16.0f);
        const auto seen = [&](Color of) { return gfx::mix(kGround, of, there); };
        const float up = 1.0f + 0.07f * motion::to(motion::key("control-focus", c), focus_ == c && face_ < 0 ? 1.0f - 0.8f * motion::pressing() : 0.0f, 26.0f);
        list.push_transform(up, x, kCtrlY, 0.0f, 0.0f);
        Color fill = kRaised;
        if (c == kLeave)
            fill = kDnd;
        else if (lit)
            fill = kRaisedHigh;
        list.circle(x, kCtrlY, kCtrlR, seen(motion::to(motion::key("control-fill", c), fill, 22.0f)));
        switch (c)
        {
        case kMute:
            if (muted)
                mic_off(list, x, kCtrlY, 56.0f, seen(kDnd));
            else
                mic(list, x, kCtrlY, 56.0f, seen(kOnline));
            break;
        case kDeafen:
            headphones(list, x, kCtrlY, 56.0f, seen(kText), v.deafened);
            break;
        case kAudio:
            // Three mixer sliders: device and level choices, unlike Deafen's headphones.
            for (int i = 0; i < 3; ++i)
            {
                const float sx = x + (i - 1) * 16.0f, knob = kCtrlY + (i == 1 ? 10.0f : -10.0f);
                list.line(sx, kCtrlY - 24.0f, sx, kCtrlY + 24.0f, 4.0f, seen(kText));
                list.circle(sx, knob, 7.0f, seen(kText));
            }
            break;
        case kShare:
            monitor(list, x, kCtrlY, 52.0f, seen(kText));
            break;
        case kWatch:
            eye(list, x, kCtrlY, 60.0f, seen(kText));
            break;
        case kLeave:
            hang_up(list, x, kCtrlY, 52.0f, seen(kText));
            break;
        }
        const std::string label = c == kWatch && screens.empty() ? "No screens" : c == kMute ? (muted ? "Unmute" : "Mute")
                            : c == kDeafen ? (v.deafened ? "Undeafen" : "Deafen")
                            : c == kWatch ? (screens.size() == 1 ? "Watch " + person_for(s, screens[0]).name : "Watch")
                            : c == kAudio ? "Audio"
                            : c == kShare ? (v.broadcast == "live" || v.broadcast == "starting" ? "Stop live" : "Go Live")
                                          : "Leave";
        ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, label, 26.0f, 230.0f), x, kCtrlY + kCtrlR + 50.0f, 26.0f, seen(kText), gfx::Align::center);
        list.pop_transform();
        if (focus_ == c && face_ < 0)
            late = {{x - kCtrlR - 6.0f, kCtrlY - kCtrlR - 6.0f, 2 * kCtrlR + 12.0f, 2 * kCtrlR + 12.0f}, kCtrlR + 6.0f, 1.0f};
    }
    late.draw(list);

    const ui::Hint hints[] = {{ui::Button::cross, face_ >= 0 ? "Options" : "Select"},
                              {ui::Button::circle, "Back"},
                              {ui::Button::square, "Mute"},
                              {ui::Button::triangle, "Deafen"}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    layout.item_gap = 38.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, 4, right, true, layout);

    if (audio_open_)
    {
        const bool input_device = audio_row_ == 0;
        const auto devices = discord::audio_devices(s, input_device);
        const int n = static_cast<int>(devices.size());
        const int selected = discord::audio_device_selected(s, input_device, devices);
        const int focused_idx = audio_list_ ? find_audio_focus(devices) : -1;
        const int anchor = focused_idx >= 0 ? focused_idx : (n > 0 ? std::clamp(audio_at_, 0, n - 1) : 0);
        const int first = anchor / 6 * 6;
        const int count = audio_list_ ? std::min(6, std::max(0, n - first)) : 2;
        const Rect panel{650.0f, kCtrlY - 136.0f - count * 68.0f, 620.0f, 76.0f + count * 68.0f};
        const motion::Pop pop(list, motion::key("audio", audio_list_ ? 1 : 0), panel);
        list.shadow(panel, 20.0f, 40.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(panel, 20.0f, kRaised);
        ui::text(list, ink_.fonts.semibold, audio_list_ ? (input_device ? "Input device" : "Output device") : "Audio",
                 panel.x + 28.0f, panel.y + 48.0f, 30.0f, kText);
        for (int i = 0; i < count; ++i)
        {
            const Rect r{panel.x + 16.0f, panel.y + 68.0f + i * 68.0f, panel.w - 32.0f, 60.0f};
            const bool focused = audio_list_ ? (focused_idx >= 0 && first + i == focused_idx) : i == audio_row_;
            if (focused) list.rounded_rect(r, 12.0f, kRaisedHigh);
            if (audio_list_)
            {
                list.circle(r.x + 26.0f, r.cy(), 10.0f, kDim);
                list.circle(r.x + 26.0f, r.cy(), 7.0f, kRaised);
                if (first + i == selected) list.circle(r.x + 26.0f, r.cy(), 5.0f, kCoral);
                ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, devices[first + i].name, 26.0f, r.w - 80.0f),
                         r.x + 52.0f, r.cy() + 9.0f, 26.0f, kText);
            }
            else
            {
                const auto options = discord::audio_devices(s, i == 0);
                const int saved = discord::audio_device_selected(s, i == 0, options);
                ui::text(list, ink_.fonts.regular, i == 0 ? "Input device" : "Output device", r.x + 16.0f,
                         r.cy() + 9.0f, 26.0f, kText);
                // "Automatic (DAC)" closed shows the device itself; the open list keeps the full label.
                std::string shown = options[saved].name;
                if (shown.size() > 12 && shown.rfind("Automatic (", 0) == 0 && shown.back() == ')')
                    shown = shown.substr(11, shown.size() - 12);
                ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, shown, 24.0f, 300.0f),
                         r.x + r.w - 38.0f, r.cy() + 9.0f, 24.0f, kDim, gfx::Align::right);
                chevron(list, r.x + r.w - 22.0f, r.cy(), kDim);
            }
            if (focused) focus_outline(list, r, 12.0f, 1.0f);
        }
    }

    if (relay_wait_ || s.overlay_pick.result == "pending")
        ui::text(list, ink_.fonts.regular, "Loading the overlay…", right, 150.0f, 24.0f, kDim, gfx::Align::right);
    else if (relay_notice_ > 0.0f)
        ui::text(list, ink_.fonts.regular,
                 s.relay_pick_error.empty() ? "The overlay didn’t load. Source unchanged." : s.relay_pick_error,
                 right, 150.0f, 24.0f, kDnd, gfx::Align::right);
    if (relay_prompt_)
        confirm_card(list, ink_, "Overlay needs to be loaded",
                     "To capture your mic and send call audio to the TV or controller while the app is paused or a game is running, "
                     "the app loads the in-game overlay. The home screen restarts.", "Load overlay", "Dismiss");

    if (need_pair_ && v.backend == "remote_play") // Remote Play needs pairing: Cross goes there
    {
        const Rect card{510.0f, 300.0f, 900.0f, 440.0f};
        const motion::Pop pop(list, motion::key("pair-first"), card, 0.78f);
        list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(card, 28.0f, kRaised);
        ui::text(list, ink_.fonts.display, "Pair Go Live first", card.x + 56.0f, card.y + 92.0f, 48.0f, kText);
        ui::paragraph(list, ink_.fonts.regular,
                      "Remote Play needs pairing once with this console. Open "
                      "Settings, Go Live, Pairing, and enter the PIN from the PS5's Link Device "
                      "screen. Remote Play must be on for a console user signed in to PSN.",
                      card.x + 58.0f, card.y + 150.0f, 26.0f, card.w - 116.0f, 38.0f, kDim, 6, gfx::Align::left);
        const ui::Hint pair_hints[] = {{ui::Button::cross, "Open Settings"}, {ui::Button::circle, "Close"}};
        ui::HintLayout l = layout;
        l.cy = card.y + card.h - 44.0f;
        ui::draw_hints(list, ink_.fonts, hint_glyphs(), pair_hints, 2, card.x + card.w - 48.0f, true, l);
    }
    if (need_replug_ && v.backend == "remote_play") // Includes the controller-audio worker's handback.
        confirm_card(list, ink_, "Replug your controller",
                     v.replug == "unknown"
                         ? "The console can't tell how your controller is connected. If USB call audio used it since it "
                           "was plugged in, unplug and replug it first, or the PS button may end the stream."
                         : "USB call audio has used your controller since it was last plugged in. Unplug its USB cable "
                           "and plug it back in first, or the PS button may ask who is using it and end the "
                           "stream.",
                     "Go Live");
}

void draw_incoming(DrawList &list, const Ink &ink, const discord::Snapshot &s, const discord::Call &call)
{
    const Rect card{560.0f, 268.0f, 800.0f, 520.0f};
    const motion::Pop pop(list, motion::key("incoming", call.channel_id), card, 0.72f);
    list.shadow(card, 28.0f, 50.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 28.0f, kRaised);
    const discord::User caller = person_for(s, call.peer_id);
    const float cx = card.cx(), cy = card.y + 136.0f;
    list.ring(cx, cy, 104.0f, 5.0f, kCoral);
    // It rings: two waves leave the face, again and again.
    if (hui::tween::kMotion)
    {
        const float wave = std::fmod(static_cast<float>(s.now_ms % 1600) / 1600.0f, 1.0f);
        for (const float t : {wave, std::fmod(wave + 0.5f, 1.0f)})
            list.ring(cx, cy, 104.0f + 46.0f * hui::tween::cubic_out(t), 4.0f * (1.0f - t) + 1.0f, kCoral.with_alpha(0.55f * (1.0f - t)));
        hui::tween::busy = true;
    }
    discord::User face = caller;
    face.voice_room.clear();
    avatar(list, ink, face, cx, cy, 94.0f, false);
    ui::text(list, ink.fonts.semibold, "Incoming call", cx, card.y + 292.0f, 26.0f, kCoral, gfx::Align::center);
    ui::text(list, ink.fonts.display, fit(ink.fonts.display, caller.name, 52.0f, card.w - 80.0f), cx, card.y + 364.0f,
             52.0f, kText, gfx::Align::center);
    ui::text(list, ink.fonts.regular, "Direct voice call", cx, card.y + 410.0f, 25.0f, kDim, gfx::Align::center);
    const ui::Hint hints[] = {{ui::Button::cross, "Answer"}, {ui::Button::circle, "Decline"}};
    ui::HintLayout layout;
    layout.size = 32.0f;
    layout.text_size = 22.0f;
    layout.cy = card.y + card.h - 50.0f;
    layout.item_gap = 34.0f;
    ui::draw_hints(list, ink.fonts, hint_glyphs(), hints, 2, card.x + card.w - 40.0f, true, layout);
}

} // namespace screens
