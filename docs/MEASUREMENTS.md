# Measurements

Three versions are compared:

- **First**: the port before any optimisation (23 Dec 2026).
- **Before**: the package of 24 Dec 2026, 00:45, the last one that ran on the console.
- **Now**: this version. It has run on the console since 25 Dec 2026, but its numbers here come from a Mac.

## Start

`make start` runs the real app and background program after a "restart of the console". A small library
(`ps4/tests/slow_disc.c`) slows the files of the package to the speed of the console's disc.
The PayLoader's and Discord's own times are the ones measured on the console.

| Time from the app's start, in ms | Before | Now | Change |
|---|---|---|---|
| The first screen | 2,130 | 104 | −95% |
| Home with your account on it | 4,734 | 104 | −98% |
| The background program is sent | 2,478 | 263 | −89% |
| The account is up to date | 4,734 | 2,541 | −46% |

The first screen now shows the account as it was the last time, with a "Connecting…" note, until Discord answers.
Of the 2,541 ms until the account is up to date, 2,200 are not ours: GoldHEN's PayLoader needs about
1,150 ms to start the program, and Discord about 1,050 ms to connect and send the account.

How close this is to the console, for the version of which both are known:

| ms after the app's code starts | Simulated | On the PS4 |
|---|---|---|
| First screen | 2,130 | 2,738 |
| Background program sent | 2,478 | 2,735 |
| Account up to date | 4,734 | 5,377 |

The simulation is 9 to 22% too fast, because the Mac's processor is faster. The console also needs about 0.75 s to load the
program before our code starts, in every version.

What changed: two threads no longer read the disc at the same time, the background program is compressed (5.8 to 2.5 MB),
each font is read when one of its letters appears, the sounds wait for the program, and only the root certificate that a
connection needs is parsed.

## Use

`make usage` runs the real app and background program against a simulated Discord: 12 servers of 60 channels, a message every
two seconds, two people who talk, a 720p stream. Millions of processor instructions a second, both programs together:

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

Wake-ups a second on Home: 1,453, then 352, now 93. Memory of the app on Home: 105 MB, then 45 MB, now 29 MB. Of that, 17 MB are two
full-screen pictures. The package: 47.8 MB, then 34.3 MB, now 29.0 MB: 2.9 MB more are fonts for decorated names.

Animations are off until you turn them on in Settings, Appearance. They cost the most in an open chat, where each new message
slides in, and in the voice room, where the rings around the people who talk open and close.

"First" was measured with a plain tone in the calls, the others with a recorded voice.
The numbers of "Now", with and without animations, are each from one run.

### An account like a real one

The account above is small and has no pictures, so it hides what costs the most. `LARGE=1 MOTION=1 build/ui-mac/usage 3` has 27
servers with banners, 129 conversations, pictures in the chats, and animations on. With `ALL_MOVES=1` the stream changes everywhere
in each picture, as a game does. These are two versions of 24 Dec 2026 that never ran on a console, of 14:35 and of 16:19. Millions
of instructions a second and memory, both programs together:

| | 14:35 | 16:19 | Change | Memory at 14:35 | Memory at 16:19 | Change |
|---|---|---|---|---|---|---|
| Home, nothing happens | 5.2 | 5.4 | +3% | 53 MB | 41 MB | −22% |
| Home, moving around all the time | 26.2 | 25.4 | −3% | 53 MB | 42 MB | −22% |
| The servers, scrolling all the time | 2,201.8 | 677.5 | −69% | 134 MB | 68 MB | −49% |
| A chat is open | 88.8 | 44.1 | −50% | 136 MB | 68 MB | −50% |
| A chat, scrolling all the time | 931.0 | 434.6 | −53% | 141 MB | 68 MB | −52% |
| In a call, voice room | 58.7 | 59.9 | +2% | 142 MB | 68 MB | −52% |
| In a call, a stream of a desktop: 28% of it moves | 351.0 | 138.2 | −61% | 160 MB | 67 MB | −58% |
| In a call, a stream of a game: all of it moves | 351.5 | 164.2 | −53% | 157 MB | 68 MB | −57% |
| In a game, in a call, people talk | 55.7 | 55.6 | 0% | 158 MB | 66 MB | −58% |
| In a game, no call | 1.1 | 1.1 | 0% | 159 MB | 66 MB | −58% |

