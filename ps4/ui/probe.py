#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The films for the decoder check (video_probe.hpp): python3 probe.py folder. Needs ffmpeg with libx264."""
import pathlib
import subprocess
import sys

out = pathlib.Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
# Like Discord's streams: no B pictures, one key picture and then only differences.
# 1440 and 2160: to find out whether the console's decoder takes them.
for name, size, rate, frames in (("720", "1280x720", 30, 45), ("1080", "1920x1080", 60, 45), ("window", "1082x676", 30, 45), ("1440", "2560x1440", 30, 20), ("2160", "3840x2160", 30, 12)):
    movie = out / f"{name}.h264"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", f"testsrc2=size={size}:rate={rate}", "-frames:v", str(frames), "-pix_fmt", "yuv420p",
                    "-c:v", "libx264", "-profile:v", "high", "-crf", "30", "-x264-params", "aud=1:bframes=0:keyint=300:repeat-headers=1", "-f", "h264", str(movie)], check=True)
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(movie), "-pix_fmt", "nv12", "-f", "rawvideo", "-"], check=True, capture_output=True).stdout
    (out / f"{name}.nv12").write_bytes(raw)
