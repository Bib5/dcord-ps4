// ps5-discord - The app, hosted by the kit's shell as its only design.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Owns the screen stack and routes input to the visible screen. Its tour()
// walks every screen so `make host-snapshots` photographs the whole app for
// comparison with the design framework's comps.

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "core/inside.hpp"
#include "app/concept.hpp"
#include "screens/draw.hpp"
#include "screens/chat.hpp"
#include "screens/home.hpp"
#include "screens/login.hpp"
#include "screens/motion.hpp"
#include "screens/people.hpp"
#include "screens/server.hpp"
#include "screens/signin.hpp"
#include "screens/style.hpp"
#include "screens/settings.hpp"
#include "screens/update.hpp"
#include "screens/voice.hpp"
#include "ui/components/toast.hpp"

namespace screens
{

namespace
{
constexpr const char *kReinstallTitle = "One more step to finish the update";
constexpr const char *kReinstallBody =
    "The app's name has changed. To fully migrate everything, the PS5 needs to add the app again:\n"
    "1. Press OK. The app closes.\n"
    "2. On the home screen, highlight the app, press Options, then Delete.\n"
    "3. ShadowMount adds it back with the new name. Your sign-in and settings are kept.\n"
    "If it doesn't come back, run ShadowMount again.";

using hui::Action;
using hui::Direction;
using hui::action_bit;
namespace app = hui::app;

constexpr const char *kTechniques[] = {
    "TV Media Rows: rows you glide through, one coral focus",
    "Springs for focus and scrolling",
};

const app::ConceptInfo kInfo{
    "Dcord",
    "Dcord",
    "Dcord on the TV",
    "src/screens/app.cpp",
    hui::audio::SoundSet::glass,
    style::kCoral,
    kTechniques,
};

// Screen names in captures follow the framework's frame numbers.
constexpr app::TourStep kTour[] = {
    {0.9f, 0, Direction::none, "home"},
    // Settings (frame 11): each section first previews its rows beside the full
    // section list, then shows the icon rail and focused row's help. Captures
    // happen before a TourStep's input, so keep capture steps input-free.
    {0.4f, action_bit(Action::menu)},
    {0.8f, 0, Direction::none, "settings"},
    {0.6f, 0, Direction::none, "settings-account"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-account-help"},
    {0.4f, 0, Direction::down}, // Sign out, after the focusable Account row.
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-signout"},
    {0.4f, action_bit(Action::back)}, // dismiss confirmation
    {0.4f, action_bit(Action::back)}, // return to sections

#ifdef DCORD_PS4
    {0.4f, 0, Direction::down}, // Appearance
    {0.6f, 0, Direction::none, "settings-appearance"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-appearance-help"},
    {0.4f, action_bit(Action::back)},

#endif
    {0.4f, 0, Direction::down}, // Voice
    {0.6f, 0, Direction::none, "settings-voice"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-voice-help"},
    {0.4f, action_bit(Action::back)},

#ifndef DCORD_PS4 // the PS4 has no such sections
    {0.4f, 0, Direction::down}, // Headsets
    {0.6f, 0, Direction::none, "settings-headsets"},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::down}, // Bluetooth: show the adapter/status line.
    {0.6f, 0, Direction::none, "settings-headsets-help"},
    // USB headset: Automatic -> Always -> Manual, then its device picker.
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-usb-manual"},
    {0.4f, 0, Direction::down},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-usb-devices"},
    {0.4f, action_bit(Action::back)},
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::left}, // Manual -> Always -> Automatic
    {0.4f, 0, Direction::left},
    {0.4f, 0, Direction::down}, // Bluetooth
    {0.4f, 0, Direction::down}, // Bluetooth headset
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-headset-devices"},
    {0.4f, action_bit(Action::west)},
    {0.6f, 0, Direction::none, "settings-headset-scanning"},
    {0.6f, 0, Direction::none, "settings-headset-found"},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-headset-connecting"},
    {0.6f, 0, Direction::none, "settings-headset-dialog-connected"},
    {0.4f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "settings-headsets-connected"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Go Live
    {0.6f, 0, Direction::none, "settings-go-live"},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::down}, // Bitrate: show the quality's recommended bitrate status.
    {0.6f, 0, Direction::none, "settings-go-live-help"},
    {0.4f, 0, Direction::up}, // Stream quality
    {0.4f, 0, Direction::right}, // quality confirmation; no Remote Play rows
    {0.6f, 0, Direction::none, "settings-quality"},
    {0.4f, action_bit(Action::confirm)},
    {0.4f, action_bit(Action::back)},

#endif
#ifdef DCORD_PS4
    {0.4f, 0, Direction::down}, // Go Live
    {0.6f, 0, Direction::none, "settings-go-live"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-go-live-help"},
    {0.4f, action_bit(Action::back)},
#endif
    {0.4f, 0, Direction::down}, // Overlay
    {0.6f, 0, Direction::none, "settings-overlay"},
    {0.4f, 0, Direction::right}, // Overlay row: show the live loading state.
    {0.6f, 0, Direction::none, "settings-overlay-help"},
    {0.4f, 0, Direction::down}, // Overlay button
    {0.4f, 0, Direction::down}, // Button hold time
    {0.4f, 0, Direction::down}, // Speaker card
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-overlay-dropdown"},
    {0.4f, action_bit(Action::back)}, // close without changing the speaker card
    {0.4f, 0, Direction::down}, // Speaker card position
    {0.4f, 0, Direction::down}, // Live badge position
    {0.4f, 0, Direction::down}, // Load when Dcord starts
    {0.4f, 0, Direction::down}, // Reload overlay
    {0.6f, 0, Direction::none, "settings-overlay-scrolled"},
#ifndef DCORD_PS4 // nothing to reload there
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "settings-overlay-reload"},
    {0.4f, action_bit(Action::back)},
#endif
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Notifications
    {0.6f, 0, Direction::none, "settings-notifications"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-notifications-help"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Sounds and controls
    {0.6f, 0, Direction::none, "settings-sounds-and-controls"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-sounds-and-controls-help"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // Privacy
    {0.6f, 0, Direction::none, "settings-privacy"},
    {0.4f, 0, Direction::right},
    {0.6f, 0, Direction::none, "settings-privacy-help"},
    {0.4f, action_bit(Action::back)},

    {0.4f, 0, Direction::down}, // About on the PS5; on the PS4 Developer stands before it
#ifdef DCORD_PS4
    {0.6f, 0, Direction::none, "settings-developer"},
    {0.4f, 0, Direction::down}, // About, the last of the rows here
#endif
    {0.6f, 0, Direction::none, "settings-about"},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::down}, // Updates, after the focusable Version row.
    {0.6f, 0, Direction::none, "settings-about-help"},
    {0.4f, action_bit(Action::back)}, // rows -> sections
    {0.4f, action_bit(Action::back)}, // sections -> Home
    {0.6f, 0, Direction::none, "home-after-settings"},
    {0.4f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "home-quit"},
    {0.4f, action_bit(Action::back)},
    {0.5f, 0, Direction::right},
    {0.6f, 0, Direction::right, "home-rooms-scroll"},
    {0.5f, 0, Direction::down},
    {0.6f, 0, Direction::none, "home-recent"},
    {0.5f, 0, Direction::up},
    {0.4f, 0, Direction::up},
    {0.6f, 0, Direction::none, "home-friends"},
    {0.4f, action_bit(Action::page_next)},
    {0.8f, 0, Direction::none, "tab-friends"},
    {0.4f, 0, Direction::down},
    {0.6f, 0, Direction::none, "tab-friends-scrolled"},
    {0.4f, action_bit(Action::page_next)},
    {0.8f, 0, Direction::none, "tab-servers"},
    // Night Shift (focused on the servers tab): joined to its raid room, the room, then back out.
    {0.4f, action_bit(Action::confirm)},
    {0.9f, 0, Direction::none, "voice-server"},
    {0.4f, 0, Direction::up},
    {0.6f, 0, Direction::none, "voice-server-room"},
    {0.4f, action_bit(Action::confirm)},
    {0.9f, 0, Direction::none, "voice-room"},
    {0.4f, 0, Direction::right},
    {0.4f, 0, Direction::right},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "voice-audio"},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "voice-audio-input"},
    {0.4f, action_bit(Action::back)},
    {0.4f, 0, Direction::down},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "voice-audio-output"},
    {0.4f, action_bit(Action::back)},
    {0.4f, action_bit(Action::back)},
    {0.4f, 0, Direction::right},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "voice-live"},
    {0.4f, action_bit(Action::confirm)}, // stop the hardware stream; no replug dialog to dismiss
    {0.4f, action_bit(Action::back)}, // voice room -> server
    {0.4f, action_bit(Action::back)}, // server -> server tab
    {0.6f, 0, Direction::none, "tab-servers-back"},
    {0.4f, action_bit(Action::page_next)},
    {0.8f, 0, Direction::none, "tab-mentions"},
    {0.4f, action_bit(Action::page_next)},
    {0.6f, 0, Direction::none, "home-again"},
    // Into #general from Recent conversations.
    {0.4f, 0, Direction::down},
    {0.3f, 0, Direction::left},
    {0.3f, 0, Direction::left},
    {0.3f, 0, Direction::left},
    {0.5f, action_bit(Action::confirm)},
    {0.9f, 0, Direction::none, "chat"},
    // Ana's screenshot: its menu has View image first, which opens it full screen.
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::up},
    {0.4f, action_bit(Action::confirm)},
    {0.6f, 0, Direction::none, "chat-image-actions"},
    {0.4f, action_bit(Action::confirm)},
    {0.8f, 0, Direction::none, "chat-image"},
    {0.4f, action_bit(Action::back)},
    {0.4f, 0, Direction::up},
    {0.7f, 0, Direction::none, "chat-focus"},
    {0.4f, action_bit(Action::confirm)},
    {0.7f, 0, Direction::none, "chat-actions"},
    // React opens the picker; R1 jumps a category; Circle comes back to the menu.
    {0.4f, 0, Direction::down},
    {0.4f, action_bit(Action::confirm)},
    {0.7f, 0, Direction::none, "chat-picker"},
    {0.4f, action_bit(Action::page_next)},
    {0.4f, 0, Direction::down},
    {0.7f, 0, Direction::none, "chat-picker-next"},
    {0.4f, action_bit(Action::back)},
    // L3: emoji into the message bar, two of them; Circle is done, R2 sends.
    {0.4f, action_bit(Action::back)},
    {0.4f, action_bit(Action::l3)},
    {0.4f, action_bit(Action::confirm)},
    {0.3f, 0, Direction::right},
    {0.4f, action_bit(Action::confirm)},
    {0.7f, 0, Direction::none, "chat-emoji"},
    {0.4f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "chat-draft"},
    {0.4f, action_bit(Action::jump_next)},
    {0.8f, 0, Direction::none, "chat-sent"},
    // The app's keyboard: R1 opens the picker, Square its stickers.
    {0.4f, action_bit(Action::north)},
    {0.4f, action_bit(Action::page_next)},
    {0.7f, 0, Direction::none, "chat-keys-emoji"},
    {0.4f, action_bit(Action::west)},
    {0.7f, 0, Direction::none, "chat-keys-stickers"},
    {0.4f, action_bit(Action::back)},
    {0.4f, action_bit(Action::back)},
    {0.5f, action_bit(Action::page_next)},
    {0.8f, 0, Direction::none, "chat-next-channel"},
    // Options: the channel list (the raid room's dock under it), then closed again.
    {0.4f, action_bit(Action::menu)},
    {0.7f, 0, Direction::none, "chat-channels"},
    {0.3f, 0, Direction::down},
    {0.3f, 0, Direction::down},
    {0.3f, 0, Direction::down},
    {0.6f, 0, Direction::none, "chat-channels-dock"},
    {0.4f, action_bit(Action::menu)},
    {0.5f, action_bit(Action::back)},
    // The DM with Theo.
    {0.5f, 0, Direction::right},
    {0.3f, 0, Direction::right},
    {0.5f, action_bit(Action::confirm)},
    {0.9f, 0, Direction::none, "dm"},
    // The reply with five reactions: its menu lists them to toggle.
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::up},
    {0.4f, 0, Direction::up},
    {0.4f, action_bit(Action::confirm)},
    {0.7f, 0, Direction::none, "dm-actions"},
    {0.4f, action_bit(Action::back)},
    // Square calls Theo: the room rings them, then Circle goes back to the DM.
    {0.4f, action_bit(Action::west)},
    {0.9f, 0, Direction::none, "voice-dm-calling"},
    {0.4f, action_bit(Action::back)},
    {0.8f, 0, Direction::none, "voice-chat-dock"},
    {0.5f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "home-return"},
    // Theo rings in; Circle declines it.
    {0.9f, 0, Direction::none, "voice-incoming"},
    {0.4f, action_bit(Action::back)},
    {0.6f, 0, Direction::none, "home-declined"},
    // The connection fails: the pill on home, then the room, with the failure.
    {0.9f, 0, Direction::none, "voice-error"},
    {0.4f, action_bit(Action::west)},
    {0.9f, 0, Direction::none, "voice-error-room"},
    {0.4f, action_bit(Action::back)},
};

