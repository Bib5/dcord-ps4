#!/usr/bin/env python3
"""Refuses a program that needs a library which the console does not load by itself for a game, or that
goes without ps4/ui/once.cpp or ps4/ui/realloc.c, which say why.

Neither shows when building: the first call stops the app on the PS4 (PRX_NOT_RESOLVED_FUNCTION), and the
other two do so now and then. Usage: check_libs.py <llvm-readelf> <app.elf>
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
with open(sys.argv[2], "rb") as program:
    if b"detected recursive initialization" in program.read():
        sys.exit("OpenOrbis' __cxa_guard_acquire is in it: link ps4/ui/once.cpp")
names = subprocess.run([sys.argv[1], "-sW", sys.argv[2]], capture_output=True, text=True, check=True).stdout
if "malloc_knows_threads" not in names:
    sys.exit("malloc does not lock between threads: link ps4/ui/once.cpp")
if "__wrap_realloc" not in names:
    sys.exit("OpenOrbis' realloc is in it: link ps4/ui/realloc.c with --wrap=realloc")
print("libraries ok:", ", ".join(sorted(needed)))
