#!/usr/bin/env python3
"""Copies the interface's fonts and pictures to the PS4, in /data/ps4-discord-ui/assets."""
import ftplib
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "ps4"))
import run

TARGET = "/data/ps4-discord-ui"
f = run.ftp()
f.voidcmd("TYPE I")
for d in ("", "/assets", "/assets/fonts", "/assets/art"):
    try:
        f.mkd(TARGET + d)
    except ftplib.error_perm:
        pass  # it exists already
count = 0
for path in sorted((ROOT / "app/assets").glob("*/*")):
    if path.parent.name not in ("fonts", "art") or path.suffix in (".txt", ".md"):
        continue
    remote = f"{TARGET}/assets/{path.parent.name}/{path.name}"
    try:
        same = f.size(remote) == path.stat().st_size
    except ftplib.Error:
        same = False
    if not same:
        with path.open("rb") as data:
            f.storbinary("STOR " + remote, data)
        count += 1
f.close()
print(f"copied {count} files to {TARGET}/assets")