class DiscordApp final : public app::Concept
{
  public:
    explicit DiscordApp(app::Context &context)
        : context_(context), ink_{context.fonts, context.art}, home_(ink_), members_(ink_), person_(ink_), menu_(ink_), server_(ink_, members_),
          chat_(ink_, members_), login_(ink_), voice_(ink_),
          settings_(ink_), update_(ink_)
    {
    }

    const app::ConceptInfo &info() const override
    {
        return kInfo;
    }

    void enter() override
    {
        home_.enter();
    }

    void update(const hui::InputFrame &input, float dt, app::Feedback &feedback) override
    {
        style::set_accent(accent_of(context_.settings));
#ifdef DCORD_PS4 // there the setting turns every animation off
        hui::tween::kMotion = !context_.settings.reduced_motion;
        play_gifs = context_.settings.play_gifs;
        if (const bool wanted = route_ == Route::settings && settings_.watches_system(); wanted != system_asked_)
        {
            discord::Request r;
            r.kind = discord::Request::Kind::watch_system;
            r.on = system_asked_ = wanted;
            submit(r);
        }
#endif
        motion::pass(dt);
        if (held_for_ < kHeldSeconds)
            held_for_ += std::min(dt, 0.05f);
        if (input.is_pressed(Action::confirm))
            motion::press();
        toasts_.style.reduced_motion = context_.settings.reduced_motion;
        hui::ui::Theme &look = toasts_.style.theme; // the app's own colours, as its banners
        look.surface = style::kRaisedHigh, look.surface_high = look.outline = style::kLine;
        look.text = style::kText, look.text_muted = style::kDim, look.radius_card = 20.0f;
        look.accent = look.primary = look.focus = style::kCoral, look.on_primary = style::kOnCoral;
        update_screen(input, dt, feedback);
        toasts_.update(dt, feedback);
    }