The numbers are the middle ones of five runs (of two for 14:35); those with a stream or a game are from one run. One run differs
from the next by up to 10%.
Large blocks of memory go back to the system at once in this measurement, as with the console's own malloc; macOS would keep them.

What changed:

- A picture is cut and made small once, to the size of its card, and then only copied.
- The interface is drawn straight into the screen's memory, only where something changed. There is no picture in between.
- A film alone on the screen, of up to 720p, leaves for the television in 1280 × 720, and the console enlarges it. PS4 games do this
  too: Journey Collector's Edition (CUSA02172) has [such a screen](https://github.com/shadps4-emu/shadPS4/issues/1333).
  It works on the console (25 Dec 2026). If a stream does not fill the television, turn off **Settings → Appearance → Streams enlarged by the PS4**.
- The background program forgets the app's pictures when a game starts: up to 4 MB.
- After a minute of silence the sound port is closed. On the console it woke the app 187 times a second, also with nothing to play.

### The same account, while things happen

A real account in 27 servers is never quiet: somebody writes, joins a voice channel, comes online. `BUSY=1` adds a message and a
change in a voice channel every second, and a friend's status every two. That showed the largest cost of all, which the quiet
account above hides: for each of these changes the app read the whole account again. "Before" is the version of 16:19, measured in
the same way. `LARGE=1 BUSY=1 MOTION=1 build/ui-mac/usage 8`, the middle of three runs; the stream of a game is from one run:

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

What changed:

- **The account.** The background program now tells the app what changed. The whole account is read at the start, after a gap, and
  every ten minutes. `changes_test` sends 6,000 random changes and compares the result with a whole reading.
- **Lists that scroll** are kept as they were drawn, and only moved. What comes into sight is drawn.
- **Corners, circles, outlines and shadows** come from small tables that are worked out once for each size, as letters were already.
- **The screen has two pictures in turn.** What is put together for one is kept for the other.
- **Streams.** A sum made while a picture is copied tells which squares of it changed. Before, whole pictures were compared.
- **The voice codec.** Opus runs in its mode with the least delay, which needs a third less work, and voices that come in mono are
  decoded once. `codec_test` compares the noise it adds with what the voice itself hides: 17.7 dB below that, before 13.1 dB.
- **Waiting.** One sleep reaches up to the next picture, in place of six or seven short ones.
- **Pictures** that nobody saw for a minute are let go. The background program still has them, small.

While a list scrolls, up to 10 MB more have it ready drawn. They go back ten seconds after it stops.

#### On the console's kind of processor

The Mac has an ARM processor, the console an x86 one. This is the drawing alone, compiled with the console's options and run on the
Mac through Rosetta: one frame, on one thread, while the list scrolls (`build/ui-x86/scroll <list> 2`):

| | Before | Now | Change | Time before | Time now |
|---|---|---|---|---|---|
| The servers | 20.2 M | 6.4 M | −68% | 1.41 ms | 0.57 ms |
| Friends | 23.5 M | 6.1 M | −74% | 1.50 ms | 0.55 ms |
| Direct messages | 15.7 M | 5.7 M | −64% | 1.01 ms | 0.50 ms |
| A chat | 16.0 M | 7.2 M | −55% | 0.95 ms | 0.56 ms |
| A server's channels | 6.5 M | 4.3 M | −33% | 0.35 ms | 0.27 ms |
| Emoji | 30.0 M | 9.1 M | −70% | 1.60 ms | 0.64 ms |
| Home, from card to card | 14.4 M | 5.9 M | −59% | 0.82 ms | 0.38 ms |
| People who talk in turns | 11.6 M | 2.2 M | −81% | 0.69 ms | 0.14 ms |

