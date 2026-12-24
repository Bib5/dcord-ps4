// ps5-discord - A channel or DM: read history, act on a message, reply.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/tween.hpp"
#include "discord/request.hpp"
#include "screens/attach.hpp"
#include "screens/embed.hpp"
#include "screens/draw.hpp"
#include "screens/emoji_picker.hpp"
#include "screens/keyboard.hpp"
#include "screens/people.hpp"

namespace screens
{

class Chat
{
  public:
    Chat(const Ink &ink, Members &members);

    // Drop drafts and interaction state when the signed-in account changes.
    // False while the native keyboard is closing; retry before using the new account.
    bool reset_account();

    // guild_id empty: a DM channel.
    const std::string &channel() const
    {
        return channel_id_;
    }
    // The channel under the focus in the list of channels; empty anywhere else.
    std::string focused(const discord::Snapshot &snapshot) const;
    const std::string &guild() const
    {
        return guild_id_;
    }
    bool dm() const // a DM channel
    {
        return guild_id_.empty();
    }
    void open(const discord::Snapshot &snapshot, const std::string &guild_id, const std::string &channel_id,
              std::vector<discord::Request> &requests);
    // Returns false when the screen asks to be left (Circle with nothing open).
    bool update(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt,
                hui::ui::Feedback &feedback, std::vector<discord::Request> &requests);
    void draw(const discord::Snapshot &snapshot, DrawList &list) const;
    // The sheets that are up, a bit each: one that closes fades away.
    unsigned sheets() const
    {
        const bool quiet = mode_ == Mode::browse || mode_ == Mode::typing || mode_ == Mode::actions; // the menu fades itself
        return (quiet ? 0u : 1u << static_cast<int>(mode_)) | (attach_.active() ? 1u << 12 : 0u);
    }
    // Another number once another conversation is open: a change of scene.
    int page() const
    {
        return page_;
    }
    // Square (or Cross on the DM's profile) asked for voice: once, then false.
    bool take_voice()
    {
        const bool out = voice_;
        voice_ = false;
        return out;
    }

    // Someone whose profile was asked for: once.
    std::optional<discord::User> take_person()
    {
        std::optional<discord::User> out = std::move(person_);
        person_.reset();
        return out;
    }
    bool shows_members() const
    {
        return mode_ == Mode::members;
    }
    // A server to open, from an invite's menu: once, then "".
    std::string take_guild()
    {
        std::string out;
        out.swap(open_guild_);
        return out;
    }

  private:
    struct Row // one laid-out message, page coordinates measured up from the composer
    {
        int index;    // into the channel's messages
        float bottom; // distance from the list's bottom edge to the row's bottom
        float height;
        bool grouped; // continues the previous author's run: no avatar or name
    };
    enum class Mode
    {
        browse,  // moving between messages
        actions, // the action menu of the focused message is open
        typing,  // the system keyboard is up over the app
        keys,    // the app's own keyboard is up
        channels, // the server's channel list is open (Options)
        members,  // the list of members is open at the right (D-pad right)
        image,    // the focused message's pictures, full screen
        emoji,    // the emoji picker: to react, or into the keyboard's text
    };

    const std::vector<discord::Message> &messages(const discord::Snapshot &snapshot) const;
    std::vector<Row> layout(const discord::Snapshot &snapshot) const;
    float row_height(const discord::Snapshot &snapshot, int index, bool grouped) const;
    Rect row_rect(const Row &row) const; // on screen, scroll applied
    std::pair<float, float> focus_range(const Row &row) const; // scroll values that keep the row in view
    float reaction_width(const discord::Reaction &r) const;
    static const discord::Rich &words(const discord::Message &m); // its text, with the markdown read
    Page page(const discord::Snapshot &s, const discord::Message &m, float width) const;
    Size body(const discord::Snapshot &s, const discord::Message &m, float width, DrawList *list = nullptr, float x = 0.0f,
              float y = 0.0f) const;
    Size file_card(const Page &on, const discord::Attachment &a, DrawList *list, float x, float y) const;
    bool can_send(const discord::Snapshot &s) const;
    bool start_typing(const discord::Snapshot &s, hui::ui::Feedback &feedback);
    const discord::User *dm_person(const discord::Snapshot &s) const;
    std::vector<const discord::Channel *> chips(const discord::Snapshot &snapshot) const;

