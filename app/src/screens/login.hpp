// ps5-discord - Signing in as on the PC: the form at the left, the QR code at the right.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

#include "core/input.hpp"
#include "discord/request.hpp"
#include "screens/draw.hpp"
#include "screens/keyboard.hpp"
#include "ui/feedback.hpp"

namespace screens
{

class Login
{
  public:
    explicit Login(const Ink &ink) : ink_(ink), keys_(ink) {}

    void update(const discord::Snapshot &snapshot, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                std::vector<discord::Request> &requests);
    void draw(const discord::Snapshot &snapshot, DrawList &list, float time) const;
    void forget(); // signed in, or left: what was typed goes
    unsigned sheets() const // a bit each: one that closes fades away
    {
        return (typing_ ? 1u : 0u) | (second_ ? 2u : 0u);
    }

    bool at_the_start() const { return !typing_ && !second_ && !busy_; } // Circle has nothing to go back to here

  private:
    enum Item
    {
        email,
        password,
        show,
        code,
        sms,
        backup,
        submit,
    };
    std::vector<Item> items() const; // what the focus moves over, top to bottom
    void type(Item item);
    void send(const discord::Snapshot &snapshot, discord::Request::Kind kind, std::vector<discord::Request> &requests);

    const Ink &ink_;
    Keyboard keys_;
    bool typing_ = false;
    Item typing_in_ = email;
    std::string email_, password_, code_;
    bool shown_ = false;       // the password in clear
    bool second_ = false;      // Discord asked for a code
    bool can_sms_ = false, can_backup_ = false, by_sms_ = false, by_backup_ = false;
    int focus_ = 0;
    bool busy_ = false;
    float waited_ = 0.0f;
    std::uint64_t seen_ = 0;   // the last answer taken from the snapshot
    std::string message_;
    bool message_good_ = false;
};

} // namespace screens
