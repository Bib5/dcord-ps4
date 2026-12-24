// ps5-discord - What goes with a message: files from the console, a screenshot, a voice message.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "screens/attach.hpp"

#include <optional>
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/tween.hpp"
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
using Kind = discord::FileItem::Kind;
using Note = discord::VoiceNotes;

constexpr int kMost = 10; // files in one message
constexpr const char *kFolder = "\xF0\x9F\x93\x81", *kPicture = "\xF0\x9F\x96\xBC\xEF\xB8\x8F", *kFilm = "\xF0\x9F\x8E\xAC",
                     *kSound = "\xF0\x9F\x8E\xB5", *kPaper = "\xF0\x9F\x93\x84", *kMic = "\xF0\x9F\x8E\xA4",
                     *kBin = "\xF0\x9F\x97\x91\xEF\xB8\x8F";

const char *icon(Kind kind)
{
    switch (kind)
    {
    case Kind::folder:
        return kFolder;
    case Kind::image:
        return kPicture;
    case Kind::video:
        return kFilm;
    case Kind::audio:
        return kSound;
    default:
        return kPaper;
    }
}

std::string size_text(std::int64_t size)
{
    char out[32];
    std::snprintf(out, sizeof out, size >= 1048576 ? "%.1f MB" : "%.0f KB",
                  size >= 1048576 ? static_cast<double>(size) / 1048576.0 : std::max(1.0, static_cast<double>(size) / 1024.0));
    return out;
}

// A file's picture, or its kind's icon, filling r.
void picture(DrawList &list, const Ink &ink, const discord::FileItem &f, const Rect &r, float radius)
{
    const hui::app::ArtSet::Remote pic = !f.thumb.empty() && ink.art.remote ? ink.art.remote(fit_url(f.thumb, r.w, r.h)) : hui::app::ArtSet::Remote{};
    if (pic.texture != 0 && pic.w > 0 && pic.h > 0)
    {
        // Cropped to fill, as the chat shows a picture.
        const float want = r.w / r.h, have = static_cast<float>(pic.w) / static_cast<float>(pic.h);
        const float u = have > want ? want / have : 1.0f, v = have > want ? 1.0f : have / want;
        list.image(pic.texture, r, {(1.0f - u) * 0.5f, (1.0f - v) * 0.5f, u, v}, Color::rgb(0xffffff), radius);
        return;
    }
    list.rounded_rect(r, radius, kRaisedHigh);
    const float s = std::min(r.w, r.h) * 0.42f;
    emoji_picture(list, ink, icon(f.kind), std::string(), {r.cx() - s * 0.5f, r.cy() - s * 0.5f, s, s});
}

} // namespace

void waveform(DrawList &list, const std::vector<std::uint8_t> &points, const Rect &r, float at, Color on, Color off)
{
    constexpr float kBar = 5.0f, kStep = 9.0f;
    const int bars = std::max(1, static_cast<int>(r.w / kStep));
    for (int i = 0; i < bars; ++i)
    {
        int top = 0;
        const std::size_t n = points.size();
        for (std::size_t k = static_cast<std::size_t>(i) * n / static_cast<std::size_t>(bars);
             k < std::max(static_cast<std::size_t>(i + 1) * n / static_cast<std::size_t>(bars), static_cast<std::size_t>(i) * n / static_cast<std::size_t>(bars) + 1) && k < n; ++k)
            top = std::max(top, static_cast<int>(points[k]));
        const float h = std::max(kBar, r.h * static_cast<float>(top) / 255.0f);
        const bool lit = static_cast<float>(i) < at * static_cast<float>(bars);
        list.rounded_rect({r.x + static_cast<float>(i) * kStep, r.cy() - h * 0.5f, kBar, h}, kBar * 0.5f, lit ? on : off);
    }
}

std::string minutes(float seconds)
{
    const int s = static_cast<int>(seconds + 0.5f);
    char out[16];
    std::snprintf(out, sizeof out, "%d:%02d", s / 60, s % 60);
    return out;
}

