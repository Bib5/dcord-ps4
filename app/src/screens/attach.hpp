// ps5-discord - What goes with a message: files from the console, a screenshot, a voice message.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

#include "core/input.hpp"
#include "discord/request.hpp"
#include "discord/voice_notes.hpp"
#include "screens/draw.hpp"
#include "ui/feedback.hpp"

namespace screens
{

// The + menu (L2 in a chat), the file browser and the recorder it opens, and the tray of
// chosen files above the message bar. Nothing is sent from the tray by itself.
class Attach
{
  public:
    explicit Attach(const Ink &ink) : ink_(ink) {}

    void reset(); // another chat, or another account
    void open(const std::string &channel_id, const std::string &where, hui::ui::Feedback &feedback);
    bool active() const // the menu, the browser or the recorder has the input
    {
        return mode_ != Mode::closed;
    }
    void update(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                std::vector<discord::Request> &requests);
    void draw(const discord::Snapshot &snapshot, DrawList &list, const Rect &bar) const;

    const std::vector<discord::FileItem> &files() const
    {
        return files_;
    }
    // A screenshot taken since the last look goes into the tray, once. True when one did.
    bool take_shot(const discord::Snapshot &snapshot);
    void sent(std::vector<discord::Request> &requests); // the tray went out: it empties
    float tray_height() const;
    void draw_tray(DrawList &list, const Rect &bar) const;

  private:
    enum class Mode
    {
        closed,
        menu,
        browser,
        recorder,
    };
    enum class Entry
    {
        browse,
        paste,
        voice,
        clear,
    };
    std::vector<Entry> entries(const discord::Snapshot &s) const;
    bool grid() const // the gallery: pictures side by side
    {
        return path_ == "shots:" || path_ == "videos:";
    }
    int columns() const
    {
        return grid() ? 5 : 1;
    }
    const discord::FileList *listing(const discord::Snapshot &s) const; // of path_, null while it loads
    void go(const std::string &path, std::vector<discord::Request> &requests);
    void leave_browser(const discord::Snapshot &s);
    void attach(const discord::FileItem &file);
    void update_menu(const discord::Snapshot &, const hui::InputFrame &, hui::ui::Feedback &, std::vector<discord::Request> &);
    void update_browser(const discord::Snapshot &, const hui::InputFrame &, hui::ui::Feedback &, std::vector<discord::Request> &);
    void update_recorder(const discord::Snapshot &, const hui::InputFrame &, hui::ui::Feedback &, std::vector<discord::Request> &);
    void draw_menu(const discord::Snapshot &s, DrawList &list, const Rect &bar) const;
    void draw_browser(const discord::Snapshot &s, DrawList &list) const;
    void draw_recorder(DrawList &list, const Rect &bar) const;

    const Ink &ink_;
    Mode mode_ = Mode::closed;
    std::string channel_, where_; // where_: "#general"
    int entry_ = 0;
    std::vector<discord::FileItem> files_; // the tray, in the order they were chosen
    int seen_shot_ = 0;                    // the last screenshot that went in by itself
    float time_ = 0.0f;

    // The browser.
    std::vector<discord::FileItem> places_, chosen_;
    int place_ = 0;
    std::string path_;
    std::vector<std::pair<std::string, int>> parents_; // the folders above, and the focus in each
    int focus_ = 0, top_ = 0;                          // top_: the first row on screen
    bool preview_ = false;
    std::string note_; // why a file cannot go
};

// A voice message's shape as bars; at (0..1) is lit up to there.
void waveform(DrawList &list, const std::vector<std::uint8_t> &points, const Rect &r, float at, Color on, Color off);
// 75 -> "1:15"
std::string minutes(float seconds);

} // namespace screens