    std::string channel_name(const discord::Snapshot &s) const;
    void draw_header(const discord::Snapshot &snapshot, DrawList &list) const;
    void draw_message(const discord::Snapshot &snapshot, DrawList &list, const Row &row, const Rect &r,
                      bool focused) const;
    void draw_composer(const discord::Snapshot &snapshot, DrawList &list) const;
    void draw_actions(const discord::Snapshot &snapshot, DrawList &list, const Rect &anchor) const;
    void draw_image(const discord::Snapshot &snapshot, DrawList &list) const;
    void draw_clip(const std::string &still, int w, int h, const std::string &about, bool more, DrawList &list) const;
    void stop_clip();

    float list_bottom() const; // the history's bottom: the tray of files takes some of it
    void send(const discord::Snapshot &s, hui::ui::Feedback &feedback, std::vector<discord::Request> &requests);

    const Ink &ink_;
    Attach attach_; // L2: files, a screenshot, a voice message
    Keyboard keys_; // the app's own keyboard, when the system one is not there
    EmojiPicker picker_;
    // What a pick does: react to the focused message, or go into the text (the app
    // keyboard's, or the message bar's from L3).
    enum class PickFor
    {
        react,
        keys,
        draft,
    };
    PickFor pick_for_ = PickFor::react;
    void open_picker(const discord::Snapshot &s, PickFor pick_for, std::vector<discord::Request> &requests);

    int list_index_ = 0;        // focused row of the channel list
    bool clip_on_ = false;      // a video from the message is open in the viewer
    float clip_controls_ = 0.0f; // seconds that its controls still show
    static constexpr float kClipControls = 3.0f;
    int above_dock_ = 0;        // the row that Up goes back to from the call's buttons
    hui::tween::Spring list_scroll_;
    void draw_channel_list(const discord::Snapshot &s, DrawList &list) const;
    float left() const; // the chat's left edge: past the channel list in a server
    float right() const; // and its right one: before the members, while they are open
    void draw_typing(const discord::Snapshot &s, DrawList &list, float before) const;
    void follow_list(const discord::Snapshot &s, float dt);
    std::string guild_id_;
    std::string channel_id_;
    Mode mode_ = Mode::browse;
    int focus_ = -1;  // focused message index; -1 is the composer
    std::string focus_id_;        // the focused message last frame, and its index: a changed list
    int focus_at_ = -1;           // keeps the focus on it
    std::string editing_id_;      // the own message the keyboard is rewriting
    std::string draft_before_edit_;
    bool delete_armed_ = false;   // Delete pressed once: the next press deletes
    float size_note_ = 0.0f;      // seconds the text-size note stays up
    std::string older_asked_for_; // the oldest id an older page was requested above
    int action_ = 0;  // focused entry in the action menu (actions, then reactions)
    int image_at_ = 0; // the picture shown full screen, among the message's
    std::string reply_to_; // message id the composer answers
    hui::tween::Spring scroll_; // pixels the list is pushed down (history above revealed)
    hui::tween::Spring menu_show_;
    int page_ = 0;
    float since_ = 10.0f;     // seconds since this conversation came up
    std::string newest_;      // the last message, one frame ago
    hui::tween::Spring grow_; // how far below its place the list is, while new messages push it up
    bool voice_ = false; // see take_voice
    std::string open_guild_; // see take_guild
    std::optional<discord::User> person_;
    Members &members_;
    std::set<std::string> asked_;    // invites looked up already
    std::string typed_;       // what was in the message bar one frame ago
    float typing_wait_ = 0.0f; // until the others are told again that we write
    std::set<std::string> revealed_; // messages whose spoilers show
};

} // namespace screens
