#!/usr/bin/env python3
"""Refuses a program that needs a library which the console does not load by itself for a game.

Its absence does not show when building: the first call stops the app on the PS4
(PRX_NOT_RESOLVED_FUNCTION). Usage: check_libs.py <llvm-readelf> <app.elf>
"""
import re
import subprocess
import sys

# Seen loaded in klog, on firmware 14.02.
LOADED = {
    "libkernel", "libSceVideoOut", "libScePad", "libSceUserService", "libSceSystemService",
    "libSceNet", "libSceNetCtl", "libSceAudioOut", "libSceAudioIn", "libSceCommonDialog",
}

out = subprocess.run([sys.argv[1], "-d", sys.argv[2]], capture_output=True, text=True, check=True).stdout
needed = set(re.findall(r"NEEDED.*\[(\w+)\.so\]", out))
if not needed:
    sys.exit("cannot find the libraries it needs")
missing = needed - LOADED
if missing:
    sys.exit("the console does not load by itself:" + ", ".join(sorted(missing)))
print("libraries ok:", ", ".join(sorted(needed)))