void Attach::reset()
{
    if (mode_ == Mode::recorder && ink_.art.voice_notes != nullptr)
        ink_.art.voice_notes->discard();
    mode_ = Mode::closed;
    files_.clear();
    chosen_.clear();
    note_.clear();
    preview_ = false;
}

void Attach::open(const std::string &channel_id, const std::string &where, ui::Feedback &feedback)
{
    channel_ = channel_id;
    where_ = where;
    mode_ = Mode::menu;
    entry_ = 0;
    time_ = 0.0f;
    feedback.play(hui::audio::Cue::modal_open);
}

std::vector<Attach::Entry> Attach::entries(const discord::Snapshot &s) const
{
    std::vector<Entry> out{Entry::browse};
    if (s.shot.id != 0)
        out.push_back(Entry::paste);
    if (ink_.art.voice_notes != nullptr)
        out.push_back(Entry::voice);
    if (!files_.empty())
        out.push_back(Entry::clear);
    return out;
}

void Attach::attach(const discord::FileItem &file)
{
    const auto same = [&](const discord::FileItem &f) { return f.path == file.path; };
    if (files_.size() < kMost && std::none_of(files_.begin(), files_.end(), same))
        files_.push_back(file);
}

bool Attach::take_shot(const discord::Snapshot &s)
{
    if (s.shot.id == 0 || s.shot.id == seen_shot_)
        return false;
    seen_shot_ = s.shot.id;
    const std::size_t before = files_.size();
    attach(s.shot.file);
    return files_.size() > before;
}

void Attach::sent(std::vector<discord::Request> &requests)
{
    discord::Request r;
    r.kind = discord::Request::Kind::shot_used;
    requests.push_back(r); // the core lets go of the screenshot, if it was one of them
    files_.clear();
}

float Attach::tray_height() const
{
    return files_.empty() ? 0.0f : 132.0f;
}

void Attach::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, ui::Feedback &feedback,
                    std::vector<discord::Request> &requests)
{
    time_ += dt;
    if (mode_ == Mode::menu)
        update_menu(s, input, feedback, requests);
    else if (mode_ == Mode::browser)
        update_browser(s, input, feedback, requests);
    else if (mode_ == Mode::recorder)
        update_recorder(s, input, feedback, requests);
}

void Attach::update_menu(const discord::Snapshot &s, const hui::InputFrame &input, ui::Feedback &feedback,
                         std::vector<discord::Request> &requests)
{
    const std::vector<Entry> all = entries(s);
    entry_ = std::clamp(entry_, 0, static_cast<int>(all.size()) - 1);
    if (input.nav == Direction::up || input.nav == Direction::down)
    {
        const int next = entry_ + (input.nav == Direction::down ? 1 : -1);
        const bool ok = next >= 0 && next < static_cast<int>(all.size());
        entry_ = ok ? next : entry_;
        feedback.play(ok ? hui::audio::Cue::focus : hui::audio::Cue::error, 1.0f, 0.0f, ok ? 1.0f : 0.5f);
    }
    if (input.is_pressed(Action::back) || input.is_pressed(Action::jump_prev))
    {
        mode_ = Mode::closed;
        feedback.play(hui::audio::Cue::modal_close);
    }
    else if (input.is_pressed(Action::confirm))
        switch (all[static_cast<std::size_t>(entry_)])
        {
        case Entry::browse:
            mode_ = Mode::browser;
            chosen_ = files_;
            places_.clear();
            parents_.clear();
            place_ = 0;
            note_.clear();
            go("", requests);
            feedback.play(hui::audio::Cue::open);
            break;
        case Entry::paste:
            attach(s.shot.file);
            seen_shot_ = s.shot.id;
            mode_ = Mode::closed;
            feedback.play(hui::audio::Cue::select);
            break;
        case Entry::voice:
            mode_ = Mode::recorder;
            if (!s.voice.active())
                ink_.art.voice_notes->record();
            feedback.play(hui::audio::Cue::open);
            break;
        case Entry::clear:
            files_.clear();
            mode_ = Mode::closed;
            feedback.play(hui::audio::Cue::erase);
            break;
        }
}

// ---- the browser

