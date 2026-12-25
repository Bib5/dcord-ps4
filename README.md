<div align="center">

<img src="docs/images/banner.png" alt="Dcord PS4: Discord chat, voice and screen shares on a jailbroken PS4. The call stays on while you play." width="100%">

**An unofficial PS4 port of [dcord](https://github.com/abhi245y/dcord), the native Discord client for the PS5 by [abhi245y](https://github.com/abhi245y).**

**This port is vibecoded:** an AI (Claude) wrote the PS4 code, and one person tested it on a real console.

**[Download](https://github.com/Bib5/dcord-ps4/releases/latest)** · [Install](#install) · [What works](#what-works) · [How it works](#how-it-works) · [Measurements](docs/MEASUREMENTS.md) · [Build](#build)

</div>

> [!WARNING]
> - Unofficial Discord clients break Discord's Terms of Service. **Your account can be banned.** Use a test account.
> - Tested on **one** console: PS4, firmware 14.02, GoldHEN. Calls in games are turned off on any other firmware, because the program reads fixed addresses of 14.02.
> - Not affiliated with Discord, Sony, GoldHEN or the author of dcord. Please do not report problems of this port to dcord.

<div align="center"><img src="docs/images/tour.gif" alt="A walk through the app: Home, a chat, a voice room, a person's menu and the accent colour" width="800"></div>

| | |
|---|---|
| ![A chat with formatted text](docs/images/chat.png) | ![A voice room with a person's menu](docs/images/voice.png) |
| ![A server with its rooms, channels and members](docs/images/server.png) | ![The accent colour in Settings](docs/images/settings.png) |

The pictures come from the app's own renderer, with an invented account.

## What works

Confirmed on the console:

- Chat in servers and DMs, with embeds, emoji and pictures.
- Voice calls in both directions, with Discord's end-to-end encryption (DAVE).
- The call goes on in the game, with your microphone. No PC or phone is needed.
- Mute and deafen in the game: touchpad + R3 and touchpad + L3. You can change both.
- Watching someone's screen in the call, at 720p and 30 pictures a second.
- "Playing …" with the name of the game, its cover and the time.
- Uploads of screenshots and files.
- GIFs that move (**Settings → Appearance** turns them off).
- Videos in messages: MP4 and MOV with H.264, with sound, pause and jumps of 10 seconds. HEVC, VP9 and AV1 do not play.
- Streams and videos of up to 720p fill the television: the console itself enlarges them, which takes much less work. If one does not fill the television, turn off **Settings → Appearance → Streams enlarged by the PS4**.
- Notifications for calls and messages.
- An account in 27 servers with 129 conversations: the background program takes 21 MB at the most.
- Animations. They are off until you turn them on in **Settings → Appearance**.

Built and tested only on a computer so far. Please say if something does not work on your console:

- The faster start and Home shown from the last time.
- Animated avatars and banners, and who is typing.
- The DMs tab, and **Settings → Developer**: temperatures, processor and memory in use.
- Names in decorated letters (𝗯𝗼𝗹𝗱, ꜱᴍᴀʟʟ ᴄᴀᴘꜱ, 『brackets』), and Japanese, Chinese, Korean and Arabic with the console's own fonts.
- Friend requests, volume and mute for one person, accent colours.

Not included: sharing your own screen, the PS5 overlay, and dcord's Bluetooth and USB headsets.

### Rest mode

It works with this version: four times out of four, after chatting (twice), with a game and a call still on, and after a call. Dcord connects again by itself in under five seconds. With the versions before this one the console did not go to sleep twice, after longer sessions in which a stream was watched too: the light pulsed white and did not turn orange. The cause was not found, and rest mode after a stream is not tested with this version yet.

### Games

The call and the microphone worked in 14 games. GTA V crashed once and worked the next time.
Minecraft (CUSA00265) is not tested: on this console it is very slow without Dcord too.
If a game crashes right after the plugin loads, the app remembers it and waits longer the next time.

## Install

1. Download the `.pkg` file from the [latest release](https://github.com/Bib5/dcord-ps4/releases/latest), under **Assets**.
2. Put it on a USB stick, or copy it to `/data/pkg` with GoldHEN's FTP server (that is how it was tested).
3. In GoldHEN, turn on **Enable PayLoader Server**. The app needs it for calls in games.
4. Install the `.pkg` with Package Installer.
5. Open Dcord PS4 and sign in with your password and 2FA code, or with a QR code. Discord may ask for a captcha. The app cannot show one, so try the other way to sign in.

After an update, just open Dcord: it asks the old background program to end, waits until nothing of it is left, and starts the new one. A call that is on at that moment ends. (Tested on a Mac, inside another process; not on a console yet. If the old one does not leave, Dcord tells you to restart the console.)

> [!CAUTION]
> While the PayLoader server is on, any device in your network can run code on the console. Use it only in a network you trust.

## How it works

| Part | What it does |
|---|---|
| The app (`ps4/ui`, `app/`) | dcord's interface, drawn on the CPU. The PS4 has no shader compiler that homebrew may ship. |
| The background program (`ps4/prx/ingame.c`, `src/`) | dcord's core: one Discord connection that stays up when a game starts. The app sends it to the PayLoader. |
| The game plugin (`ps4/prx/voice_inject.c`) | Plays the call and reads the microphone inside the game. It loads only during a call, and only after the game itself plays sound. |

**Your data.** The session is in `/data/ps4-discord/token`, and the last Home (names, servers, small pictures) in `/data/ps4-discord/home`. Both are encrypted with a key made from the console, so a copy is no use on another device. Code that runs on your console can still read them. Log out deletes both. Logs hold no tokens, names of people or messages. They do hold Discord's numbers for some channels and people, and the names of the games you start.

**What leaves the console.** The app talks to Discord. Four other sites are asked only for pictures: media.tenor.com and media.giphy.com for the moving version of a GIF that someone posted from there, orbispatches.com gets the code of the game you play (like CUSA00419) when Discord has no cover for it, and cdn.jsdelivr.net the emoji that are newer than the package. The cover of the game you play is proxied through dcord's own Discord application, which its author let this port keep using. **Settings → Privacy → Share game activity** turns the first one off. The app sends nothing to Sony or to the author of this port.

## Measurements

Start, on a Mac with the speed of the console's disc, after a restart of the console:

| Time from the app's start, in ms | Before | Now | Change |
|---|---|---|---|
| The first screen | 2,130 | 104 | −95% |
| Home with your account on it | 4,734 | 104 | −98% |
| The background program is sent | 2,478 | 263 | −89% |
| The account is up to date | 4,734 | 2,541 | −46% |

The console also needs about 750 ms to load any version of the app before this. Of the last row, 2,200 ms are the PayLoader and Discord.

Use, in millions of processor instructions a second, for the app and the background program together, with a simulated Discord server:

| | First | Before | Now | Now against first | Now, Animations on |
|---|---|---|---|---|---|
| Home, nothing happens | 98.2 | 7.3 | 5.6 | −94% | 5.6 |
| Home, moving around all the time | 105.6 | 27.0 | 19.7 | −81% | 19.6 |
| A chat is open, with a new message every two seconds | 144.5 | 12.9 | 7.3 | −95% | 17.6 |
| In a call, voice room | 115.2 | 49.7 | 38.4 | −67% | 42.3 |
| In a call, watching a 720p stream | 1306.5 | 334.9 | 84.6 | −94% | 87.0 |
| In a game, in a call, people talk | 84.2 | 66.2 | 46.0 | −45% | 46.4 |
| In a game, in a call, silence | 38.4 | 13.3 | 12.9 | −66% | 13.3 |
| In a game, no call | 3.7 | 1.3 | 0.9 | −76% | 1.0 |

"First" is before any optimisation, "Before" is the version of 24 Dec 2026, 00:45, with its own, simpler animations on.

The same for an account in 27 servers where something happens every second, with pictures in the chats and animations on. "Before" is the version of 24 Dec 2026, 16:19:

| | Before | Now | Change | Wake-ups before | Wake-ups now | Memory before | Memory now |
|---|---|---|---|---|---|---|---|
| Home, nobody touches it | 92.0 | 10.9 | −88% | 104 | 105 | 46 MB | 47 MB |
| Home, moving around all the time | 419.2 | 204.7 | −51% | 567 | 241 | 49 MB | 52 MB |
| The servers, scrolling all the time | 747.0 | 258.7 | −65% | 573 | 240 | 67 MB | 77 MB |
| A chat is open | 126.2 | 19.2 | −85% | 155 | 105 | 67 MB | 74 MB |
| A chat, scrolling all the time | 412.2 | 200.7 | −51% | 568 | 242 | 66 MB | 74 MB |
| In a call, voice room | 143.6 | 43.4 | −70% | 489 | 416 | 62 MB | 60 MB |
| In a call, a stream of a desktop: 28% of it moves | 199.0 | 93.6 | −53% | 537 | 446 | 65 MB | 68 MB |
| In a call, a stream of a game: all of it moves | 213.8 | 140.9 | −34% | 536 | 450 | 77 MB | 71 MB |
| In a game, in a call, people talk | 63.8 | 50.1 | −21% | 153 | 153 | 64 MB | 66 MB |
| In a game, in a call, silence | 13.4 | 13.7 | +2% | 158 | 158 | 64 MB | 66 MB |
| In a game, no call | 1.5 | 1.5 | 0% | 29 | 30 | 64 MB | 65 MB |

How these are measured, what limits the calls and the streams, and the numbers from the console itself: [docs/MEASUREMENTS.md](docs/MEASUREMENTS.md).

## Build

You need macOS on Apple silicon with Rosetta, Homebrew's `llvm@18`, `cmake` and `ffmpeg`, [OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) 0.5.4 in `~/.local/openorbis`, and [ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk) built from source in `~/.local/ps4-payload-sdk`.

```bash
make deps   # the libraries, with checked sums, and DAVE
make test   # every test, on the Mac
make pkg    # the package, in build/pkg-<date>/
```

`make pkg TEST=1` builds a second app, **Dcord PS4 (test)**, under another title (DCPS00002), with a grey icon. It installs
beside the first one and shares its account, its settings and its background program; only its own log,
`/data/ps4-discord-test-app.txt`, is apart. Use it to try something out without touching the app you use.

What it tries now is the way towards sharing the PS4's own screen. After it was the last one opened, the plugin
notes what a game gives libSceVideoOut; after the first app, it leaves that library alone. `push.py test capture`
also makes it load the console's capture libraries at its next start, one by one, and that can end the app: what
it found is in `/data/ps4-discord-test-capture.txt`, and the next time it goes on after the one that did.

With the console on and its FTP server too, `PS4_HOST=<address> python3 ps4/ui/push.py` copies the newest package to `/data/pkg` (`push.py test` the second app), `PS4_HOST=<address> python3 ps4/logs.py` reads the logs, and `PS4_HOST=<address> python3 ps4/use.py` makes a table of what Dcord used, from those logs.

## Other Discord projects for the PS4

- [PSCordia](https://github.com/sedsujim/PSCordia): a separate native client with voice in games.
- [ps4-discord-voice](https://github.com/OSurivO/ps4-discord-voice): voice in games, controlled from a web page.

## Contact

- Something does not work: [open an issue](https://github.com/Bib5/dcord-ps4/issues) with your firmware, your GoldHEN version and the game's CUSA code.
- Questions, or you want to test it on another firmware: `chizda` on Discord.

## Credits and licence

- [dcord](https://github.com/abhi245y/dcord) by abhi245y: the Discord core, the voice engine and the screens. The name is used with his permission (24 Dec 2026), on the understanding that this port says plainly that it is the PS4 one.
- The interface toolkit is by BlackBearReloaded (GPL-3.0-or-later).
- [OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain), [ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk) and GoldHEN.
- The libraries, fonts, sounds and emoji: [ps4/THIRD_PARTY.md](ps4/THIRD_PARTY.md) and [app/THIRD_PARTY_NOTICES.md](app/THIRD_PARTY_NOTICES.md).
- The logo is this project's own. It is drawn by hand in [docs/logo.svg](docs/logo.svg).

[AGPL-3.0-or-later](LICENSE), like dcord. The toolkit's files keep their GPL-3.0-or-later headers.
