#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Append a file to a bootargs.txt as scatter.c data pages (no parity pages)."""

from pathlib import Path
import struct
import sys
import zlib

PAGE = 4096
HEADER = 32
DATA = PAGE - HEADER


def data_page(set_id, index, count, data):
    head = b"PS4SCAT1" + struct.pack("<4I", set_id, index, count, len(data))
    crc = zlib.crc32(data, zlib.crc32(head))
    return (head + struct.pack("<2I", crc, 0) + data).ljust(PAGE, b"\0")


def main():
    if len(sys.argv) != 4:
        raise SystemExit("usage: mkscatter.py <command line> <archive> <bootargs.txt>")
    archive = Path(sys.argv[2]).read_bytes()
    set_id = zlib.crc32(archive)
    # The first line is the command line; ps4sim skips the whole first page.
    head = f"{sys.argv[1]} scatter=0x{set_id:08x}\n".encode("ascii")
    if not archive or len(head) > PAGE:
        raise SystemExit("mkscatter.py: empty archive or command line too long")
    count = (len(archive) + DATA - 1) // DATA
    pages = [data_page(set_id, i, count, archive[i * DATA:(i + 1) * DATA]) for i in range(count)]
    Path(sys.argv[3]).write_bytes(head.ljust(PAGE, b"\0") + b"".join(pages))


if __name__ == "__main__":
    main()
