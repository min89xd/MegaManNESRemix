#!/usr/bin/env python3
"""Measure the jukebox's songs: write their lengths into src/mm6_jukebox_songs.h.

usage: lengths.py LOG...    the stderr of headless runs with MM6_JUKE_SCAN=1 2 3 4 5 6 9 10 (one game a run, --frames 620)

Prints the songs without a length and the loops whose notes do not come again (under 90 of 100 alike): look at those by
hand. A song's line `{game, 0xID, intro, loop, "NAME"},` must be in the header already; names and order are kept."""
import os
import re
import sys

header = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../src/mm6_jukebox_songs.h")
found = {}
for path in sys.argv[1:]:
    for line in open(path, errors="replace"):
        m = re.match(r"\[juke-scan\] (\d+) ([0-9A-F]+) (\d) (\d+) (\d+) (-?\d+) (.*)", line)
        if m:
            ok, same = int(m[3]), int(m[6])
            if ok:
                found[int(m[1]), int(m[2], 16)] = int(m[4]), int(m[5])
            if not ok or 0 <= same < 90:
                print("check", line.strip())
out, missing = [], 0
for line in open(header):
    m = re.match(r'\{(\d+), 0x([0-9A-F]+), \d+, \d+, (".*")\},', line)
    if m:
        key = int(m[1]), int(m[2], 16)
        if key in found:
            line = "{%d, 0x%02X, %d, %d, %s},\n" % (*key, *found[key], m[3])
        else:
            missing += 1
            print("no length:", line.strip())
    out.append(line)
with open(header, "w") as f:
    f.writelines(out)
print(len(found), "lengths,", missing, "songs without")