  private:
    void update_screen(const hui::InputFrame &input, float dt, app::Feedback &feedback)
    {
        time_ += dt;
        if (route_ != Route::voice)
            voice_.stop_watching();
        if (context_.snapshot.connection == discord::Connection::ready)
            login_.forget();
        if (account_ != context_.snapshot.account)
        {
            banners_.clear(); // the previous account's banners must not stay up while the keyboard closes
            if (!chat_.reset_account())
                return; // retry next frame, before accepting any new-account input
            account_ = context_.snapshot.account;
            route_ = voice_from_ = settings_from_ = Route::home;
            joining_.clear();
            join_error_.clear();
            leaving_ = join_seen_ = false;
            voice_wait_ = 0.0f;
            waiting_dm_.clear();
            dismissed_ring_.clear();
            cued_ring_.clear();
            banners_.clear();
            quitting_ = logging_out_ = overlay_prompt_ = false;
            person_.close();
            menu_.close();
            calling_dm_ = false;
        }
        // VoiceRoom is entered only for an active call (or after joining), never
        // as an idle preview. Also covers calls ended while Settings was open.
        if (!context_.snapshot.voice.active())
        {
            if (route_ == Route::voice)
            {
                route_ = voice_from_;
            }
            if (settings_from_ == Route::voice)
                settings_from_ = voice_from_ == Route::settings ? Route::home : voice_from_;
        }
        // Registration repair takes precedence over Home, login, calls and other dialogs.
        // No Back dismissal; reuse the normal core-then-app quit request exactly once.
        if (context_.snapshot.reinstall_needed)
        {
            if (input.is_pressed(Action::confirm) && !reinstall_quitting_)
            {
                reinstall_quitting_ = true;
                discord::Request request;
                request.kind = discord::Request::Kind::quit;
                submit(request);
                feedback.play(hui::audio::Cue::select);
            }
            return;
        }
        reinstall_quitting_ = false;
        browser_cooldown_ = std::max(0.0f, browser_cooldown_ - dt);
        std::vector<discord::Request> requests;
        const discord::Call *ring = discord::ringing_call(context_.snapshot);
        if (!ring) // the ring is over: the next one, even for the same DM, is news again
        {
            dismissed_ring_.clear();
            cued_ring_.clear();
        }
        const bool reconnecting = context_.snapshot.connection == discord::Connection::reconnecting;
        // Asked after a call started with the overlay not loaded (the call connects anyway).
        if (overlay_prompt_)
        {
            if (context_.snapshot.connection == discord::Connection::ready)
                update_voice_wait(hui::InputFrame{}, dt, feedback, requests);
            if (input.is_pressed(Action::confirm))
            {
                discord::Request r;
                r.kind = discord::Request::Kind::overlay_reload;
                requests.push_back(r);
                feedback.play(hui::audio::Cue::select);
                overlay_prompt_ = false;
            }
            else if (input.is_pressed(Action::back))
            {
                feedback.play(hui::audio::Cue::modal_close);
                overlay_prompt_ = false;
            }
            for (const discord::Request &request : requests)
                submit(request);
            return;
        }
        // PS4: the background program is older than this app. Said once; the rest still works.
        if (context_.snapshot.restart_needed && !restart_said_)
        {
            if (input.is_pressed(Action::confirm) || input.is_pressed(Action::back))
            {
                restart_said_ = true;
                feedback.play(hui::audio::Cue::modal_close);
            }
            return;
        }
        // The update card takes the input over any screen (not over a ring or the sign-in).
        if (update_.update(context_.snapshot, input, feedback, requests,
                           context_.snapshot.connection == discord::Connection::ready && !ring))
        {
        }
        else if (reconnecting && route_ != Route::settings)
        {
            // The Reconnecting card: Left and Right pick Retry now or Settings.
            if ((input.nav == Direction::left && reconnect_focus_ == 1) ||
                (input.nav == Direction::right && reconnect_focus_ == 0))
            {
                reconnect_focus_ ^= 1;
                feedback.play(hui::audio::Cue::focus);
            }
            if (input.is_pressed(Action::confirm) && reconnect_focus_ == 1)
                open_settings(feedback);
            else if (input.is_pressed(Action::confirm) && browser_cooldown_ == 0.0f)
            {
                discord::Request r;
                r.kind = discord::Request::Kind::reconnect;
                requests.push_back(r);
                browser_cooldown_ = 3.0f;
                feedback.play(hui::audio::Cue::select);
            }
        }
        else if (context_.snapshot.connection != discord::Connection::ready && !reconnecting)
        {
            const auto &s = context_.snapshot;
            if (s.connection == discord::Connection::signing_in)
                route_ = Route::home; // signed out: the next account starts at Home
#ifdef DCORD_PS4
            if (s.connection == discord::Connection::signing_in)
            {
                if (hui::g_leave != nullptr && input.is_pressed(Action::back) && login_.at_the_start())
                    hui::g_leave();
                else
                    login_.update(s, input, dt, feedback, requests);
            }
            else if (quitting_ && (input.is_pressed(Action::confirm) || input.is_pressed(Action::back)))
            {
                if (input.is_pressed(Action::confirm))
                {
                    discord::Request r;
                    r.kind = discord::Request::Kind::sign_out;
                    requests.push_back(r);
                }
                quitting_ = logging_out_ = false;
                feedback.play(hui::audio::Cue::modal_close);
            }
            else if (!quitting_ && s.reconnect_attempt > 0 && input.is_pressed(Action::west))
            {
                quitting_ = logging_out_ = true;
                feedback.play(hui::audio::Cue::modal_open);
            }
            else if (!quitting_ && hui::g_leave != nullptr && input.is_pressed(Action::back))
                hui::g_leave();
#else
            // Cross opens browser login; Back restarts QR sign-in or cancels browser login.
            const bool open = input.is_pressed(Action::confirm) && !s.login_scanned;
            const bool restart = input.is_pressed(Action::back) && !s.login_browser;
            const bool cancel = (input.is_pressed(Action::west) || input.is_pressed(Action::back)) && s.login_browser;
            if (s.connection == discord::Connection::signing_in && (open || cancel || restart) && browser_cooldown_ == 0.0f)
            {
                discord::Request request;
                request.kind = restart ? discord::Request::Kind::qr_restart :
                               cancel ? discord::Request::Kind::browser_cancel : discord::Request::Kind::browser_login;
                requests.push_back(request);
                browser_cooldown_ = 3.0f;
                feedback.play(hui::audio::Cue::select);
            }
#endif
        }
        else if (update_voice_wait(input, dt, feedback, requests))
        {
        }
        else if (ring && ring->channel_id != dismissed_ring_)
        {
            // An incoming call takes the input: Cross answers, Circle declines.
            if (cued_ring_ != ring->channel_id)
            {
                cued_ring_ = ring->channel_id;
                feedback.play(hui::audio::Cue::notify);
            }
            if (input.is_pressed(Action::confirm))
            {
                discord::Request r;
                r.kind = discord::Request::Kind::voice_answer;
                r.channel_id = ring->channel_id;
                requests.push_back(r);
                dismissed_ring_ = ring->channel_id;
                await_voice(context_.snapshot, ring->channel_id);
                feedback.play(hui::audio::Cue::select);
            }
            else if (input.is_pressed(Action::back))
            {
                discord::Request r;
                r.kind = discord::Request::Kind::voice_decline;
                r.channel_id = ring->channel_id;
                requests.push_back(r);
                dismissed_ring_ = ring->channel_id;
                feedback.play(hui::audio::Cue::back);
            }
        }
        else if (menu_.active())
        {
            if (const std::optional<PersonMenu::Pick> pick = menu_.update(context_.snapshot, input, feedback, requests))
                switch (*pick)
                {
                case PersonMenu::Pick::watch:
                    person_.close();
                    if (route_ != Route::voice)
                        open_voice(context_.snapshot.voice.channel_id);
                    voice_.watch(menu_.user().id);
                    break;
                case PersonMenu::Pick::profile:
                    person_.open(menu_.user(), menu_.guild(), requests);
                    break;
                case PersonMenu::Pick::message:
                case PersonMenu::Pick::call:
                    person_.close();
                    ask_dm(menu_.user().id, *pick == PersonMenu::Pick::call, requests);
                    break;
                }
        }
        else if (person_.active())
        {
            if (const std::optional<ProfileCard::Ask> ask = person_.update(context_.snapshot, input, feedback))
            {
                if (*ask == ProfileCard::Ask::more)
                {
                    discord::User who;
                    who.id = person_.user(), who.name = "Someone";
                    if (const discord::User *known = discord::find_user(context_.snapshot, who.id))
                        who = *known;
                    else if (const auto &p = context_.snapshot.profile; p && p->id == who.id)
                        who.name = p->name, who.avatar_url = p->avatar_url;
                    menu_.open(who, "", {900.0f, 330.0f, 60.0f, 300.0f});
                }
                else
                    ask_dm(person_.user(), *ask == ProfileCard::Ask::call, requests);
            }
        }
        else if (route_ == Route::settings)
        {
            bool changed = false;
            if (!settings_.update(context_.snapshot, input, dt, feedback, requests, context_.settings, changed))
            {
                route_ = settings_from_;
            }
            context_.settings_changed |= changed;
            if (settings_.take_update_dialog())
                update_.open();
        }
        else if (quitting_)
        {
            if (input.is_pressed(Action::confirm))
            {
                discord::Request r;
                r.kind = logging_out_ ? discord::Request::Kind::sign_out : discord::Request::Kind::quit;
                requests.push_back(r);
                feedback.play(hui::audio::Cue::select);
                quitting_ = logging_out_ = false;
            }
            else if (input.is_pressed(Action::west) && !logging_out_)
            {
                logging_out_ = true;
                feedback.play(hui::audio::Cue::modal_open);
            }
            else if (input.is_pressed(Action::back))
            {
                quitting_ = logging_out_ = false;
                feedback.play(hui::audio::Cue::modal_close);
            }
        }
        else if (route_ == Route::home && home_.typing())
            home_.update(context_.snapshot, input, dt, feedback);
        else if (route_ == Route::home && input.is_pressed(Action::back)) // Circle on Home: quit?
        {
            quitting_ = hui::g_leave == nullptr;
            feedback.play(quitting_ ? hui::audio::Cue::modal_open : hui::audio::Cue::modal_close);
            if (!quitting_)
                hui::g_leave(); // back to the app that Dcord is a part of
        }
        else if (route_ == Route::home && input.is_pressed(Action::menu)) // Options: settings
            open_settings(feedback);
        else if (route_ == Route::home)
        {
            home_.update(context_.snapshot, input, dt, feedback);
            if (const auto who = home_.take_person())
                menu_.open(who->first, "", who->second);
            std::optional<HomeOpen> open = home_.take_open();
            if (open && open->join)
            {
                join_voice(context_.snapshot, open->guild_id, open->channel_id, requests);
                open.reset();
            }
            if (open && open->channel_id.empty() && !open->user_id.empty())
            {
                // No DM with them yet: ask for one and open it when it arrives.
                discord::Request r;
                r.kind = discord::Request::Kind::open_dm;
                r.user_id = open->user_id;
                requests.push_back(r);
                waiting_dm_ = open->user_id;
                open.reset();
            }
            if (open && open->channel_id.empty())
            {
                server_.open(open->guild_id);
                route_ = Route::server;
            }
            else if (open)
            {
                chat_.open(context_.snapshot, open->guild_id, open->channel_id, requests);
                route_ = Route::chat;
                from_server_ = false;
            }
        }
        else if (route_ == Route::server)
        {
            if (!server_.update(context_.snapshot, input, dt, feedback, requests))
            {
                route_ = Route::home;
            }
            else if (const std::optional<std::string> channel = server_.take_open())
            {
                chat_.open(context_.snapshot, server_.guild(), *channel, requests);
                route_ = Route::chat;
                from_server_ = true;
            }
            else if (const std::optional<discord::User> who = server_.take_person())
                person_.open(*who, server_.guild(), requests);
            else if (const std::optional<std::string> room = server_.take_room())
            {
                join_voice(context_.snapshot, server_.guild(), *room, requests);
            }
        }
        else if (route_ == Route::voice)
        {
            if (!voice_.update(context_.snapshot, input, dt, feedback, requests))
            {
                const bool left = std::any_of(requests.begin(), requests.end(), [](const discord::Request &r) {
                    return r.kind == discord::Request::Kind::voice_leave;
                });
                if (left) // stay until the call is over
                {
                    leaving_ = true;
                    voice_wait_ = 0.0f;
                }
                else
                {
                    route_ = voice_from_;
                }
            }
            else if (const auto who = voice_.take_person())
                menu_.open(who->first, context_.snapshot.voice.guild_id, who->second);
            else if (voice_.take_settings()) // Remote Play needs pairing first
                open_settings(feedback);
        }
        else
        {
            const bool stay = chat_.update(context_.snapshot, input, dt, feedback, requests);
            if (const std::optional<discord::User> who = chat_.take_person())
                person_.open(*who, chat_.guild(), requests);
            if (const std::string guild = chat_.take_guild(); !guild.empty()) // from an invite
            {
                server_.open(guild);
                route_ = Route::server;
            }
            if (chat_.take_voice()) // Square: call the DM, or open the room in use
            {
                const std::string channel = chat_.channel();
                const discord::Voice &v = context_.snapshot.voice;
                if (chat_.dm())
                {
                    if (!(v.active() && v.channel_id == channel))
                    {
                        discord::Request r;
                        r.kind = discord::Request::Kind::voice_call;
                        r.channel_id = channel;
                        requests.push_back(r);
                    }
                    await_voice(context_.snapshot, channel);
                    feedback.play(hui::audio::Cue::select);
                }
                else if (v.active())
                {
                    open_voice(v.channel_id);
                    feedback.play(hui::audio::Cue::open);
                }
            }
            else if (!stay)
            {
                route_ = from_server_ ? Route::server : Route::home; // Back returns where the chat was opened from
            }
        }
        if (std::optional<discord::Request> r = home_.take_request())
            requests.push_back(std::move(*r));
        if (const auto &a = context_.snapshot.friend_answer; a.seq != friend_answered_)
        {
            friend_answered_ = a.seq;
            toasts_.push(a.ok ? hui::ui::StatusKind::success : hui::ui::StatusKind::warning, a.ok ? "Friends" : "That did not work", a.text);
            feedback.play(a.ok ? hui::audio::Cue::notify : hui::audio::Cue::error);
        }
        // A DM asked for, from Home or from a profile: opened once Discord has it.
        if (const auto dm = context_.snapshot.dm_by_user.find(waiting_dm_); !waiting_dm_.empty() && dm != context_.snapshot.dm_by_user.end())
        {
            chat_.open(context_.snapshot, "", dm->second, requests);
            route_ = Route::chat;
            from_server_ = false;
            if (calling_dm_)
            {
                discord::Request r;
                r.kind = discord::Request::Kind::voice_call;
                r.channel_id = dm->second;
                requests.push_back(r);
                await_voice(context_.snapshot, dm->second);
            }
            waiting_dm_.clear();
            calling_dm_ = false;
        }
        dm_wait_ = waiting_dm_.empty() ? 0.0f : dm_wait_ + dt;
        if (dm_wait_ > 10.0f) // Discord did not make it: it must not pop up later
            waiting_dm_.clear();
        if (route_ != Route::server && !(route_ == Route::chat && chat_.shows_members())) // nobody looks: Discord can stop sending it
            members_.close(requests);
        // Leave from the chat's call dock too: the spinner until the call is over.
        if (joining_.empty() && !leaving_ &&
            std::any_of(requests.begin(), requests.end(),
                        [](const discord::Request &r) { return r.kind == discord::Request::Kind::voice_leave; }))
        {
            leaving_ = true;
            voice_wait_ = 0.0f;
        }
        const bool waiting = !joining_.empty() || leaving_;
        // Square on the home and server pages: back to the voice room you are in.
        if (!waiting && !quitting_ && !person_.active() && !menu_.active() && !home_.typing() && waiting_dm_.empty() && input.is_pressed(Action::west) && context_.snapshot.voice.active() &&
            (route_ == Route::home || route_ == Route::server) &&
            context_.snapshot.connection == discord::Connection::ready)
        {
            open_voice(context_.snapshot.voice.channel_id);
            feedback.play(hui::audio::Cue::open);
        }
        // Touchpad: the newest banner's chat.
        if (!waiting && input.is_pressed(Action::touch) && !banners_.empty() &&
            context_.snapshot.connection == discord::Connection::ready)
        {
            const discord::Notice n = banners_.front().notice;
            banners_.erase(banners_.begin());
            if (n.kind >= 8) // about a friend request
            {
                home_.show(HomeTab::friends);
                route_ = Route::home;
            }
            else if (n.kind > 3) // about the call: its room
            {
                if (context_.snapshot.voice.active())
                    open_voice(context_.snapshot.voice.channel_id);
            }
            else
            {
                chat_.open(context_.snapshot, n.guild_id, n.channel_id, requests);
                route_ = Route::chat;
                from_server_ = false;
            }
            feedback.play(hui::audio::Cue::open);
        }
        update_banners(dt, feedback);
        // A call starting with the overlay on in Settings but not loaded: offer to load it,
        // once per app run. The call connects meanwhile.
        const auto &snap = context_.snapshot;
        if (!overlay_asked_ && snap.prefs.overlay && snap.overlay_state == "stopped" &&
            std::any_of(requests.begin(), requests.end(), [](const discord::Request &r) {
                return r.kind == discord::Request::Kind::voice_join || r.kind == discord::Request::Kind::voice_call ||
                       r.kind == discord::Request::Kind::voice_answer;
            }))
        {
            overlay_prompt_ = overlay_asked_ = true;
            feedback.play(hui::audio::Cue::modal_open);
        }
        if (route_ == Route::server)
            look_ahead(server_.guild(), server_.focused(snap), dt, requests);
        else if (route_ == Route::chat)
            look_ahead(chat_.guild(), chat_.focused(snap), dt, requests);
        for (const discord::Request &request : requests)
            submit(request);
    }

