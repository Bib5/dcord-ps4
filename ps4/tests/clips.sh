#!/usr/bin/env bash
# The files for clip_test: clips.sh folder. Needs ffmpeg with libx264, libx265, libvpx and libopus.
set -euo pipefail
mkdir -p "$1" && cd -- "$1"
f() { ffmpeg -v error -y "$@"; }
V=(-f lavfi -i "testsrc2=size=320x180:rate=30:duration=3")
# Not a tone: only at one delay does it sound like itself.
A=(-f lavfi -i "aevalsrc='0.4*sin(2*PI*(300+500*t)*t)|0.4*sin(2*PI*(300+500*t)*t)':s=44100:d=3")
X=(-c:v libx264 -pix_fmt yuv420p -g 30 -bf 3 -x264-params "b-pyramid=normal:scenecut=0")
f "${V[@]}" "${A[@]}" "${X[@]}" -c:a aac -b:a 160k end.mp4
f -i end.mp4 -c copy -movflags +faststart start.mp4
f -i end.mp4 -c copy -movflags frag_keyframe+empty_moov+default_base_moof parts.mp4
f -i end.mp4 -map 0:v -c copy silent.mp4
f -i end.mp4 -c:v copy -c:a libopus -ar 48000 opus.mp4
f -display_rotation:v:0 270 -i end.mp4 -c:v copy -c:a aac -ac 1 -ar 22050 phone.mov
f "${V[@]}" -c:v libx265 -tag:v hvc1 -x265-params log-level=error hevc.mp4
f "${V[@]}" -c:v libvpx-vp9 -deadline realtime -cpu-used 8 vp9.mp4
f -i vp9.mp4 -c copy vp9.webm
f -i end.mp4 -pix_fmt nv12 -f rawvideo pictures.nv12
f -i end.mp4 -vn -ac 1 -ar 48000 -f f32le sound.f32
f -i phone.mov -vn -ac 1 -ar 48000 -f f32le mono.f32
touch ready
