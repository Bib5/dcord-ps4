#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The logs on the PS4, without the account's name: app, background program, game plugin, measurement.

Usage: ps4/logs.py [lines]    the last lines of each (default 40; 0 = all)
"""
import re
import sys

import run

LOGS = {
    "app": "/data/ps4-discord-app.txt",
    "app, the run before": "/data/ps4-discord-app-before.txt",
    "app, as a part of BetterOrbita": "/data/ps4-discord-inside-app.txt",
    "app (test)": "/data/ps4-discord-test-app.txt",
    "background program (test)": "/data/ps4-discord-test-background.txt",
    "game plugin (test)": "/data/ps4-discord-test-inject-prx.txt",
    "background program": "/data/ps4-discord-background.txt",
    "background program, the run before": "/data/ps4-discord-background-before.txt",
    "game plugin": "/data/ps4-discord-inject-prx.txt",
    "microphone in the game": "/data/ps4-discord-mic.txt",
    "crashed games": "/data/ps4-discord-crashed.txt",
    "measurement": "/data/ps4-discord-bench.txt",
    "what Share logs sent last": "/data/ps4-discord-report.txt",
}


def clean(line):
    return re.sub(r"READY as .*", "READY as …", line)


if __name__ == "__main__":
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 40
    for name, path in LOGS.items():
        lines = run.read(path)
        print(f"== {name} ({path})" + ("" if lines else ": nothing"))
        for line in (lines or [])[-count:]:
            print("  " + clean(line))
