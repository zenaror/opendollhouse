#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Validate and reconstruct a portable session's published log segments."""

import argparse
import re
import sys
from pathlib import Path


HEADER = re.compile(rb"\[session-history\] schema=1 from=(\d+) through=(\d+) final=([01])\n")
FOOTER = re.compile(rb"\[session-history\] end gap_bytes=(\d+) contended_bytes=(\d+) hash=([a-f0-9]{8})\n")
DATA = re.compile(rb"data (\d+)\n")
GAP = re.compile(rb"gap (\d+) (\d+)\n")


def read_segment(path, cursor):
    with path.open("rb") as segment:
        header = HEADER.fullmatch(segment.readline(256))
        if not header:
            raise ValueError(f"{path.name}: invalid header")
        start, through, final = map(int, header.groups())
        if start != cursor or through < cursor:
            raise ValueError(f"{path.name}: expected byte {cursor}, found range {start}–{through}")
        output = bytearray()
        gaps = 0
        checksum = 2166136261
        while True:
            line = segment.readline(256)
            if entry := DATA.fullmatch(line):
                count = int(entry[1])
                if not 0 < count <= min(8192, through - cursor):
                    raise ValueError(f"{path.name}: invalid data length {count}")
                data = segment.read(count)
                if len(data) != count or segment.read(1) != b"\n":
                    raise ValueError(f"{path.name}: incomplete data record")
                for byte in data:
                    checksum = ((checksum ^ byte) * 16777619) & 0xFFFFFFFF
                output.extend(data)
                cursor += count
            elif entry := GAP.fullmatch(line):
                begin, end = map(int, entry.groups())
                if begin != cursor or not begin < end <= through:
                    raise ValueError(f"{path.name}: invalid missing range")
                output.extend(f"\n[session-history] missing bytes [{begin},{end})\n".encode())
                gaps += end - begin
                cursor = end
            elif footer := FOOTER.fullmatch(line):
                if (cursor != through or gaps != int(footer[1])
                        or checksum != int(footer[3], 16) or segment.read(1)):
                    raise ValueError(f"{path.name}: incorrect length, gap count or checksum")
                return output, cursor, final, gaps, int(footer[2])
            else:
                raise ValueError(f"{path.name}: incomplete or invalid record")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("session", type=Path, help="the session-… directory inside opendollhouse-log-history")
    args = parser.parse_args()
    try:
        paths = sorted(args.session.glob("*.txt"))
        if not paths:
            raise ValueError("no published segments found")
        cursor = final = gap_bytes = contended = 0
        for index, path in enumerate(paths, 1):
            if final or path.name != f"{index:020}.txt":
                raise ValueError(f"{path.name}: unexpected segment sequence")
            output, cursor, final, gaps, contended = read_segment(path, cursor)
            gap_bytes += gaps
            sys.stdout.buffer.write(output)
        status = "completed" if final else "through last published checkpoint"
        print(f"{status}, {cursor} observed bytes, {gap_bytes} missing, {contended} contended", file=sys.stderr)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
