#!/usr/bin/env python3
"""Copies the newest package to the PS4, into /data/pkg. Install it with Package Installer.

The second app (make pkg TEST=1, title DCPS00002) goes beside the first one, not over it.

Usage: ps4/ui/push.py [test] [measure] [capture]
  test:    the second app (DCPS00002) instead of the first one
  measure: at its next start the app times all the screens (a few seconds)
  capture: with test, at its next start the app loads the console's capture libraries, one after
           another. One of them can end the app; ask again, and it goes on after that one
"""
import ftplib
import io
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "ps4"))
import run

test = "test" in sys.argv[1:]
title = "DCPS00002" if test else "DCPS00001"
found = list((ROOT / "build").glob(f"pkg-*/*{title}*.pkg"))
if not found:
    sys.exit(f"no package of {title} in build/: make pkg{' TEST=1' if test else ''}")
package = max(found, key=lambda p: p.stat().st_mtime)
TARGET = "/data/pkg/dcord-ps4" + ("-test.pkg" if test else ".pkg")
f = run.ftp()
f.voidcmd("TYPE I")
with package.open("rb") as data:
    f.storbinary("STOR " + TARGET, data, 1 << 16)
same = f.size(TARGET) == package.stat().st_size
if "measure" in sys.argv[1:]:
    try:
        f.mkd("/data/ps4-discord-ui/film")
    except ftplib.error_perm:
        pass  # it exists
    for film in sorted((ROOT / "build/ui-mac/probe").glob("*.*")):  # the decoder check
        if film.suffix in (".h264", ".txt"):
            f.storbinary(f"STOR /data/ps4-discord-ui/film/{film.name}", io.BytesIO(film.read_bytes()))
    f.storbinary("STOR /data/ps4-discord-ui/bench", io.BytesIO(b"1"))
if test and "capture" in sys.argv[1:]:
    f.storbinary("STOR /data/ps4-discord-ui/capture", io.BytesIO(b"1"))
f.close()
print(package.relative_to(ROOT), "->", TARGET, "ok" if same else "DIFFERENT SIZE")
sys.exit(0 if same else 1)