const discord::FileList *Attach::listing(const discord::Snapshot &s) const
{
    return s.files && s.files->at == path_ ? s.files.get() : nullptr;
}

void Attach::go(const std::string &path, std::vector<discord::Request> &requests)
{
    path_ = path;
    focus_ = top_ = 0;
    preview_ = false;
    note_.clear();
    discord::Request r;
    r.kind = discord::Request::Kind::list_files;
    r.content = path;
    r.channel_id = channel_;
    requests.push_back(r);
}

void Attach::leave_browser(const discord::Snapshot &s)
{
    mode_ = Mode::closed;
    if (const discord::FileList *l = listing(s); l != nullptr && ink_.art.forget)
        for (const discord::FileItem &f : l->items) // a gallery's worth of pictures; the tray asks again for its own
            if (!f.thumb.empty())
                ink_.art.forget(f.thumb);
}

void Attach::update_browser(const discord::Snapshot &s, const hui::InputFrame &input, ui::Feedback &feedback,
                            std::vector<discord::Request> &requests)
{
    const discord::FileList *l = listing(s);
    if (path_.empty() && l != nullptr) // the places are here: into the first
    {
        places_ = l->items;
        if (!places_.empty())
            go(places_[0].path, requests);
        return;
    }
    const int n = l != nullptr ? static_cast<int>(l->items.size()) : 0;
    focus_ = std::clamp(focus_, 0, std::max(0, n - 1));
    const discord::FileItem *at = n > 0 ? &l->items[static_cast<std::size_t>(focus_)] : nullptr;
    if (preview_)
    {
        if (at == nullptr || input.is_pressed(Action::back) || input.is_pressed(Action::west) || input.is_pressed(Action::confirm))
        {
            preview_ = false;
            if (at != nullptr && ink_.art.forget)
                ink_.art.forget("file://" + at->path);
            feedback.play(hui::audio::Cue::back);
        }
        return;
    }
    const int cols = columns(), rows_shown = grid() ? 3 : 10;
    if (input.nav != Direction::none)
    {
        const int before = focus_;
        if (input.nav == Direction::left && focus_ % cols > 0)
            --focus_;
        else if (input.nav == Direction::right && focus_ % cols < cols - 1 && focus_ + 1 < n)
            ++focus_;
        else if (input.nav == Direction::up && focus_ >= cols)
            focus_ -= cols;
        else if (input.nav == Direction::down && focus_ / cols < (n - 1) / cols)
            focus_ = std::min(focus_ + cols, n - 1);
        note_.clear();
        const bool moved = focus_ != before;
        feedback.play(moved ? hui::audio::Cue::focus : hui::audio::Cue::error, 1.0f, 0.0f, moved ? 1.0f : 0.5f);
        top_ = std::clamp(top_, focus_ / cols - rows_shown + 1, focus_ / cols);
    }
    const auto chosen = [&](const discord::FileItem &f)
    { return std::find_if(chosen_.begin(), chosen_.end(), [&](const discord::FileItem &c) { return c.path == f.path; }); };
    // Why this file cannot go, or "".
    const auto refused = [&](const discord::FileItem &f) -> std::string
    {
        if (f.size > static_cast<std::int64_t>(l->limit_mib) << 20)
            return f.name + " is " + size_text(f.size) + ". The limit here is " + std::to_string(l->limit_mib) + " MB.";
        if (f.size == 0)
            return f.name + " is empty.";
        return chosen_.size() >= kMost ? "A message takes at most 10 files." : "";
    };
    if (input.is_pressed(Action::back))
    {
        feedback.play(hui::audio::Cue::back);
        if (parents_.empty())
            return leave_browser(s);
        const auto [path, focus] = parents_.back();
        parents_.pop_back();
        go(path, requests);
        focus_ = focus, top_ = std::max(0, focus - rows_shown + 1);
    }
    else if (input.is_pressed(Action::page_next) || input.is_pressed(Action::page_prev))
    {
        const int next = place_ + (input.is_pressed(Action::page_next) ? 1 : -1);
        if (next < 0 || next >= static_cast<int>(places_.size()))
            return feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        place_ = next;
        parents_.clear();
        go(places_[static_cast<std::size_t>(next)].path, requests);
        feedback.play(hui::audio::Cue::tab);
    }
    else if (input.is_pressed(Action::jump_next) || input.is_pressed(Action::menu)) // done: into the tray
    {
        if (chosen_.empty() && at != nullptr && at->kind != Kind::folder) // nothing marked: the one in focus
        {
            if (note_ = refused(*at); note_.empty())
                chosen_.push_back(*at);
        }
        if (chosen_.empty())
            return feedback.play(hui::audio::Cue::error);
        files_ = chosen_;
        leave_browser(s);
        feedback.play(hui::audio::Cue::select);
    }
    else if (at == nullptr)
        return;
    else if (input.is_pressed(Action::west) && at->kind == Kind::image)
    {
        preview_ = true;
        feedback.play(hui::audio::Cue::open);
    }
    else if (input.is_pressed(Action::confirm) && at->kind == Kind::folder)
    {
        parents_.push_back({path_, focus_});
        go(at->path, requests);
        feedback.play(hui::audio::Cue::open);
    }
    else if (input.is_pressed(Action::confirm))
    {
        if (const auto c = chosen(*at); c != chosen_.end())
        {
            chosen_.erase(c);
            feedback.play(hui::audio::Cue::favorite_off);
        }
        else if (note_ = refused(*at); note_.empty())
        {
            chosen_.push_back(*at);
            feedback.play(hui::audio::Cue::select);
        }
        else
            feedback.play(hui::audio::Cue::error);
    }
}

