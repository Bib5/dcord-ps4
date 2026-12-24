#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Takes the builder's own folders out of a program, in place and without moving a byte.

Libraries built on this computer keep the whole path of their source files in their error messages,
with the name of whoever built them. Usage: scrub.py <program>
"""
import re
import sys

path = sys.argv[1]
with open(path, "rb") as f:
    data = f.read()
clean, count = re.subn(rb"(?<=\0)(?:/Users/|/home/|/private/|/var/folders/|/tmp/)[\x21-\x7e][\x20-\x7e]*/(?=[^/\0]*\0)", lambda m: b"/" * len(m.group()), data)
if count:
    assert len(clean) == len(data)
    with open(path, "wb") as f:
        f.write(clean)
    print(f"{path}: {count} paths taken out")
