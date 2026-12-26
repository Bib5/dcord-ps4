#!/usr/bin/env python3
"""Listens to the console's log until one start of the app appears and ends, then saves it.

Usage: ps4/ui/klog.py <file> [minutes to wait] [seconds after the start, 45]. Only one connection: the klog server cannot take more.
"""
import pathlib
import re
import socket
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "ps4"))
import run

end = time.time() + 60 * float(sys.argv[2] if len(sys.argv) > 2 else 10)
after = float(sys.argv[3]) if len(sys.argv) > 3 else 45
data, started = b"", None
with socket.create_connection((run.HOST, 3232), 3) as s:
    s.settimeout(1)
    while time.time() < end:
        try:
            part = s.recv(65536)
            if not part:
                break
            data += part
            pathlib.Path(sys.argv[1]).write_bytes(data)  # as it comes, for whoever reads along
        except socket.timeout:
            pass
        if started is None and b"[ps4-discord] START app" in data:
            started = time.time()
            end = min(end, started + after)
text = data.decode("utf8", "replace")
pathlib.Path(sys.argv[1]).write_text(text)
lines = text.splitlines()
print(len(lines), "lines,", "the app started" if started else "the app did not start")
for i, line in enumerate(lines):
    if re.search(r"ps4-discord|fatal signal|# (exception|signal|proc name|rip|Required|Module Path)|App Crash", line):
        print(line[:170])
