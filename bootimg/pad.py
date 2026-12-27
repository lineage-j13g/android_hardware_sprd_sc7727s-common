#!/usr/bin/env python
#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
"""pad.py <ramdisk> <out>

S-Boot freezes with a small ramdisk.  Seen on a phone: 2.2 MB froze, the
same one filled up to this size started.  Linux skips zeros after an archive.
"""
import sys

SMALLEST = 0x5d5f2e

data = open(sys.argv[1], 'rb').read()
with open(sys.argv[2], 'wb') as out:
    out.write(data + b'\0' * max(0, SMALLEST - len(data)))