    // What is on the screen, as far as a change of it is a change of scene.
    enum class Place
    {
        nothing,
        waiting,
        login,
        home,
        server,
        chat,
        settings,
        voice,
    };
    struct Stage
    {
        Place place = Place::nothing;
        int page = 0;      // Home's tab
        int part = 0;      // what of it: the section of Settings
        unsigned over = 0; // the cards, menus and sheets that are up, a bit each
        unsigned account = 0;
    };
    Stage stage_now() const
    {
        const discord::Snapshot &s = context_.snapshot;
        Stage now;
        now.account = s.account;
        const bool ready = s.connection == discord::Connection::ready;
        if (s.connection == discord::Connection::signing_in)
            now.place = Place::login;
        else if (!ready && s.connection != discord::Connection::reconnecting)
            now.place = Place::waiting;
        else
        {
            constexpr Place kPlaces[] = {Place::home, Place::server, Place::chat, Place::voice, Place::settings};
            now.place = kPlaces[static_cast<int>(route_)];
            now.page = route_ == Route::home ? static_cast<int>(home_.tab()) : 0;
            now.part = route_ == Route::settings ? settings_.page() : 0;
        }
        const discord::Call *ring = discord::ringing_call(s);
        const bool up[] = {ready && person_.active(),
                           ready && menu_.active(),
                           quitting_,
                           ready && (leaving_ || !joining_.empty()),
                           ring && ring->channel_id != dismissed_ring_,
                           s.connection == discord::Connection::reconnecting && route_ != Route::settings,
                           s.restart_needed && !restart_said_,
                           overlay_prompt_};
        for (std::size_t i = 0; i < std::size(up); ++i)
            now.over |= up[i] ? 1u << i : 0u;
        const unsigned own = now.place == Place::home       ? home_.sheets()
                             : now.place == Place::chat     ? chat_.sheets()
                             : now.place == Place::settings ? settings_.sheets()
                             : now.place == Place::voice    ? voice_.sheets()
                             : now.place == Place::login    ? login_.sheets()
                                                            : 0u;
        now.over |= own << 16;
        return now;
    }

