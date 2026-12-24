#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The files for stream_view_test: python3 streams.py folder. Needs ffmpeg with libx264."""
import json
import pathlib
import re
import subprocess
import sys

out = pathlib.Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-v", "error", "-y", *map(str, args)], check=True)


def movie(name, size, frames, *args, x264="aud=1:bframes=0"):
    ffmpeg("-f", "lavfi", "-i", f"testsrc2=size={size}:rate=30", "-frames:v", frames, "-c:v", "libx264", *args, "-x264-params", x264, "-f", "h264", out / name)


movie("small.h264", "638x358", 60, "-pix_fmt", "yuv420p", x264="aud=1:bframes=0:keyint=30:repeat-headers=1")
ffmpeg("-i", out / "small.h264", "-pix_fmt", "nv12", "-f", "rawvideo", out / "small.nv12")
# The half-resolution colours are repeated (neighbor), as we do; otherwise the comparison would measure the filter.
ffmpeg("-i", out / "small.h264", "-sws_flags", "neighbor+accurate_rnd+full_chroma_int", "-vf", "scale=in_color_matrix=bt601:in_range=tv", "-pix_fmt", "rgb24", "-f", "rawvideo", out / "small.rgb")

vui = lambda matrix, full: ["-vf", f"scale=out_color_matrix={matrix}:out_range={'pc' if full else 'tv'}", "-colorspace", {"bt601": "smpte170m", "bt709": "bt709"}[matrix], "-color_range", "pc" if full else "tv"]
movie("a.h264", "1920x1080", 1, "-profile:v", "high", "-pix_fmt", "yuv420p")
movie("b.h264", "1280x720", 1, "-profile:v", "baseline", "-pix_fmt", "yuv420p", *vui("bt709", False))
movie("c.h264", "1366x768", 1, "-pix_fmt", "yuv420p", *vui("bt601", False))
movie("d.h264", "1082x676", 1, "-pix_fmt", "yuv420p", *vui("bt709", True))
movie("e.h264", "318x202", 1, "-profile:v", "main", "-pix_fmt", "yuv420p")
movie("f.h264", "2560x1440", 1, "-pix_fmt", "yuv420p", "-preset", "veryslow")
movie("g.h264", "1920x1080", 1, "-pix_fmt", "yuv420p", x264="aud=1:bframes=0:tff=1")
movie("h.h264", "1280x720", 1, "-pix_fmt", "yuv422p")
movie("i.h264", "1280x720", 1, "-pix_fmt", "yuv420p10le")
movie("j.h264", "854x480", 1, "-pix_fmt", "yuv420p", x264="aud=1:bframes=0:cqm=jvt:ref=5")

lines = []
for path in sorted(out.glob("?.h264")):
    s = json.loads(subprocess.run(["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(path)], check=True, capture_output=True, text=True).stdout)["streams"][0]
    space = s.get("color_space", "unknown")
    bt601 = space in ("smpte170m", "bt470bg") or (space == "unknown" and s["height"] < 720)
    header = subprocess.run(["ffmpeg", "-i", str(path), "-c", "copy", "-bsf:v", "trace_headers", "-f", "null", "-"], check=True, capture_output=True, text=True).stderr
    refs = re.search(r"max_num_ref_frames\s+[01]+ = (\d+)", header).group(1)
    lines.append(f"{path.name} {s['width']} {s['height']} {refs} {int(bt601)} {int(s.get('color_range') == 'pc')} {int(s['pix_fmt'] in ('yuv420p', 'yuvj420p'))}")
(out / "sps.txt").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