// ---- the recorder

void Attach::update_recorder(const discord::Snapshot &s, const hui::InputFrame &input, ui::Feedback &feedback,
                             std::vector<discord::Request> &requests)
{
    Note *const notes = ink_.art.voice_notes;
    const Note::Take take = notes->take();
    if (input.is_pressed(Action::back))
    {
        notes->discard();
        mode_ = Mode::closed;
        feedback.play(hui::audio::Cue::modal_close);
    }
    else if (take.state == Note::State::recording && (input.is_pressed(Action::confirm) || input.is_pressed(Action::jump_next)))
    {
        notes->stop();
        feedback.play(hui::audio::Cue::toggle);
    }
    else if (take.state == Note::State::ready && (input.is_pressed(Action::confirm) || input.is_pressed(Action::jump_next)))
    {
        discord::Request r;
        r.kind = discord::Request::Kind::upload;
        r.channel_id = channel_;
        discord::FileItem f;
        f.kind = Kind::audio, f.name = "voice-message.ogg", f.path = take.path;
        r.files.push_back(f);
        r.waveform = take.waveform;
        r.seconds = take.seconds;
        requests.push_back(r);
        notes->sent();
        mode_ = Mode::closed;
        feedback.play(hui::audio::Cue::select);
    }
    else if (take.state == Note::State::ready && input.is_pressed(Action::west))
        notes->play("");
    else if ((take.state == Note::State::ready && input.is_pressed(Action::north)) ||
             ((take.state == Note::State::failed || take.state == Note::State::idle) && input.is_pressed(Action::confirm)))
    {
        if (s.voice.active())
            return feedback.play(hui::audio::Cue::error);
        notes->discard();
        notes->record();
        feedback.play(hui::audio::Cue::toggle);
    }
}

// ---- drawing

void Attach::draw(const discord::Snapshot &s, DrawList &list, const Rect &bar) const
{
    if (mode_ == Mode::menu)
        draw_menu(s, list, bar);
    else if (mode_ == Mode::browser)
        draw_browser(s, list);
    else if (mode_ == Mode::recorder)
        draw_recorder(list, bar);
}