  public:
    void before_draw(DrawList &last) override
    {
        motion::begin();
        const Stage now = stage_now(), was = stage_;
        stage_ = now;
        if (now.account != was.account)
            motion::forget();
        if (now.place == was.place && now.page == was.page && now.part == was.part && (was.over & ~now.over) == 0)
            return;
        if (now.place != was.place)
        {
            using motion::Way;
            const auto deep = [](Place p) { return static_cast<int>(p); };
            const Way way = now.place == Place::voice || was.place <= Place::login ? Way::rise
                            : was.place == Place::voice || now.place <= Place::login ? Way::still
                            : deep(now.place) > deep(was.place)                      ? Way::forward
                                                                                     : Way::back;
            motion::open(way);
            held_x_ = way == Way::forward ? -44.0f : way == Way::back ? 44.0f : 0.0f;
            held_y_ = was.place == Place::voice ? 60.0f : 0.0f;
        }
        else
        {
            held_x_ = held_y_ = 0.0f;
            if (now.part != was.part) // Settings: only its right side changes, and that comes in by itself
                return;
        }
        if (now.place != was.place || now.page != was.page)
            motion::refocus();
        // The screen that leaves, or the card that closes, fades away over the new one. Not another
        // account's: its pictures are gone, and it is nobody's business here.
        if (!hui::tween::kMotion || was.place == Place::nothing || now.account != was.account)
            return;
        held_.swap(last);
        held_for_ = 0.0f;
    }

