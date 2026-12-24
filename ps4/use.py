#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""What Dcord used on the PS4, from its own logs: they have a line for each minute.

Usage: ps4/use.py [folder] [folder of an older version]
A folder has saved copies of ps4-discord-app.txt and ps4-discord-background.txt; without one, or with
"console" in its place, they are read from the PS4 (PS4_HOST).

For each situation: how many minutes of it there are, and the middle one of them. "ms a picture" is the
processor time over the pictures shown, so two versions can be compared though they were not used the same.
"""
import re
import statistics
import sys
from pathlib import Path

APP = re.compile(r"use: ([\d.]+)% of one core \(main thread ([\d.]+)%\), (\d+) wake-ups/s, memory at most (\d+) MB; (\d+) frames, call (\w+), stream (\w+)")
BACKGROUND = re.compile(r"use: ([\d.]+)% of one core, (\d+) wake-ups/s(?:, of them ours (?:([\d.]+)% and (\d+)|not known))?[,;] memory at most (\d+) MB, of it ours ([\d.]+) now, ([\d.]+) at most, \d+ refused; ([^,]+), call (\w+)")


def lines(folder, name):
    if folder == "console":
        import run
        return run.read("/data/" + name) or []
    path = Path(folder) / name
    return path.read_text(errors="replace").splitlines() if path.exists() else []


def minutes(folder):
    """{situation: [(percent, wake-ups, memory, ms a picture or None)]}, in the order of the table."""
    found = {}
    for line in lines(folder, "ps4-discord-app.txt"):
        if m := APP.search(line):
            percent, wakes, memory, frames = float(m[1]), int(m[3]), int(m[4]), int(m[5])
            what = "stream" if m[7] != "no" else "call, " + ("moving" if frames > 300 else "at rest") if m[6] == "yes" else "moving" if frames > 300 else "at rest"
            found.setdefault("app: " + what, []).append((percent, wakes, memory, percent * 600 / frames if frames > 300 else None))
    for line in lines(folder, "ps4-discord-background.txt"):
        if m := BACKGROUND.search(line):
            where = m[8] if m[8] in ("in the app", "nothing on screen") else "in a game"
            what = f"{where}, {'call' if m[9] == 'yes' else 'no call'}"
            found.setdefault("background: " + what, []).append((float(m[1]), int(m[2]), float(m[7]), None))
            if m[3]:
                found.setdefault("  of it ours: " + what, []).append((float(m[3]), int(m[4]), float(m[7]), None))
    return dict(sorted(found.items(), key=lambda e: (not e[0].startswith("app"), e[0].split(": ")[1], not e[0].startswith("b"))))


def middle(rows, column):
    values = [r[column] for r in rows if r[column] is not None]
    return statistics.median(values) if values else None


if __name__ == "__main__":
    now, before = minutes(sys.argv[1] if len(sys.argv) > 1 else "console"), minutes(sys.argv[2]) if len(sys.argv) > 2 else {}
    if not now:
        sys.exit("no minute has been logged there yet")
    print(f"{'':38}{'minutes':>8}{'% of a core':>13}{'wake-ups/s':>12}{'MB at most':>12}{'ms a picture':>14}")
    for what in list(now) + [w for w in before if w not in now]:
        for name, rows in ((what, now.get(what)), ("    before", before.get(what))):
            if rows:
                per = middle(rows, 3)
                print(f"{name:38}{len(rows):8}{middle(rows, 0):13.2f}{middle(rows, 1):12.0f}{max(r[2] for r in rows):12.0f}{'' if per is None else f'{per:.1f}':>14}")
            elif name == what:
                print(f"{name:38}{'none':>8}")