void Attach::draw_tray(DrawList &list, const Rect &bar) const
{
    if (files_.empty())
        return;
    const Rect tray{bar.x, bar.y - tray_height(), bar.w, tray_height() - 12.0f};
    const motion::Slide in(list, motion::key("tray"), 0.0f, 70.0f);
    list.rounded_rect(tray, 22.0f, kRaised);
    float x = tray.x + 14.0f;
    std::int64_t size = 0;
    for (const discord::FileItem &f : files_)
    {
        size += f.size;
        const Rect r{x, tray.y + 14.0f, 150.0f, tray.h - 28.0f};
        if (r.x + r.w > tray.x + tray.w - 330.0f)
            continue; // counted at the right
        picture(list, ink_, f, r, 12.0f);
        if (f.kind != Kind::image)
        {
            list.gradient_rect({r.x, r.y + r.h - 40.0f, r.w, 40.0f}, 12.0f, Color::rgb(0, 0.0f), Color::rgb(0, 0.7f));
            ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, f.name, 17.0f, r.w - 16.0f), r.x + 8.0f, r.y + r.h - 9.0f, 17.0f, kText);
        }
        x += r.w + 12.0f;
    }
    const float right = tray.x + tray.w - 26.0f;
    ui::text(list, ink_.fonts.semibold, files_.size() == 1 ? "1 file" : std::to_string(files_.size()) + " files", right, tray.cy() - 2.0f, 25.0f,
             kText, gfx::Align::right);
    ui::text(list, ink_.fonts.regular, size_text(size), right, tray.cy() + 28.0f, 21.0f, kDim, gfx::Align::right);
}