    void draw(app::Frame &frame) const override
    {
        frame.backdrop.mode = hui::gfx::BackdropMode::none;
        frame.scene.rounded_rect({0, 0, 1920, 1080}, 0.0f, style::kGround);
        if (context_.snapshot.reinstall_needed)
        {
            confirm_card(frame.scene, ink_, kReinstallTitle, kReinstallBody, "OK", nullptr);
            draw_toasts(frame);
            return;
        }
        std::optional<motion::Screen> coming(std::in_place, frame.scene);
        const bool reconnecting = context_.snapshot.connection == discord::Connection::reconnecting;
        if (context_.snapshot.connection == discord::Connection::signing_in)
#ifdef DCORD_PS4
            login_.draw(context_.snapshot, frame.scene, time_);
#else
            draw_sign_in(frame.scene, ink_, context_.snapshot, time_);
#endif
        else if (context_.snapshot.connection != discord::Connection::ready && !reconnecting)
            draw_waiting(frame.scene, ink_, context_.snapshot, time_);
        else if (route_ == Route::home)
            home_.draw(context_.snapshot, frame.scene);
        else if (route_ == Route::server)
            server_.draw(context_.snapshot, frame.scene);
        else if (route_ == Route::voice)
            voice_.draw(context_.snapshot, frame.scene);
        else if (route_ == Route::settings)
            settings_.draw(context_.snapshot, context_.settings, frame.scene);
        else if (account_ == context_.snapshot.account) // a pending reset keeps the old account's chat off screen
            chat_.draw(context_.snapshot, frame.scene);
        coming.reset();
        if (reconnecting && route_ != Route::settings) // over the screen that was up, dimmed
            draw_reconnecting(frame.scene, ink_, context_.snapshot, time_, reconnect_focus_);
        if (context_.snapshot.connection == discord::Connection::ready)
        {
            person_.draw(context_.snapshot, frame.scene, time_);
            menu_.draw(context_.snapshot, frame.scene);
        }
        const discord::Call *ring = discord::ringing_call(context_.snapshot);
        if (ring && ring->channel_id != dismissed_ring_)
            draw_incoming(frame.scene, ink_, context_.snapshot, *ring);
        if (quitting_ && logging_out_)
            confirm_card(frame.scene, ink_, kLogOutTitle, kLogOutText, "Log out");
        else if (quitting_)
            confirm_card(frame.scene, ink_, "Quit Dcord?", kQuitText, "Quit", "Cancel", "Log out");
        if (context_.snapshot.connection == discord::Connection::ready && (leaving_ || !joining_.empty()))
        {
            const std::string room = room_title(context_.snapshot, joining_);
            if (leaving_)
                busy_card(frame.scene, ink_, "Leaving the call", "", nullptr, time_);
            else if (!join_error_.empty())
                busy_card(frame.scene, ink_, "Couldn't join " + room, join_error_, "Close", time_);
            else
                busy_card(frame.scene, ink_, "Joining " + room, "", "Cancel", time_);
        }
        if (held_for_ < kHeldSeconds && !held_.empty())
        {
            const float t = held_for_ / kHeldSeconds;
            frame.scene.replay(held_, 1.0f - hui::tween::smoothstep(t), held_x_ * hui::tween::cubic_in_out(t), held_y_ * hui::tween::cubic_in_out(t));
            hui::tween::busy = true;
        }
        else if (!held_.empty())
            held_ = {}; // its memory too
        for (int i = static_cast<int>(banners_.size()) - 1; i >= 0; --i)
            draw_banner(frame.scene, banners_[i]);
        if (context_.snapshot.restart_needed && !restart_said_)
            confirm_card(frame.scene, ink_, "Restart the PS4 to finish the update",
                         "Dcord was updated, but its background program is still the old one: it stays in the console's "
                         "memory until a restart.\n\nUntil then your account may not open, and uploads, members, profiles and "
                         "the shortcuts for games may not work.\n\nHold the PS button, Power, Restart PS4 (rest mode is not "
                         "enough). Then turn GoldHEN on and open Dcord.",
                         "OK", nullptr);
        else if (overlay_prompt_)
            confirm_card(frame.scene, ink_, "Load the in-game overlay?",
                         "The PS5 home screen restarts to load it. Your call stays connected and open games keep "
                         "running; reopen this app from the home screen.",
                         "Load", "Not now");
        else if (context_.snapshot.connection == discord::Connection::ready && !ring)
            update_.draw(context_.snapshot, frame.scene);
        draw_toasts(frame);
    }

    std::span<const app::TourStep> tour() const override
    {
        return kTour;
    }

