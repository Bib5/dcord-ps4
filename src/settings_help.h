// SPDX-License-Identifier: AGPL-3.0-or-later
// Help text for every setting, shown in the app's help pane and the overlay menu's help
// view. One source for both. Rules (settings style guide): 2-4 short sentences, plain
// words, the glossary's terms; say what it does, what it affects, what values mean.
// id = the setting's pref key, or the fixed id of a non-pref row.
#pragma once

struct SettingHelp {
    const char *id;
    const char *title;
    const char *text;
};

// The console the texts name; the PS4 port has its own rows too.
#ifdef DCORD_PS4
#define CONSOLE "PS4"
#else
#define CONSOLE "PS5"
#endif

static const struct SettingHelp kSettingHelp[] = {
    // Account
#ifdef DCORD_PS4
    {"sign_out", "Log out",
     "Ends this session with Discord and forgets it on this console. You sign in again with a QR code or "
     "your password."},
    {"share_shots", "Screenshots",
     "Take one with the SHARE button, in any game. With a chat open in Dcord it is attached to your next "
     "message; otherwise it waits 30 minutes for you to paste it. Nothing is sent by itself."},
    {"mute_combo", "Mute shortcut",
     "Hold these buttons together in a game to mute or unmute your microphone. You hear two beeps: down "
     "for muted, up for live. The game sees the buttons too, so pick ones it does not use together."},
    {"deafen_combo", "Deafen shortcut",
     "Hold these buttons together in a game to stop hearing the call, and to hear it again."},
    {"combo_hold", "Hold time", "How long the buttons must be held before a shortcut works."},
    {"in_games", "Calls in games",
     "Your call follows you into games through GoldHEN. It needs GoldHEN's PayLoader server: on the PS4 home "
     "screen open GoldHEN, Server Settings, Enable PayLoader Server. Then restart Dcord."},
    {"send_logs", "Share logs",
     "Off unless you turn it on. Once a day Dcord sends its own logs to the project, on GitHub: firmware, PS4 or Pro, speed, memory, "
     "errors, and the codes of the games it was used in (like CUSA00419). No messages, no names, nothing about your account. "
     "What went last is on the console: /data/ps4-discord-report.txt."},
    {"privacy_data", "Data on this console",
     "Dcord keeps your sign-in and the last Home (both encrypted for this console), your settings and its logs "
     "in /data/ps4-discord*. Your password is never saved."},
#endif
    {"account", "Account",
     "The Discord account signed in for this " CONSOLE " user. Each " CONSOLE " user signs in separately."},
    {"sign_out", "Sign out",
     "Signs this " CONSOLE " user out of Discord and ends the session. You scan a QR code to sign in again."},
    {"quit", "Quit Dcord",
     "Ends calls, streams and notifications, and closes Dcord. Closing with the PS button instead "
     "keeps calls and notifications running."},

    // Voice
    {"mic_gain", "Microphone volume",
     "How loud others hear you. Join a call to see your level move as you speak."},
    {"mic_sensitivity", "Microphone sensitivity",
     "How easily Dcord decides you are speaking. Higher picks up quieter speech, and more "
     "background noise. Start in the middle; raise it if others miss your first words."},
    {"call_volume", "Call volume",
     "How loud other people sound in calls, on every output."},
    {"headset_volume", "Headset volume",
     "Volume of USB and Bluetooth headsets. For TV / Controller, use the " CONSOLE "'s own volume."},
    {"call_game_audio", "Game sound during calls",
     "Game sound in a USB or Bluetooth headset while you are in a call. Lowered while talking turns "
     "the game down whenever someone speaks. Off plays only the call."},
    {"mute_tv", "Mute TV when using a headset",
     "Keeps the TV silent while a USB or Bluetooth headset plays the game. Turn it off to hear the "
     "game on both."},

    // Headsets
    {"usb_headset", "USB headset",
     "Automatic uses USB headsets the " CONSOLE " can't use itself. Always also takes headsets the " CONSOLE " "
     "supports, during calls. Manual uses only the device you pick. Off leaves USB audio to the " CONSOLE "."},
    {"usb_device", "USB headset device",
     "The USB headset Dcord uses in Manual mode. Plug it in, then pick it here."},
    {"bluetooth", "Bluetooth",
     "Dcord's own Bluetooth, through a USB Bluetooth adapter plugged into the " CONSOLE ". The " CONSOLE "'s "
     "built-in Bluetooth can't carry headset audio for apps."},
    {"bt_device", "Bluetooth headset",
     "Pair and connect a Bluetooth headset. A paired headset reconnects when Bluetooth turns on."},
    {"bt_handsfree", "Bluetooth call mode",
     "High quality sounds best. Low latency uses the headset's hands-free mode: less delay, "
     "phone-quality sound."},

    // Go Live
    {"golive_quality", "Stream quality",
     "Resolution and frame rate of your stream. Above 720p 30 fps may need Nitro or a boosted "
     "server. Applies from your next stream."},
    {"golive_method", "Method",
     "Two ways to share your screen. PS4 encoder sends all that is on the TV, notifications too. Game picture "
     "copies the game's own picture and compresses it on the processor; outside a game viewers see that you have "
     "none open. Applies from your next stream."},
    {"golive_size", "Resolution",
     "The size of the picture your viewers get. Auto is 720p, the most the PS4 gives to apps. A smaller one "
     "helps on a slow connection."},
    {"golive_fps", "Frame rate",
     "Pictures a second. Auto follows Discord: 60 with Nitro, else 30. If the PS4 cannot give the one you pick, "
     "your stream uses the other. At 60 the PS4 may stop recording your game."},
    {"golive_sound", "Sound",
     "Viewers hear what the PS4 plays: the game, music, videos, the console's menus. The call is left out. If it is "
     "found in the sound all the same, the sound stops, so that nobody hears themselves. Applies from your next stream."},
    {"golive_bitrate", "Bitrate",
     "How much data your stream uses. Recommended matches the quality. A higher bitrate gives a "
     "sharper picture on a fast connection."},

    // Overlay
    {"overlay", "Overlay",
     "Shows your call on top of games: who is talking, the overlay menu, and TV / Controller audio "
     "while you play. Turning it on reloads the home screen once."},
    {"overlay_open", "Overlay button",
     "How you open the overlay menu in a game: hold Options, or a combo of 2 or more buttons. "
     "Record a combo in the overlay: Settings, Overlay, Record button combo."},
    {"overlay_hold", "Button hold time",
     "How long to hold the overlay button before the menu opens. Longer avoids opening it by accident."},
    {"overlay_glance", "Speaker card",
     "A small card showing who is talking while the overlay menu is closed. While someone talks "
     "hides it when everyone is quiet."},
    {"overlay_card_corner", "Speaker card position", "Where the speaker card sits on screen."},
    {"overlay_pill_corner", "Live badge position", "Where the live badge sits while you stream."},
    {"overlay_autoload", "Load when Dcord starts",
     "If the overlay isn't loaded when Dcord starts, the home screen reloads once to load it."},
    {"reload_overlay", "Reload overlay",
     "Reloads the home screen to load the overlay again. Use it if the overlay stops responding. "
     "A running game keeps running."},
    {"record_combo", "Record button combo",
     "Hold 2 or more buttons together for 2 seconds to make them the overlay button. Holding "
     "Circle alone cancels."},
    {"input", "Input",
     "The microphone the call uses. Automatic picks for you. TV / Controller uses the " CONSOLE "'s own "
     "microphone."},
    {"output", "Output",
     "Where you hear the call. Automatic picks for you. TV / Controller uses the " CONSOLE "'s own audio: "
     "the TV, or headphones in the controller."},

    // Notifications
    {"notify_dm", "DMs and mentions",
     "Banners and " CONSOLE " notifications for direct messages and @mentions. Chats you muted in Discord "
     "stay quiet."},
    {"notify_server", "Server messages",
     "Messages in servers that don't mention you. Follow Discord uses each server's setting from "
     "your account. All messages notifies for every one."},
    {"notify_voice", "Joining and leaving", "Who joins or leaves the call you are in."},
    {"notify_stream", "Screen shares", "Who starts or stops sharing their screen in your call."},
    {"notify_system", "Notifications while gaming",
     "" CONSOLE " notifications when a game or another app is in front of Dcord. Inside Dcord, banners show "
     "instead."},
    {"notify_live", "Notifications while streaming",
     "" CONSOLE " notifications during your stream. Viewers see your whole screen, so Off keeps messages "
     "off your stream."},
    {"quiet_hours", "Quiet hours",
     "No sounds and no " CONSOLE " notifications during these hours. Banners inside Dcord still show."},

    // Sounds and controls
    {"ui_volume", "Navigation sounds", "Sounds for moving around, selecting and going back."},
    {"sfx_volume", "Notification sounds", "Sounds for calls, banners and other alerts."},
    {"reduced_motion", "Reduce motion", "Fewer and shorter animations."},
    {"animations", "Animations", "Focus glides, screens and cards fade in. Off: everything changes at once."},
    {"play_gifs", "Play GIFs", "GIFs in chats, and animated pictures and banners on profiles and in calls. Off: only their first picture, which uses less."},
    {"system_console", "The console", "Read from the console once a second, only while this page is open. A line without a number is one this firmware does not give."},
    {"system_app", "Dcord", "The app draws the screens and stops while a game runs. The background program keeps the connection and the call. 100% is one of the eight cores."},
    {"accent", "Accent color", "The colour of the focus, the buttons and what is unread or live."},
    {"accent_hue", "Custom color", "Left and Right go round the colours."},
    {"swap_confirm", "Swap Cross and Circle", "Circle selects and Cross goes back, as on some " CONSOLE " setups."},

    // Privacy
    {"share_game", "Share game activity",
     "Shows the " CONSOLE " game you are playing on your Discord profile, with its cover. When Discord has no "
     "cover, the game's code (like CUSA00419) is sent to orbispatches.com to find one."},
    {"privacy_data", "Data on this console",
     "Dcord keeps your sign-in (encrypted, per " CONSOLE " user), your settings and its logs in /data/dcord. "
     "Share only the logs folder when reporting a bug."},

    // About
    {"version", "Version", "The installed version. Include it in bug reports."},
    {"updates", "Updates",
     "Checks Dcord's releases on GitHub. An update downloads in the background and installs when "
     "you restart Dcord."},
    {"previous_version", "Previous version",
     "Puts back the version you had before the last update. Available until the next update."},
    {"license", "License", "Dcord is free software under the AGPL 3.0."},
    {"source", "Based on", "This is a PS4 port of dcord, the Discord client for the PS5 by abhi245y."},
    {"emoji", "Emoji", "Emoji artwork by Twemoji, under CC-BY 4.0."},
};

static const unsigned kSettingHelpCount = sizeof kSettingHelp / sizeof *kSettingHelp;