void Attach::draw_menu(const discord::Snapshot &s, DrawList &list, const Rect &bar) const
{
    const std::vector<Entry> all = entries(s);
    const float row_h = 92.0f;
    const Rect panel{bar.x, bar.y - 16.0f - row_h * static_cast<float>(all.size()) - 32.0f, 640.0f, row_h * static_cast<float>(all.size()) + 32.0f};
    const motion::Pop in(list, motion::key("attach"), panel, 0.5f);
    list.shadow(panel, 24.0f, 40.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(panel, 24.0f, kRaised);
    for (int i = 0; i < static_cast<int>(all.size()); ++i)
    {
        const Rect row{panel.x + 16.0f, panel.y + 16.0f + row_h * static_cast<float>(i), panel.w - 32.0f, row_h - 8.0f};
        const char *mark = kFolder, *title = "Upload files";
        std::string line = "Screenshots, videos, USB";
        switch (all[static_cast<std::size_t>(i)])
        {
        case Entry::browse:
            break;
        case Entry::paste:
            mark = nullptr, title = "Paste screenshot";
            line = "Kept for " + std::to_string(std::max(1, s.shot.left_s / 60)) + " more min";
            picture(list, ink_, s.shot.file, {row.x + 14.0f, row.cy() - 29.0f, 104.0f, 58.0f}, 8.0f);
            break;
        case Entry::voice:
            mark = kMic, title = "Voice message";
            line = s.voice.active() ? "Leave the call to record one" : "Record with your headset";
            break;
        case Entry::clear:
            mark = kBin, title = "Remove attachments";
            line = files_.size() == 1 ? "1 file" : std::to_string(files_.size()) + " files";
            break;
        }
        if (mark != nullptr)
            emoji_picture(list, ink_, mark, std::string(), {row.x + 46.0f, row.cy() - 21.0f, 42.0f, 42.0f});
        ui::text(list, ink_.fonts.semibold, title, row.x + 140.0f, row.cy() - 3.0f, 28.0f, kText);
        ui::text(list, ink_.fonts.regular, line, row.x + 140.0f, row.cy() + 28.0f, 21.0f, kDim);
        if (i == entry_)
            focus_outline(list, row, 16.0f, 1.0f);
    }
}

void Attach::draw_browser(const discord::Snapshot &s, DrawList &list) const
{
    const motion::Slide rise(list, motion::key("browser"), 0.0f, 80.0f, 20.0f);
    list.rounded_rect({0, 0, 1920, 1200}, 0.0f, kGround);
    const discord::FileList *l = listing(s);
    ui::text(list, ink_.fonts.display, "Upload to " + where_, kMargin, 92.0f, 50.0f, kText);
    // What is chosen so far.
    std::int64_t size = 0;
    for (const discord::FileItem &f : chosen_)
        size += f.size;
    if (!chosen_.empty())
        ui::text(list, ink_.fonts.semibold, std::to_string(chosen_.size()) + " of 10  ·  " + size_text(size), 1920.0f - kMargin, 88.0f, 28.0f, kCoral,
                 gfx::Align::right);
    // The places, one after another; L1 and R1 go through them.
    float x = kMargin;
    for (int i = 0; i < static_cast<int>(places_.size()); ++i)
    {
        const std::string &name = places_[static_cast<std::size_t>(i)].name;
        const float w = ink_.fonts.semibold.measure(name, 25.0f) + 52.0f;
        if (i == place_)
            list.rounded_rect(motion::to(motion::key("attach-place"), Rect{x, 122.0f, w, 52.0f}, 26.0f), 26.0f, kRaisedHigh);
        ui::text(list, ink_.fonts.semibold, name, x + 26.0f, 157.0f, 25.0f, i == place_ ? kText : kDim);
        x += w + 10.0f;
    }
    if (!parents_.empty()) // inside a folder: where
        ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, path_, 23.0f, 900.0f), 1920.0f - kMargin, 156.0f, 23.0f, kFaint, gfx::Align::right);

    const Rect area{kMargin, 200.0f, 1920.0f - 2.0f * kMargin, 780.0f};
    if (l == nullptr)
        spinner(list, area.cx(), area.cy(), 44.0f, time_);
    else if (l->items.empty())
        ui::paragraph(list, ink_.fonts.regular,
                      l->denied && !grid() ? "Dcord can't read this folder. Turn on Enable PayLoader Server in GoldHEN, then restart Dcord."
                      : l->denied ? "No screenshots or videos here yet. If you have some, turn on Enable PayLoader Server in GoldHEN and restart Dcord."
                                  : "Nothing here.",
                      area.cx(), area.cy() - 30.0f, 28.0f, 900.0f, 40.0f, kDim, 3, gfx::Align::center);
    // Each folder's files come in anew, and the rows glide as the focus goes down.
    const std::string folder = l != nullptr ? path_ : std::string();
    const float since = 0.7f * motion::since(motion::key("files", folder), 0.7f);
    const float top = motion::to(motion::key("files-top", folder), static_cast<float>(top_), 20.0f);
    const motion::Key scrolls = motion::key("files-list", folder);
    list.push_clip({0.0f, area.y - 14.0f, 1920.0f, area.h + 14.0f});
    const auto is_chosen = [&](const discord::FileItem &f)
    {
        for (std::size_t i = 0; i < chosen_.size(); ++i)
            if (chosen_[i].path == f.path)
                return static_cast<int>(i) + 1;
        return 0;
    };
    // The number a chosen file will have in the message.
    const auto number = [&](int k, float cx, float cy)
    {
        const motion::Pop pop(list, motion::key("chosen", k), {cx - 20.0f, cy - 20.0f, 40.0f, 40.0f});
        list.circle(cx, cy, 20.0f, kCoral);
        ui::text(list, ink_.fonts.semibold, std::to_string(k), cx, cy + 8.0f, 23.0f, kOnCoral, gfx::Align::center);
    };
    LateOutline late;
    if (l != nullptr && grid())
    {
        const float gap = 18.0f, w = (area.w - gap * 4.0f) / 5.0f, h = w * 9.0f / 16.0f, step = h + 62.0f;
        for (int row = static_cast<int>(top); static_cast<float>(row) < top + 3.0f; ++row)
            for (int col = 0; col < 5 && row * 5 + col < static_cast<int>(l->items.size()); ++col)
            {
                const int i = row * 5 + col;
                const discord::FileItem &f = l->items[static_cast<std::size_t>(i)];
                const Rect r{area.x + (w + gap) * static_cast<float>(col), area.y + step * (static_cast<float>(row) - top), w, h};
                const bool large = f.size > static_cast<std::int64_t>(l->limit_mib) << 20;
                const motion::Enter in(list, (row - top_) * 3 + col, since);
                std::optional<motion::Lift> up(std::in_place, list, motion::key("file", f.path), r, 12.0f, i == focus_);
                if (large)
                    list.push_opacity(0.45f);
                picture(list, ink_, f, r, 12.0f);
                ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, f.game, 20.0f, w), r.x + 2.0f, r.y + h + 25.0f, 20.0f, kText);
                ui::text(list, ink_.fonts.regular, f.when + (f.kind == Kind::video ? "  ·  " + size_text(f.size) : ""), r.x + 2.0f, r.y + h + 48.0f,
                         18.0f, kDim);
                if (large)
                    list.pop_opacity();
                if (const int k = is_chosen(f); k != 0)
                    number(k, r.x + w - 28.0f, r.y + 28.0f);
                up.reset();
                if (i == focus_)
                    late = {motion::lifted(r), 12.0f, 1.0f, {scrolls, 0.0f, step * top}};
            }
    }
    else if (l != nullptr)
        for (int i = static_cast<int>(top); static_cast<float>(i) < top + 10.0f && i < static_cast<int>(l->items.size()); ++i)
        {
            const discord::FileItem &f = l->items[static_cast<std::size_t>(i)];
            const Rect r{area.x, area.y + 78.0f * (static_cast<float>(i) - top), area.w, 70.0f};
            const motion::Enter in(list, i - top_, since);
            const bool large = f.kind != Kind::folder && f.size > static_cast<std::int64_t>(l->limit_mib) << 20;
            list.rounded_rect(r, 14.0f, kRaised);
            if (f.thumb.empty())
                emoji_picture(list, ink_, icon(f.kind), std::string(), {r.x + 34.0f, r.cy() - 18.0f, 36.0f, 36.0f});
            else
                picture(list, ink_, f, {r.x + 10.0f, r.y + 8.0f, 84.0f, r.h - 16.0f}, 8.0f);
            ui::text(list, ink_.fonts.semibold, fit(ink_.fonts.semibold, f.name, 25.0f, r.w - 420.0f), r.x + 116.0f, r.cy() + 9.0f, 25.0f,
                     large ? kFaint : kText);
            if (f.kind != Kind::folder)
                ui::text(list, ink_.fonts.regular, size_text(f.size), r.x + r.w - 84.0f, r.cy() + 8.0f, 22.0f, large ? kCoral : kDim, gfx::Align::right);
            if (const int k = is_chosen(f); k != 0)
                number(k, r.x + r.w - 40.0f, r.cy());
            if (i == focus_)
                late = {r, 14.0f, 1.0f, {scrolls, 0.0f, 78.0f * top}};
        }
    late.draw(list);
    list.pop_clip();
    const std::string left = !note_.empty() ? note_ : l != nullptr ? "Up to " + std::to_string(l->limit_mib) + " MB a file here" : std::string();
    ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, left, 23.0f, 860.0f), kMargin, kHintsBaseline + 8.0f, 23.0f, note_.empty() ? kFaint : kCoral);

    const discord::FileItem *at = l != nullptr && focus_ < static_cast<int>(l->items.size()) ? &l->items[static_cast<std::size_t>(focus_)] : nullptr;
    ui::Hint hints[6];
    int n = 0;
    if (at != nullptr)
        hints[n++] = {ui::Button::cross, at->kind == Kind::folder ? "Open" : is_chosen(*at) != 0 ? "Unselect" : "Select"};
    if (at != nullptr && at->kind == Kind::image)
        hints[n++] = {ui::Button::square, "Preview"};
    hints[n++] = {ui::Button::r2, "Attach"};
    hints[n++] = {ui::Button::r1, "Next place"};
    hints[n++] = {ui::Button::circle, parents_.empty() ? "Close" : "Back"};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, n, 1920.0f - kMargin, true, layout);

    if (preview_ && at != nullptr)
    {
        const motion::Pop in(list, motion::key("preview", at->path), {80.0f, 40.0f, 1760.0f, 950.0f}, 0.97f);
        hui::app::ArtSet::Remote pic = ink_.art.remote ? ink_.art.remote("file://" + at->path) : hui::app::ArtSet::Remote{};
        if (pic.texture == 0 && ink_.art.remote && !at->thumb.empty())
            pic = ink_.art.remote(at->thumb); // meanwhile
        if (pic.texture != 0 && pic.w > 0 && pic.h > 0)
        {
            const Rect full{80.0f, 40.0f, 1760.0f, 950.0f};
            const float k = std::min(full.w / static_cast<float>(pic.w), full.h / static_cast<float>(pic.h));
            const float w = static_cast<float>(pic.w) * k, h = static_cast<float>(pic.h) * k;
            list.image(pic.texture, {full.cx() - w * 0.5f, full.cy() - h * 0.5f, w, h}, gfx::kFullUv, Color::rgb(0xffffff), 12.0f);
        }
        else
            spinner(list, 960.0f, 520.0f, 44.0f, time_);
        const ui::Hint close[] = {{ui::Button::circle, "Close"}};
        ui::draw_hints(list, ink_.fonts, hint_glyphs(), close, 1, 1920.0f - kMargin, true, layout);
    }
}

