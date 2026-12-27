#!/usr/bin/env python
#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
"""mkdt.py <out> <dtb for board id 0> <1> ...

The table that S-Boot reads: "SPRD", version, number of entries, and for each
entry platform, board id, chip revision, offset, size.  S-Boot adds memory,
command line and more to the tree, so each one gets room to grow.
"""
import struct
import sys

PAGE = 2048
ROOM = 8192
PLATFORM = 0x227e       # 8830
REVISION = 0x20000


def pad(data, size=PAGE):
    return data + b'\0' * (-len(data) % size)


def grow(dtb, name):
    magic, size = struct.unpack('>II', dtb[:8])
    if magic != 0xd00dfeed or size > len(dtb):
        sys.exit('%s: not a device tree' % name)
    size += ROOM
    return pad(dtb[:4] + struct.pack('>I', size) + dtb[8:size - ROOM] + b'\0' * ROOM)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    trees = [grow(open(n, 'rb').read(), n) for n in sys.argv[2:]]
    offset = PAGE
    table = b'SPRD' + struct.pack('<II', 1, len(trees))
    for board, tree in enumerate(trees):
        table += struct.pack('<5I', PLATFORM, board, REVISION, offset, len(tree))
        offset += len(tree)
    if len(table) > PAGE:
        sys.exit('too many device trees')
    with open(sys.argv[1], 'wb') as out:
        out.write(pad(table) + b''.join(trees))


main()