`scroll <list> check` draws each frame a second time, from nothing, and compares: at most 5 of 255 apart, at edges that lie between
two pixels. This check also found a mistake in the version of 16:19: under the outline that glides, a piece from another part of the
picture could show.

### What cannot drop much further

- **Calls.** Opus needs 15 million instructions a second to encode your voice and 13 to decode each person, on the Mac; with the
  console's instructions 26 and 23. That is measured on the codec alone. In a game, in a call, it is 36 of the 50 million. Less work
  would mean worse sound.
- **Streams.** Every picture is coloured on the CPU: 0.9 million pixels at 720p, 30 times a second, 2.3 instructions each. Without
  the console's help it is also scaled to 1080p: 2 million pixels, 3.9 instructions each.
- **The connection.** The PayLoader's and Discord's 2.2 seconds at the start.

## Accounts in many servers

`build/ui-mac/big_account_test`, the peak memory of the background program while the account loads:

| Account | Before | Now |
|---|---|---|
| 60 servers, a 6 MB answer from Discord | 65 MB, 530 ms | 13.5 MB, 65 ms |
| 180 servers, 27 MB | 306 MB, 2.9 s | 55 MB, 360 ms |

On the console the program never held more than about 40 MB, and such an account never got past "Logging in". With the
old memory use it could not. With the new one an account in 27 servers with 129 conversations loads on the console (24 Dec 2026).

## When a game starts

For "Playing …" the background program looks for the game in Discord's public list of 26,000 games, while the game loads.
Over the real network, on a Mac, the same in each of three runs:

| Game | Before | Now |
|---|---|---|
| Not in the list, so all of it is read | 1,712 M instructions | 588 M |
| Grand Theft Auto V | 791 M | 257 M |
| Super Meat Boy Forever | 409 M | 139 M |
| Size of the whole list on the network | 13.5 MB | 2.3 MB |

Only the few games whose text has the longest word of the name are parsed, and the list comes compressed. The answers are
the same for 285 names tried. This cost is not in the table above, because the simulated Discord has no such list.

## Buttons

From a button until the television shows the answer, while an animation is running: 24 ms if each picture is drawn right
after the last one, 17 ms as it is now. The next picture is drawn as late as it can still make its refresh, so it starts
from the latest buttons. (`build/ui-mac/app_main_test`)

Log out while Discord does not answer: 15 s before, 0.5 s now. (`build/ui-mac/goodbye_test`)

## On the console

The version of 24 Dec 2026, 00:45, with a small account. In percent of one processor core, app and background program together:

| Situation | Use |
|---|---|
| In a call, Dcord on screen | 5.5% |
| In a call, Dcord in the background | 4.7% |
| Watching a 1106 × 718 stream at 30 pictures a second | 33.7% |
| In a game, in a call | 2.5 to 3.5% |
| App closed, no call | 0.5% |

The version of 24 Dec 2026, 13:31, for 38 minutes with an account in 27 servers and animations on. The app alone, minute by minute:

| Situation | Use | Memory, at most |
|---|---|---|
| Nothing pressed, no call | 1.3 to 3.5% | 100 MB |
| Servers, chats, settings | 5.5 to 37% | 114 MB |
| In a call, moving around | 7 to 37% | 114 MB |
| Watching a stream for most of the minute | 46 and 65% | 247 MB |

The background program took 0.7 to 1.8% with no call and 3.2 to 6.4% in one, in the app or in a game. These are the numbers that
the changes under "An account like a real one" are for. How much they save on the console is not measured yet.

Every minute the app and the background program write a `use:` line in their logs. `PS4_HOST=<address> python3 ps4/use.py` makes a
table of them, and `python3 ps4/use.py <folder> <folder of an older version>` compares two saved copies. The processor time for each
picture shown does not depend on how much you moved around: 12.0 ms in the version of 13:31, and 9.1 ms in a call. The background
program lives in one of the console's own processes, so its line also says how much of the use is ours.

`ps4/ui/push.py measure` makes the app time all its screens at the next start. Please send these numbers if you try it on another
console.