void Attach::draw_recorder(DrawList &list, const Rect &bar) const
{
    const Note::Take take = ink_.art.voice_notes->take();
    const Rect card{bar.x, bar.y + bar.h - 300.0f, bar.w, 300.0f};
    const motion::Pop in(list, motion::key("recorder"), card, 0.6f);
    list.shadow(card, 26.0f, 44.0f, Color::rgb(0, 0.5f));
    list.rounded_rect(card, 26.0f, kRaised);
    const bool recording = take.state == Note::State::recording, ready = take.state == Note::State::ready;
    std::string url;
    float at = 0.0f;
    const bool playing = ready && ink_.art.voice_notes->playing(url, at) && url.empty();
    if (recording)
        list.circle(card.x + 48.0f, card.y + 54.0f, 11.0f, kDnd);
    ui::text(list, ink_.fonts.display,
             recording ? "Recording" : ready ? "Voice message" : take.state == Note::State::failed ? "Nothing recorded" : "Voice message",
             card.x + (recording ? 74.0f : 36.0f), card.y + 68.0f, 40.0f, kText);
    if (recording || ready)
    {
        ui::text(list, ink_.fonts.semibold, minutes(playing ? std::max(0.0f, at) * take.seconds : take.seconds), card.x + card.w - 36.0f, card.y + 66.0f,
                 36.0f, recording ? kText : kDim, gfx::Align::right);
        const Rect shape{card.x + 36.0f, card.y + 96.0f, card.w - 72.0f, 96.0f};
        if (recording) // the last few seconds, moving in from the right
        {
            const std::size_t shown = static_cast<std::size_t>(shape.w / 9.0f);
            std::vector<std::uint8_t> last(shown, 0);
            const std::size_t n = std::min(shown, take.waveform.size());
            std::copy(take.waveform.end() - static_cast<std::ptrdiff_t>(n), take.waveform.end(), last.end() - static_cast<std::ptrdiff_t>(n));
            waveform(list, last, shape, 1.0f, kCoral, kCoral);
        }
        else
            waveform(list, take.waveform, shape, playing ? at : 0.0f, kCoral, kFaint);
    }
    else
        ui::paragraph(list, ink_.fonts.regular,
                      take.state == Note::State::failed ? take.error : "You are in a call, which uses the microphone. Leave it to record a voice message.",
                      card.x + 38.0f, card.y + 124.0f, 27.0f, card.w - 76.0f, 38.0f, kDim, 2, gfx::Align::left);
    ui::Hint hints[4];
    int n = 0;
    if (recording)
        hints[n++] = {ui::Button::cross, "Stop"};
    else if (ready)
    {
        hints[n++] = {ui::Button::cross, "Send"};
        hints[n++] = {ui::Button::square, playing ? "Stop" : "Listen"};
        hints[n++] = {ui::Button::triangle, "Record again"};
    }
    else if (take.state == Note::State::failed)
        hints[n++] = {ui::Button::cross, "Try again"};
    hints[n++] = {ui::Button::circle, recording || ready ? "Discard" : "Close"};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = card.y + card.h - 48.0f;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, n, card.x + card.w - 34.0f, true, layout);
}

} // namespace screens