  private:
    enum class Route
    {
        home,
        server,
        chat,
        voice,
        settings,
    };
    static constexpr float kHeldSeconds = 0.14f;
    Stage stage_;
    mutable DrawList held_; // the frame before the last change of scene, while it fades away
    float held_for_ = kHeldSeconds, held_x_ = 0.0f, held_y_ = 0.0f;
    app::Context &context_;
    Ink ink_;
    Home home_;
    Members members_; // before the screens that show it
    ProfileCard person_;
    PersonMenu menu_;
    std::uint64_t friend_answered_ = 0; // Snapshot::friend_answer already said
    Server server_;
    Chat chat_;
    Login login_;
    VoiceRoom voice_;
    SettingsScreen settings_;
    UpdateDialog update_;
    hui::ui::ToastStack toasts_;
    bool quit_toast_shown_ = false;
    unsigned account_ = 0;
    Route route_ = Route::home;
    Route settings_from_ = Route::home; // the screen Circle returns to from settings
    Route voice_from_ = Route::home; // the screen Circle returns to from the voice room
    std::string dismissed_ring_;     // a ring answered or declined: hidden until it ends
    std::string cued_ring_;          // the ring whose chime has played
    bool from_server_ = false; // the open chat came from a server's page
    bool quitting_ = false;    // the Quit question is up (Circle on Home)
    bool logging_out_ = false; // it became the Log out question (Square)
    bool reinstall_quitting_ = false;
    bool overlay_prompt_ = false; // "Load the in-game overlay?" is up
    bool restart_said_ = false;
    bool system_asked_ = false; // Settings, Developer has its numbers coming
    bool overlay_asked_ = false;  // asked once per app run
    float browser_cooldown_ = 0.0f;
    std::string waiting_dm_; // someone whose DM is being made, opened when it lands
    bool calling_dm_ = false; // ... and called then
    float dm_wait_ = 0.0f;
    // A call being joined or left: a spinner until the core says it is done, so the voice room
    // opens only once connected and Leave goes back only once out of the call.
    std::string joining_;          // the room or DM call being joined
    std::string join_error_;       // why it failed, shown until Circle
    bool leaving_ = false;
    bool join_seen_ = false;       // the core showed this join under way (joining, connecting, securing)
    int reconnect_focus_ = 0;      // the Reconnecting card: 0 Retry now, 1 Settings
    float voice_wait_ = 0.0f;      // seconds since the join or leave was asked for
    // Banners at the top right, newest on top: DMs and mentions, and every server message
    // when that is on (Settings › Notifications). A message from a channel already shown
    // joins its banner (the count on the avatar) instead of stacking another.
    static constexpr float kBannerSeconds = 5.0f, kBannerIn = 0.34f, kBannerOut = 0.2f;
    static constexpr std::size_t kBannerMax = 4;
    struct Banner
    {
        discord::Notice notice;
        float time = 0.0f;
        hui::tween::Spring slot{-1.0f, 0.0f, -1.0f, 0.0f}; // where it is drawn, gliding to its place in the stack
        int count = 1;
    };
    std::vector<Banner> banners_;   // newest first
    std::uint64_t notice_seen_ = 0; // notices only come from live messages, so any new one is news

    // The channel the focus rests on is about to be opened: its history comes first, so it
    // shows at once.
    std::string ahead_;
    float ahead_time_ = 0.0f;
    void look_ahead(const std::string &guild, const std::string &channel, float dt, std::vector<discord::Request> &requests)
    {
        constexpr float kRest = 0.15f;
        if (channel != ahead_)
        {
            ahead_ = channel;
            ahead_time_ = 0.0f;
            return;
        }
        const bool rested = ahead_time_ < kRest && ahead_time_ + dt >= kRest; // once per rest
        ahead_time_ += dt;
        const discord::Snapshot &s = context_.snapshot;
        if (!rested || channel.empty() || s.messages.count(channel) || s.no_access.count(channel))
            return;
        discord::Request r;
        r.kind = discord::Request::Kind::prefetch;
        r.guild_id = guild;
        r.channel_id = channel;
        requests.push_back(r);
    }

    void submit(const discord::Request &request)
    {
        if (request.kind == discord::Request::Kind::quit && !quit_toast_shown_)
        {
            quit_toast_shown_ = true;
            toasts_.push(hui::ui::StatusKind::info, "Quitting Dcord", "This takes a few seconds.");
        }
        discord::Request owned = request;
        owned.account = context_.snapshot.account;
        context_.submit(owned);
    }

    void draw_toasts(app::Frame &frame) const
    {
        hui::ui::Canvas canvas{frame.overlay, context_.fonts};
        toasts_.draw(canvas);
    }

    void update_banners(float dt, app::Feedback &feedback)
    {
        for (const discord::Notice &n : context_.snapshot.notices)
        {
            if (n.seq <= notice_seen_)
                continue;
            notice_seen_ = n.seq;
            const bool call = n.kind > 3; // or a friend request: a banner of its own
            const bool here = !call && route_ == Route::chat && chat_.channel() == n.channel_id;
            if (here || context_.snapshot.connection != discord::Connection::ready)
                continue;
            Banner b;
            b.notice = n;
            for (auto it = banners_.begin(); it != banners_.end(); ++it)
                if (!call && it->notice.channel_id == n.channel_id && it->notice.kind <= 3)
                {
                    b.slot = it->slot;
                    b.count = it->count + 1;
                    b.notice.for_me = n.for_me || it->notice.for_me;
                    banners_.erase(it);
                    break;
                }
            banners_.insert(banners_.begin(), b);
            if (banners_.size() > kBannerMax)
                banners_.pop_back();
            // Each kind its own chime: a DM, a mention a little higher, server chatter low and
            // soft. None in the quiet hours.
            // shortcut: one chime per message; a busy server with every message on is noisy,
            // rate-limit the soft chime if that bites.
            if (call && !n.quiet) // up for joined and sharing, down for left and stopped
                feedback.play(n.kind == 4 || n.kind == 6 || n.kind >= 8 ? hui::audio::Cue::connect : hui::audio::Cue::drop, 1.0f, 0.0f, 0.6f);
            else if (!n.quiet)
                feedback.play(hui::audio::Cue::notify, n.kind == 3 ? 1.0f : n.kind == 2 ? 1.2f : 0.85f, 0.0f,
                              n.kind == 1 ? 0.35f : 1.0f);
        }
        for (std::size_t i = 0; i < banners_.size(); ++i)
        {
            Banner &b = banners_[i];
            b.time += dt;
            if (b.slot.target < 0.0f)
                b.slot.snap(static_cast<float>(i));
            b.slot.target = static_cast<float>(i);
            b.slot.update(dt, 20.0f);
            if (b.time < kBannerIn || b.time > kBannerSeconds - kBannerOut)
                hui::tween::busy = true;
            else
                hui::tween::wake_in(kBannerSeconds - kBannerOut - b.time);
        }
        std::erase_if(banners_, [](const Banner &b) { return b.time >= kBannerSeconds; });
    }

