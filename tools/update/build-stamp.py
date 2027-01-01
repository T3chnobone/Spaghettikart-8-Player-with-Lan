#!/usr/bin/env python3
"""Print a Spaghettify.exe's link time (UTC) as "YYYY-MM-DD HH:MM".

Options > CHECK FOR UPDATES compares builds by this time: it reads its own
exe's link time from the PE header and the date/time at the start of the
latest-build branch's version.txt. So when publishing, start version.txt
with this script's output, e.g.

    printf "%s (main abc1234)" "$(python3 tools/update/build-stamp.py Spaghettify.exe)" > version.txt
"""
import struct
import sys
import time

with open(sys.argv[1], "rb") as f:
    data = f.read(4096)
pe = struct.unpack_from("<I", data, 0x3C)[0]
if data[pe:pe + 4] != b"PE\0\0":
    sys.exit("not a PE file")
stamp = struct.unpack_from("<I", data, pe + 8)[0]
print(time.strftime("%Y-%m-%d %H:%M", time.gmtime(stamp)))
