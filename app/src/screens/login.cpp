// ps5-discord - Signing in as on the PC: the form at the left, the QR code at the right.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Both work at once, as on Discord's own page. The password goes to the core and from there to
// Discord only; it is wiped here as soon as it was sent. A second step asks for the 2FA code.

#include "screens/login.hpp"

#include <optional>
#include <algorithm>
#include <cmath>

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

constexpr float kLeft = 120.0f, kWidth = 860.0f, kFieldH = 78.0f;
constexpr float kAnswerSeconds = 40.0f; // the core gives up on Discord after 30

void wipe(std::string &s)
{
    std::fill(s.begin(), s.end(), '\0');
    s.clear();
}

std::string dots(const std::string &s)
{
    std::string out;
    for (const unsigned char c : s)
        if ((c & 0xc0) != 0x80)
            out += "\xE2\x80\xA2";
    return out;
}

} // namespace

std::vector<Login::Item> Login::items() const
{
    if (!second_)
        return {email, password, show, submit};
    std::vector<Item> out{code};
    if (can_sms_ && !by_backup_)
        out.push_back(sms);
    if (can_backup_)
        out.push_back(backup);
    out.push_back(submit);
    return out;
}

void Login::forget()
{
    for (std::string *s : {&email_, &password_, &code_, &message_})
        wipe(*s);
    keys_.clear();
    typing_ = shown_ = second_ = busy_ = by_sms_ = by_backup_ = false;
    focus_ = 0;
}

void Login::type(Item item)
{
    typing_ = true;
    typing_in_ = item;
    keys_.open_field(item == email      ? "Email or phone number"
                     : item == password ? "Password"
                                        : "Code",
                     item == email ? email_ : item == password ? password_ : code_, item == password && !shown_);
}

void Login::send(const discord::Snapshot &s, discord::Request::Kind kind, std::vector<discord::Request> &requests)
{
    discord::Request r;
    r.kind = kind;
    if (kind == discord::Request::Kind::login)
        r.content = email_, r.secret = password_;
    else if (kind == discord::Request::Kind::login_code)
        r.content = code_, r.emoji = by_backup_ ? "backup" : by_sms_ ? "sms" : "totp";
    requests.push_back(r);
    seen_ = s.login_reply.seq;
    busy_ = true;
    waited_ = 0.0f;
    message_.clear();
}

void Login::update(const discord::Snapshot &s, const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback,
                   std::vector<discord::Request> &requests)
{
    if (busy_)
    {
        waited_ += dt;
        const discord::LoginReply &a = s.login_reply;
        if (a.seq == seen_ && waited_ < kAnswerSeconds)
            return;
        busy_ = false;
        seen_ = a.seq;
        message_good_ = a.result == "sent";
        message_ = waited_ >= kAnswerSeconds ? "Discord did not answer. Try again." : a.message;
        if (a.result == "code")
        {
            second_ = true;
            can_sms_ = a.sms, can_backup_ = a.backup;
            by_sms_ = a.sms && !a.totp, by_backup_ = false;
            focus_ = 0;
            wipe(password_);
            wipe(code_);
            feedback.play(hui::audio::Cue::modal_open);
        }
        else if (a.result == "ok")
        {
            wipe(password_);
            wipe(code_);
            feedback.play(hui::audio::Cue::welcome);
        }
        else
            feedback.play(message_good_ ? hui::audio::Cue::notify : hui::audio::Cue::error);
        return;
    }
    if (typing_)
    {
        const Keyboard::Result result = keys_.update(input, dt, feedback);
        if (result == Keyboard::Result::none || result == Keyboard::Result::emoji)
            return;
        std::string &into = typing_in_ == email ? email_ : typing_in_ == password ? password_ : code_;
        wipe(into);
        into = keys_.text();
        std::string typed = keys_.text(); // the keyboard keeps no copy
        wipe(typed);
        keys_.clear();
        typing_ = false;
        if (result == Keyboard::Result::send)
        {
            // Straight on to what is left: the password, then the button.
            focus_ = typing_in_ == email && !second_ ? 1 : static_cast<int>(items().size()) - 1;
            if (typing_in_ == email && password_.empty())
                type(password);
        }
        return;
    }
    const std::vector<Item> all = items();
    focus_ = std::clamp(focus_, 0, static_cast<int>(all.size()) - 1);
    if (input.nav == Direction::up || input.nav == Direction::down)
    {
        const int next = focus_ + (input.nav == Direction::down ? 1 : -1);
        if (next >= 0 && next < static_cast<int>(all.size()))
        {
            focus_ = next;
            feedback.play(hui::audio::Cue::focus);
        }
        else
            feedback.play(hui::audio::Cue::error, 1.0f, 0.0f, 0.5f);
        return;
    }
    if (input.is_pressed(Action::west) && !s.login_scanned) // a fresh QR code
    {
        discord::Request r;
        r.kind = discord::Request::Kind::qr_restart;
        requests.push_back(r);
        feedback.play(hui::audio::Cue::select);
        return;
    }
    if (input.is_pressed(Action::back) && second_) // the other account, or a mistyped one
    {
        second_ = false;
        focus_ = 0;
        message_.clear();
        feedback.play(hui::audio::Cue::back);
        return;
    }
    if (!input.is_pressed(Action::confirm))
        return;
    switch (all[static_cast<std::size_t>(focus_)])
    {
    case email:
    case password:
    case code:
        type(all[static_cast<std::size_t>(focus_)]);
        feedback.play(hui::audio::Cue::open);
        break;
    case show:
        shown_ = !shown_;
        feedback.play(hui::audio::Cue::toggle);
        break;
    case sms:
        by_sms_ = true;
        send(s, discord::Request::Kind::login_sms, requests);
        feedback.play(hui::audio::Cue::select);
        break;
    case backup:
        by_backup_ = !by_backup_;
        focus_ = 0;
        wipe(code_);
        feedback.play(hui::audio::Cue::toggle);
        break;
    case submit:
        if (second_ ? code_.empty() : email_.empty() || password_.empty())
        {
            focus_ = !second_ && !email_.empty() ? 1 : 0;
            feedback.play(hui::audio::Cue::error);
            break;
        }
        send(s, second_ ? discord::Request::Kind::login_code : discord::Request::Kind::login, requests);
        feedback.play(hui::audio::Cue::select);
        break;
    }
}