    // Who wrote and where on the first line, the start of what on the second.
    void draw_banner(DrawList &list, const Banner &b) const
    {
        constexpr float kW = 660.0f, kH = 108.0f, kGap = 12.0f;
        const discord::Notice &n = b.notice;
        const float in = hui::tween::quint_out(b.time / kBannerIn);
        const float out = hui::tween::kMotion ? hui::tween::cubic_in((b.time - kBannerSeconds + kBannerOut) / kBannerOut) : 0.0f;
        const Rect r{1920.0f - style::kMargin - kW + 140.0f * (1.0f - in) + 90.0f * out, 24.0f + b.slot.value * (kH + kGap), kW, kH};
        list.push_opacity(std::min(in, 1.0f - out));
        list.shadow(r, 22.0f, 40.0f, Color::rgb(0, 0.5f));
        list.rounded_rect(r, 22.0f, style::kRaisedHigh);
        list.rounded_rect({r.x, r.y + 18.0f, 4.0f, r.h - 36.0f}, 2.0f, n.for_me ? style::kCoral : style::kLine);
        avatar(list, ink_, n.author, r.x + 64.0f, r.cy(), 36.0f, false);
        if (b.count > 1)
            count_badge(list, ink_, b.count, r.x + 104.0f, r.cy() + 26.0f, 30.0f, motion::key("banner", n.channel_id));
        const bool newest = &b == &banners_.front(); // the touchpad opens it
        const float text_x = r.x + 120.0f, text_w = r.w - 148.0f;
        const std::string title = fit(ink_.fonts.semibold, n.title, 25.0f, text_w * 0.5f);
        hui::ui::text(list, ink_.fonts.semibold, title, text_x, r.y + 46.0f, 25.0f, style::kText);
        const float title_w = ink_.fonts.semibold.measure(title, 25.0f) + 20.0f;
        const std::string place = n.place.empty() ? "Direct message" : n.place;
        hui::ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, place, 21.0f, text_w - title_w),
                      r.x + r.w - 28.0f, r.y + 45.0f, 21.0f, style::kFaint, hui::gfx::Align::right);
        hui::ui::text(list, ink_.fonts.regular, fit(ink_.fonts.regular, n.text, 23.0f, text_w - (newest ? 110.0f : 0.0f)),
                      text_x, r.y + 82.0f, 23.0f, style::kDim);
        if (newest)
        {
            const hui::ui::Hint open[] = {{hui::ui::Button::touchpad, "Open"}};
            hui::ui::HintLayout layout;
            layout.size = 26.0f;
            layout.text_size = 19.0f;
            layout.cy = r.y + 75.0f;
            hui::ui::draw_hints(list, ink_.fonts, hint_glyphs(), open, 1, r.x + r.w - 28.0f, true, layout);
        }
        list.pop_opacity();
    }
    // Their DM, made first when there is none, and a call in it if asked.
    void ask_dm(const std::string &user_id, bool call, std::vector<discord::Request> &requests)
    {
        calling_dm_ = call;
        waiting_dm_ = user_id;
        if (context_.snapshot.dm_by_user.count(user_id) != 0)
            return;
        discord::Request r;
        r.kind = discord::Request::Kind::open_dm;
        r.user_id = user_id;
        requests.push_back(r);
    }
    // Settings, reached from the current screen (Circle returns there).
    void open_settings(app::Feedback &feedback)
    {
        settings_.open();
        if (route_ != Route::settings)
            settings_from_ = route_;
        route_ = Route::settings;
        feedback.play(hui::audio::Cue::open);
    }
    // The voice room for channel, reached from the current screen (Circle returns there).
    void open_voice(const std::string &channel)
    {
        voice_.open(channel);
        if (route_ != Route::voice)
            voice_from_ = route_;
        route_ = Route::voice;
    }
    // The voice room for channel once we are connected to it; a spinner until then.
    void await_voice(const discord::Snapshot &s, const std::string &channel)
    {
        if (s.voice.state == discord::VoiceState::connected && s.voice.channel_id == channel)
        {
            open_voice(channel);
            return;
        }
        joining_ = channel;
        join_error_.clear();
        join_seen_ = false;
        leaving_ = false;
        voice_wait_ = 0.0f;
    }
    // Joins a server's voice room unless it is the one we are in, then opens its screen.
    void join_voice(const discord::Snapshot &s, const std::string &guild, const std::string &channel,
                    std::vector<discord::Request> &requests)
    {
        if (!(s.voice.active() && s.voice.channel_id == channel))
        {
            discord::Request r;
            r.kind = discord::Request::Kind::voice_join;
            r.guild_id = guild;
            r.channel_id = channel;
            requests.push_back(r);
        }
        await_voice(s, channel);
    }
    // While a join or leave is under way it has the input. Returns false when nothing is.
    bool update_voice_wait(const hui::InputFrame &input, float dt, app::Feedback &feedback,
                           std::vector<discord::Request> &requests)
    {
        if (joining_.empty() && !leaving_)
            return false;
        const discord::Voice &v = context_.snapshot.voice;
        voice_wait_ += dt;
        // The core's answer lands on a later voice poll, which waits behind whatever the client
        // is fetching (a DM's history): until the core shows this join under way, the state on
        // screen is the old one and says nothing about it.
        const bool under_way = v.state == discord::VoiceState::joining ||
                               v.state == discord::VoiceState::connecting || v.state == discord::VoiceState::securing;
        join_seen_ |= under_way;
        const bool settled = voice_wait_ > 1.5f;
        if (!joining_.empty() && v.state == discord::VoiceState::connected && v.channel_id == joining_)
        {
            open_voice(joining_); // connected, even after a failure was shown: the call is up
            joining_.clear();
            join_error_.clear();
            feedback.play(hui::audio::Cue::open);
        }
        else if (!join_error_.empty())
        {
            if (input.is_pressed(Action::back) || input.is_pressed(Action::confirm))
            {
                joining_.clear();
                join_error_.clear();
                feedback.play(hui::audio::Cue::modal_close);
            }
        }
        else if (!joining_.empty())
        {
            if (join_seen_ && v.state == discord::VoiceState::connected && v.channel_id != joining_)
            {
                // A switch Discord refused: the core stayed in the call we were in.
                join_error_ = "Discord did not confirm that channel. You are still in " +
                              room_title(context_.snapshot, v.channel_id) + ".";
                feedback.play(hui::audio::Cue::error);
            }
            else if ((v.state == discord::VoiceState::error && (join_seen_ || voice_wait_ > 8.0f)) ||
                     (v.state == discord::VoiceState::idle && join_seen_) || voice_wait_ > 30.0f)
            {
                join_error_ = v.state == discord::VoiceState::error && !v.error.empty()
                                  ? v.error
                                  : "The call did not connect. Try again in a moment.";
                if (v.active() && v.channel_id == joining_) // timed out half-way: do not leave it hanging
                {
                    discord::Request r;
                    r.kind = discord::Request::Kind::voice_leave;
                    requests.push_back(r);
                }
                feedback.play(hui::audio::Cue::error);
            }
            else if (input.is_pressed(Action::back)) // changed our mind: leave what was started
            {
                discord::Request r;
                r.kind = discord::Request::Kind::voice_leave;
                requests.push_back(r);
                joining_.clear();
                leaving_ = true;
                voice_wait_ = 0.0f;
                feedback.play(hui::audio::Cue::back);
            }
        }
        else if ((settled && !v.active()) || voice_wait_ > 10.0f)
        {
            leaving_ = false;
            if (route_ == Route::voice)
            {
                route_ = voice_from_;
            }
        }
        return true;
    }
    float time_ = 0.0f;
};

} // namespace

} // namespace screens

namespace hui::app
{

namespace
{
std::unique_ptr<Concept> make_app(Context &context)
{
    return std::make_unique<screens::DiscordApp>(context);
}
constexpr ConceptFactory kRegistry[] = {make_app};
} // namespace

std::span<const ConceptFactory> concept_registry()
{
    return kRegistry;
}

} // namespace hui::app
