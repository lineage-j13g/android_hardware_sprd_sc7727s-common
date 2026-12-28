#!/usr/bin/env python3
#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
"""mkfw.py SETTINGS.txt [PROGRAM.hex] OUT.fw

Makes what the kernel's sr541 driver loads for a camera sensor out of text.
A line is one of these, "#" starts a comment:

    mode WIDTH HEIGHT MBPS      the settings for a picture size begin here; the
                                first ones, 0 0 0, are sent when the sensor
                                is switched on
    REGISTER VALUE [VALUE...]   further values go to the registers after it,
                                which are two apart
    program REGISTER            PROGRAM.hex goes here

The result: "YSN1", the number of modes and 0; for each mode its width, height,
Mbit/s for one lane, 0, and in 32 bits the number of registers; then register
and value of each.  All little endian, 16 bits where nothing else is said.
"""
import struct
import sys


def program(path):
    with open(path) as f:
        text = ''.join(line.split('#')[0] for line in f)
    code = bytes.fromhex(''.join(text.split()))
    if len(code) % 2:
        raise SystemExit('%s: odd number of bytes' % path)
    # the sensor stores the upper half of a value first
    return [value for value, in struct.iter_unpack('>H', code)]


def read(path, code):
    modes = []
    with open(path) as f:
        for number, line in enumerate(f, 1):
            words = line.split('#')[0].split()
            if not words:
                continue
            try:
                if words[0] == 'mode':
                    width, height, mbps = (int(w, 0) for w in words[1:])
                    modes.append(((width, height, mbps), []))
                    continue
                if words[0] == 'program':
                    register, values = int(words[1], 0), program(code)
                else:
                    register, *values = (int(w, 16) for w in words)
                if not values:
                    raise ValueError('no value')
                for i, value in enumerate(values):
                    modes[-1][1].append(struct.pack('<HH', register + 2 * i, value))
            except (ValueError, IndexError, TypeError, struct.error) as e:
                raise SystemExit('%s:%d: %s' % (path, number, e))
    if not modes or modes[0][0] != (0, 0, 0):
        raise SystemExit('%s: has to begin with "mode 0 0 0"' % path)
    return modes


def main():
    if len(sys.argv) not in (3, 4):
        raise SystemExit(__doc__)
    modes = read(sys.argv[1], sys.argv[2] if len(sys.argv) == 4 else None)
    out = b'YSN1' + struct.pack('<HH', len(modes), 0)
    for (width, height, mbps), registers in modes:
        out += struct.pack('<HHHHI', width, height, mbps, 0, len(registers))
        out += b''.join(registers)
    with open(sys.argv[-1], 'wb') as f:
        f.write(out)


if __name__ == '__main__':
    main()
