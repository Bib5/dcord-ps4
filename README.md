<div align="center">

<img src="docs/images/banner.png" alt="Dcord PS4: Discord chat, voice and screen shares on a jailbroken PS4. The call stays on while you play." width="100%">

**An unofficial PS4 port of [dcord](https://github.com/abhi245y/dcord), the native Discord client for the PS5 by [abhi245y](https://github.com/abhi245y).**

**This port is vibecoded:** an AI (Claude) wrote the PS4 code, and one person tested it on a real console.

**[Download](https://github.com/Bib5/dcord-ps4/releases/latest)** · [Install](#install) · [What works](#what-works) · [Share logs](#share-logs) · [How it works](#how-it-works) · [If something goes wrong](#if-something-goes-wrong) · [Build](#build)

</div>

> [!TIP]
> **Help it run on more consoles.** It is tested on one PS4. If you want to contribute without writing code, turn on **Settings → Privacy → Share logs**. It is off unless you turn it on. [What it sends](#share-logs).

> [!WARNING]
> - **Voice inside games works only on firmware 14.02.** On another firmware the call ends when a game starts. Chat and calls outside games should work there, but nobody has tested it. Do not update your console only for this app: you normally cannot go back.
> - Unofficial Discord clients break Discord's Terms of Service. **Your account can be banned.** Use a second account, not your main one.
> - Tested on **one** console: PS4, firmware 14.02, GoldHEN.
> - Not affiliated with Discord, Sony, GoldHEN or the author of dcord. Please do not report problems of this port to dcord.

<div align="center"><img src="docs/images/tour.gif" alt="A walk through the app: Home, a chat, a voice room, a person's menu and the accent colour" width="800"></div>

| | |
|---|---|
| ![A chat with formatted text](docs/images/chat.png) | ![A voice room with a person's menu](docs/images/voice.png) |
| ![A server with its rooms, channels and members](docs/images/server.png) | ![The accent colour in Settings](docs/images/settings.png) |

The pictures come from the app's own renderer, with an invented account.

## Install

**Before you start**

- You need a PS4 with GoldHEN.
- Make a second Discord account on your phone or PC, confirm its email, and add it to your friends' server.

**Steps**

1. Download the `.pkg` file of the [latest release](https://github.com/Bib5/dcord-ps4/releases/latest). It is under **Assets**. You do not need the "Source code" files.
2. Put it on a USB stick, like any other `.pkg`. If you use FTP, copy it to `/data/pkg` instead.
3. In GoldHEN's menu, open **Server Settings** and turn on **Enable PayLoader Server** (some versions call it BinLoader Server).
4. Install the `.pkg` with Package Installer.
5. Open Dcord PS4 and sign in, with your password and 2FA code or with a QR code. **The QR code signs in the account that is open on the phone**, so switch to your second account there first. Your password and code go only to Discord and are not saved.

> [!CAUTION]
> While the PayLoader server is on, any device in your network can run code on the console. Use it only in a network you trust, like your own at home, never in a dorm or on public Wi-Fi. Dcord uses it to start the part that keeps your call on in games. It needs it when you first open Dcord after the console was restarted, and after an update. Without it, chat and calls still work, but a call stops when a game starts.

### Mute, quit, update, remove

- **Mute in a game:** hold the touchpad button and R3 together. For deafen, the touchpad button and L3. You can change both in **Settings → In games**.
- **Close or quit:** if you close the app from the PS4's menu, Dcord stays connected in the background and you still get notifications. **Quit**, inside Dcord, stops calls and notifications until you open it again.
- **Update:** Dcord does not tell you about new versions, so look at the [releases](https://github.com/Bib5/dcord-ps4/releases). Delete the old app, then install the new `.pkg` the same way. Your sign-in and settings stay. If Dcord then asks for a restart of the console, the old background program is still running.
- **Remove:** choose **Log out** in Dcord, delete the app, and restart the console. Logs and settings stay in `/data`, in files and folders whose names begin with `ps4-discord`. You can delete them over FTP.

### If something goes wrong

| What happens | What to do |
|---|---|
| Discord asks for a captcha | Dcord cannot show one. Try the other way to sign in, or wait a few hours and try again. |
| The call stops when a game starts | This works only on firmware 14.02. If you have it, turn on the PayLoader server, close Dcord and open it again. **Settings → In games** should then say "Ready". |
| Nobody hears you | Check that you are not muted, and that the PS4 itself recognises your headset. |
| A game closes just after the call moves into it | Start it again. Dcord remembers that game and waits longer the next time. |
| Something else | See [Contact](#contact). |

## What works

Confirmed on the console:

- Chat in servers and DMs, with embeds, emoji and pictures.
- Voice calls in both directions, with Discord's end-to-end encryption (DAVE).
- The call goes on in the game, with your microphone (firmware 14.02 only). No PC or phone is needed.
- Mute and deafen in the game, with buttons you can change.
- Watching someone's screen in the call, at 720p and 30 pictures a second.
- **Sharing your own screen, with sound**: see [Go Live](#go-live).
- "Playing …" with the name of the game, its cover and the time.
- Uploads of screenshots and files.
- GIFs that move (**Settings → Appearance** turns them off).
- Videos in messages: MP4 and MOV with H.264, with sound, pause and jumps of 10 seconds. HEVC, VP9 and AV1 do not play.
- Streams and videos of up to 720p fill the television: the console itself enlarges them, which takes much less work. If one does not fill the television, turn off **Settings → Appearance → Streams enlarged by the PS4**.
- Notifications for calls and messages.
- An account in 27 servers with 129 conversations: the background program takes 21 MB at the most.
- Animations. They are off until you turn them on in **Settings → Appearance**.

Built and tested only on a computer so far. Please say if something does not work on your console:

- In Go Live: 540p and 360p, and the second method ("Game picture") with a game on the screen.
- The 1.2 package itself. It is 1.1, which was tried on the console, with Share logs added.
- Share logs.
- The faster start and Home shown from the last time.
- Animated avatars and banners, and who is typing.
- The DMs tab, and **Settings → Developer**: temperatures, processor and memory in use.
- Names in decorated letters (𝗯𝗼𝗹𝗱, ꜱᴍᴀʟʟ ᴄᴀᴘꜱ, 『brackets』), and Japanese, Chinese, Korean and Arabic with the console's own fonts.
- Friend requests, volume and mute for one person, accent colours.

Not included: the PS5 overlay. Dcord uses the headset and microphone that the PS4 itself recognises; dcord's own support for other Bluetooth and USB headsets is not in this port.

### Go Live

Join a call and choose **Go Live** in the voice room. The PayLoader server has to be on when Dcord starts, as for calls in games. Tried on one ordinary PS4 with firmware 14.02; nobody has tried a PS4 Pro.

- **Everything on the television is shared**, notifications and messages too. The PS4's own video encoder does the work, so it takes little: 3 to 9% of one processor core at 720p. GTA V ran beside it, with no picture lost in 13,721. The longest share so far, with 1.1, was 37 minutes at a steady 30 pictures a second.
- **720p at 30 or 60 pictures a second.** Auto picks 60 with Nitro and 30 without, as Discord does. At 60 the PS4 may stop recording your game. Resolution, frame rate and bitrate are in **Settings → Go Live**, and the voice room shows what really goes out.
- **Viewers hear what the television plays, and Dcord keeps the call out of it**, so they do not hear themselves. Outside games, with a headset on, the call was not in it at all. In a game it can be in the part with the PS4's own sounds. Dcord then leaves that part out while someone speaks, but it can be wrong: once in 37 minutes next to GTA V it let that part through for 36 seconds. If your viewers hear themselves, turn off **Settings → Go Live → Sound**.
- There is a second method, **Game picture**: a copy of the game's own picture at 540p, compressed on the processor. It is experimental.

Known problem: once, with Go Live on, the screen and the game froze when SHARE was held for GoldHEN's cheat menu, and the console had to be restarted. It did not happen again on 28 December, without Dcord, in a call and with Go Live on. The cause is not known; the same is reported [without Dcord](https://github.com/GoldHEN/GoldHEN/issues/395). Save your game before you try that.

### Rest mode

It works with 1.0: four times out of four, after chatting (twice), with a game and a call still on, and after a call. Dcord connects again by itself in under five seconds. With the versions before 1.0 the console did not go to sleep twice, after longer sessions in which a stream was watched too: the light pulsed white and did not turn orange. With 1.1 it happened again, after Go Live. In all the logs so far the console slept five times out of five when no stream had been watched or shared since Dcord started, and never in the three sessions where one had. So: **after a stream, turn the console off instead of putting it to rest.** The cause is not found yet.

### Games

The call and the microphone worked in 14 games. GTA V crashed once and worked the next time.
Minecraft (CUSA00265) is not tested: on this console it is very slow without Dcord too.
Home screens like Itemzflow and Orbita are not taken for games, and the call stays for a minute while you choose a game there (since 1.1).
If a game crashes right after the plugin loads, the app remembers it and waits longer the next time.

## How it works

| Part | What it does |
|---|---|
| The app (`ps4/ui`, `app/`) | dcord's interface, drawn on the CPU. The PS4 has no shader compiler that homebrew may ship. |
| The background program (`ps4/prx/ingame.c`, `src/`) | dcord's core: one Discord connection that stays up when a game starts. The app sends it to the PayLoader. |
| The game plugin (`ps4/prx/voice_inject.c`) | Plays the call and reads the microphone inside the game. It loads only during a call, and only after the game itself plays sound. |

**Your data.** The session is in `/data/ps4-discord/token`, and the last Home (names, servers, small pictures) in `/data/ps4-discord/home`. Both are encrypted with a key made from the console, so a copy is no use on another device. Code that runs on your console can still read them. Log out deletes both. Logs hold no tokens, names of people or messages. They do hold Discord's numbers for some channels and people, and the names of the games you start.

**What leaves the console.** The app talks to Discord. Four other sites are asked only for pictures: media.tenor.com and media.giphy.com for the moving version of a GIF that someone posted from there, orbispatches.com gets the code of the game you play (like CUSA00419) when Discord has no cover for it, and cdn.jsdelivr.net the emoji that are newer than the package. The cover of the game you play is proxied through dcord's own Discord application, which its author let this port keep using. **Settings → Privacy → Share game activity** turns off everything about the game you play. The app sends nothing to Sony, and nothing to the author of this port unless you turn on Share logs.

## Share logs

I have one PS4, so that is the only one Dcord is tuned for. If you want to contribute to the project without writing code, turn on **Settings → Privacy → Share logs**. **It is off unless you turn it on**, and you can turn it off again at any time.

Once a day, and never in the middle of a call, Dcord then sends its own logs:

| Goes | Does not go |
|---|---|
| Firmware, and whether it is a PS4 Pro | Messages, files, pictures, sound |
| How long starting, drawing, streams and calls take | Names of people, servers, channels or your account |
| Processor and memory in use, temperatures | Discord's numbers for people, servers and channels |
| Errors and crashes | Your sign-in, IP addresses, links |
| Codes of the games you started while it ran, like CUSA00419 | Names of games |

- Only kinds of lines that are on [a list](ps4/ui/report.c) go. Long numbers and addresses are taken out of them, and the server refuses a report that still has any.
- **You can read what went:** the last report stays on the console, word for word, in `/data/ps4-discord-report.txt`.
- It goes over HTTPS to [a small program](tools/reports) at Cloudflare, which puts it into a private repository on GitHub that only the author of this port reads. The program does not write down who sent it; Cloudflare sees your IP address, as any site you visit does.
- What I learn from them is used to fix and speed up Dcord. To have your reports deleted, write to me with the day and the firmware.

## Measurements

With the app closed and no call, the background program used about 0.14% of one processor core and 11 MB on the console. How much everything else takes, before and after the optimisations, is in [docs/MEASUREMENTS.md](docs/MEASUREMENTS.md).

## Contact

- [Open an issue](https://github.com/Bib5/dcord-ps4/issues), or write to `chizda` on Discord.
- Say what happened, your firmware, your GoldHEN version and the name of the game. You do not need to send logs yourself: [Share logs](#share-logs) does it, if you want to.
- You have another firmware? Tell me what works and what does not.

## Build

You need macOS on Apple silicon with Rosetta, Homebrew's `llvm@18`, `cmake`, `nasm` and `ffmpeg`, [OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) 0.5.4 in `~/.local/openorbis`, and [ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk) built from source in `~/.local/ps4-payload-sdk`.

```bash
make deps   # the libraries, with checked sums, and DAVE
make test   # every test, on the Mac
make pkg    # the package, in build/pkg-<date>/
```

`make pkg TEST=1` builds a second app, **Dcord PS4 (test)**, under another title (DCPS00002), with a grey icon. It installs
beside the first one and shares only its account: the background program, the settings, the game plugin and the logs
(`/data/ps4-discord-test-*`) are its own. Use it to try something out without touching the app you use, and use one of
the two at a time.

With the console on and its FTP server too, `PS4_HOST=<address> python3 ps4/ui/push.py` copies the newest package to `/data/pkg` (`push.py test` the second app), `PS4_HOST=<address> python3 ps4/logs.py` reads the logs, and `PS4_HOST=<address> python3 ps4/use.py` makes a table of what Dcord used, from those logs.

## Other Discord projects for the PS4

- [PSCordia](https://github.com/sedsujim/PSCordia): a separate native client with voice in games.
- [ps4-discord-voice](https://github.com/OSurivO/ps4-discord-voice): voice in games, controlled from a web page.

## Credits and licence

- [dcord](https://github.com/abhi245y/dcord) by abhi245y: the Discord core, the voice engine and the screens. The name is used with the author's permission (24 Dec 2026), on the understanding that this port says plainly that it is the PS4 one.
- The interface toolkit is [ps5-homebrew-ui](https://github.com/BlackBearRevived/ps5-homebrew-ui) by BlackBearReloaded, now BlackBearRevived on GitHub (GPL-3.0-or-later).
- [OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain), [ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk) and GoldHEN.
- The libraries, fonts, sounds and emoji: [ps4/THIRD_PARTY.md](ps4/THIRD_PARTY.md) and [app/THIRD_PARTY_NOTICES.md](app/THIRD_PARTY_NOTICES.md).
- The logo is this project's own. It is drawn by hand in [docs/logo.svg](docs/logo.svg).

[AGPL-3.0-or-later](LICENSE), like dcord. The toolkit's files keep their GPL-3.0-or-later headers.
