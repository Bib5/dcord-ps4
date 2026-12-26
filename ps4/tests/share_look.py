#!/usr/bin/env python3
"""The pictures that went to Discord against those the plugin gave (ps4/tests/share.c): decoded with ffmpeg and
compared one by one, each with the nearest of the plugin's, since a picture may be skipped.

Usage: share_look.py <folder> <width> <height>
"""
import pathlib
import subprocess
import sys

folder, w, h = pathlib.Path(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
size = w * h * 3 // 2
sent = subprocess.run(["ffmpeg", "-v", "error", "-i", str(folder / "game.h264"), "-pix_fmt", "nv12", "-f", "rawvideo", "-"], capture_output=True, check=True)
if sent.stderr:
    sys.exit("ffmpeg complains: " + sent.stderr.decode()[:300])
got, given = sent.stdout, (folder / "game.nv12").read_bytes()
count, all_given = len(got) // size, len(given) // size


def off(a, b):  # the mean difference of every 97th byte: enough to tell pictures apart, and quick
    x, y = got[a * size : (a + 1) * size : 97], given[b * size : (b + 1) * size : 97]
    return sum(abs(p - q) for p, q in zip(x, y)) / len(x)


at, worst, skipped = 0, 0.0, 0
for i in range(count):
    near = min(range(at, min(at + 6, all_given)), key=lambda b: off(i, b))
    skipped += near - at
    at, worst = near + 1, max(worst, off(i, near))
print(f"{count} pictures decoded, {all_given} given, {skipped} skipped; off by {worst:.2f} of 255 at worst")
if count < 40 or skipped > 4 or worst > 6:
    sys.exit("not the same pictures")