void Login::draw(const discord::Snapshot &s, DrawList &list, float time) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0.0f, kGround);
    const Item on = items()[static_cast<std::size_t>(std::clamp(focus_, 0, static_cast<int>(items().size()) - 1))];
    const float since = 0.7f * motion::since(motion::key("login-step", second_ ? 2 : 1), 0.7f); // each step comes in
    int order = 1;
    const auto field = [&](Item item, const char *label, const std::string &value, float y)
    {
        const motion::Enter in(list, 2 * order++, since, 36.0f, 0.0f);
        ui::text(list, ink_.fonts.semibold, label, kLeft, y, 24.0f, kDim);
        const Rect r{kLeft, y + 18.0f, kWidth, kFieldH};
        list.rounded_rect(r, 18.0f, kRaised);
        ui::text(list, ink_.fonts.regular, value.empty() ? "Press Cross to type" : fit(ink_.fonts.regular, value, 30.0f, r.w - 56.0f),
                 r.x + 28.0f, r.cy() + 11.0f, 30.0f, value.empty() ? kFaint : kText);
        if (item == on && !busy_)
            focus_outline(list, r, 18.0f, 1.0f);
    };
    const auto choice = [&](Item item, const std::string &text, bool lit, float y)
    {
        const motion::Enter in(list, 2 * order++, since, 36.0f, 0.0f);
        const Rect r{kLeft, y, kWidth, 58.0f};
        list.rounded_rect(r, 16.0f, kRaised);
        ui::text(list, ink_.fonts.regular, text, r.x + 28.0f, r.cy() + 9.0f, 26.0f, kText);
        if (item == show || item == backup)
        {
            const float t = motion::to(motion::key("login-switch", item), lit ? 1.0f : 0.0f, 28.0f);
            list.rounded_rect({r.x + r.w - 92.0f, r.cy() - 17.0f, 64.0f, 34.0f}, 17.0f, gfx::mix(kRaisedHigh, kCoral, t));
            list.circle(r.x + r.w - 75.0f + 30.0f * t, r.cy(), 12.5f, Color::rgb(0xffffff));
        }
        if (item == on && !busy_)
            focus_outline(list, r, 16.0f, 1.0f);
    };

    ui::text(list, ink_.fonts.display, second_ ? "One more step" : "Welcome back!", kLeft, 178.0f, 62.0f, kText);
    float y = 0.0f;
    if (!second_)
    {
        ui::text(list, ink_.fonts.regular, "Sign in with your Discord account.", kLeft, 228.0f, 28.0f, kDim);
        field(email, "Email or phone number", email_, 300.0f);
        field(password, "Password", shown_ ? password_ : dots(password_), 438.0f);
        choice(show, "Show password", shown_, 552.0f);
        y = 644.0f;
    }
    else
    {
        ui::text(list, ink_.fonts.regular,
                 by_backup_ ? "Type one of your backup codes."
                 : by_sms_  ? "Type the code Discord sent to your phone."
                            : "Type the code from your authenticator app.",
                 kLeft, 228.0f, 28.0f, kDim);
        field(code, "Code", code_, 300.0f);
        y = 424.0f;
        for (const Item item : items())
            if (item == sms || item == backup)
            {
                choice(item, item == sms ? "Text me a code" : "Use a backup code", by_backup_, y);
                y += 72.0f;
            }
        y += 20.0f;
    }
    const Rect button{kLeft, y, kWidth, 80.0f};
    std::optional<motion::Enter> coming(std::in_place, list, 2 * order, since, 36.0f, 0.0f);
    list.rounded_rect(button.inset(on == submit ? 3.0f * motion::pressing() : 0.0f), 20.0f, kCoral);
    if (busy_)
        spinner(list, button.cx(), button.cy(), 22.0f, time);
    else
        ui::text(list, ink_.fonts.semibold, second_ ? "Continue" : "Log in", button.cx(), button.cy() + 11.0f, 32.0f, kOnCoral,
                 gfx::Align::center);
    if (on == submit && !busy_)
        focus_outline(list, {button.x - 4.0f, button.y - 4.0f, button.w + 8.0f, button.h + 8.0f}, 24.0f, 1.0f);
    coming.reset();
    // An answer to the form, else the core's note about the QR code.
    const std::string &note = !message_.empty() ? message_ : s.login_note;
    if (!note.empty() && !busy_)
        ui::paragraph(list, ink_.fonts.regular, note, kLeft, button.y + 136.0f, 26.0f, kWidth, 36.0f,
                      !message_.empty() && message_good_ ? kOnline : kCoral, 3, gfx::Align::left);
    ui::text(list, ink_.fonts.regular, "Unofficial client · your password goes only to Discord and is never saved", kLeft, 968.0f,
             23.0f, kFaint);

    // The QR code, drawn module by module.
    const Rect card{1200.0f, 150.0f, 560.0f, 560.0f};
    list.rounded_rect(card, 28.0f, Color::rgb(0xffffff));
    const int n = s.login_qr_size;
    if (n > 0 && static_cast<int>(s.login_qr.size()) >= n * n && !s.login_scanned)
    {
        const motion::Pop in(list, motion::key("qr", s.login_qr), card);
        const float m = std::floor((card.w - 80.0f) / static_cast<float>(n));
        const float ox = card.x + (card.w - m * static_cast<float>(n)) * 0.5f, oy = card.y + (card.h - m * static_cast<float>(n)) * 0.5f;
        for (int row = 0; row < n; ++row)
            for (int x = 0; x < n; ++x)
                if (s.login_qr[static_cast<std::size_t>(row * n + x)] == '1')
                    list.rounded_rect({ox + static_cast<float>(x) * m, oy + static_cast<float>(row) * m, m + 0.5f, m + 0.5f}, 0.0f,
                                      Color::rgb(0x111111));
    }
    else
        spinner(list, card.cx(), card.cy(), 46.0f, time);
    ui::text(list, ink_.fonts.display, s.login_scanned ? "Approve it on your phone" : "Or scan this code", card.cx(), 776.0f, 40.0f,
             kText, gfx::Align::center);
    ui::paragraph(list, ink_.fonts.regular,
                  s.login_scanned ? "Your phone shows this sign-in. Confirm it there."
                                  : "On your phone: Discord, your picture, Settings, Scan QR Code.",
                  card.cx(), 826.0f, 26.0f, 620.0f, 36.0f, kDim, 3, gfx::Align::center);

    if (typing_)
    {
        keys_.draw(list);
        return;
    }
    const ui::Hint hints[] = {{ui::Button::cross, "Select"}, {ui::Button::square, "New QR code"}, {ui::Button::circle, "Back"}};
    ui::HintLayout layout;
    layout.size = 34.0f;
    layout.text_size = 23.0f;
    layout.cy = kHintsBaseline;
    ui::draw_hints(list, ink_.fonts, hint_glyphs(), hints, second_ ? 3 : 2, 1920.0f - kMargin, true, layout);
}

} // namespace screens
