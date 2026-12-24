#!/usr/bin/env python3
"""Sends an ELF to GoldHEN's PayLoader and prints the result file, read over FTP.

Usage: ps4/run.py <program.elf> </data/ps4-discord-*.txt> [seconds]
The console's address: the environment variable PS4_HOST, as in PS4_HOST=192.168.1.50 ps4/run.py ...
"""
import ftplib
import os
import socket
import sys
import time

HOST = os.environ.get("PS4_HOST")
if not HOST:
    sys.exit("Set PS4_HOST to the console's address (Settings, System, System Information).")


def ftp():
    f = ftplib.FTP()
    f.connect(HOST, 2121, 5)
    f.login()
    return f


def read(path):
    lines = []
    f = ftp()
    try:
        f.retrlines("RETR " + path, lines.append)
    except ftplib.error_perm:
        return None
    finally:
        f.close()
    return lines


def remove(path):
    f = ftp()
    try:
        f.delete(path)
    except ftplib.error_perm:
        pass
    finally:
        f.close()


def send(elf):
    with open(elf, "rb") as f:
        data = f.read()
    with socket.create_connection((HOST, 9090), 5) as s:
        s.settimeout(15)
        s.sendall(data)
        s.shutdown(socket.SHUT_WR)
    print(f"sent {len(data)} bytes to {HOST}:9090")


def main():
    elf, result = sys.argv[1], sys.argv[2]
    wait = int(sys.argv[3]) if len(sys.argv) > 3 else 60
    if not result.startswith("/data/ps4-discord-"):
        sys.exit("the result must be /data/ps4-discord-*")
    remove(result)  # an old result would look like a new one
    send(elf)
    lines, end = None, time.time() + wait
    while time.time() < end:
        time.sleep(2)
        lines = read(result)
        if lines and lines[-1].startswith("END "):
            break
    print("\n".join(lines) if lines else "no result")
    sys.exit(0 if lines and lines[-1] == "END failed=0" else 1)


if __name__ == "__main__":
    main()
