#!/bin/sh
#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
# program.sh [OUT.bin]: compiles sr541_patch.c into sr541_patch.hex.  The Android
# build takes the .hex file, so that a phone gets exactly the bytes that were
# checked.  After a change: this script, then tests/camera/patch.py, then commit
# both files.  Made with arm-linux-gnueabi-gcc 13.3; another version may give
# other bytes.
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-linux-gnueabi-}
OUT=$(mktemp -d)
trap 'rm -f "$OUT/p.elf" "$OUT/p.bin"; rmdir "$OUT"' EXIT
"${CROSS}gcc" -mcpu=cortex-m0 -mthumb -mfloat-abi=soft -Os \
	-fno-move-loop-invariants -fno-jump-tables -fno-strict-aliasing \
	-ffreestanding -fno-pic -nostdlib -static -Wall -Wextra -Werror \
	-Wl,--build-id=none -Wl,-T,sr541_patch.ld -o "$OUT/p.elf" sr541_patch.c
"${CROSS}objcopy" -O binary "$OUT/p.elf" "$OUT/p.bin"
[ -z "$1" ] || cp "$OUT/p.bin" "$1"
python3 - "$OUT/p.bin" > sr541_patch.hex <<'P'
import sys
code = open(sys.argv[1], 'rb').read()
code += bytes(len(code) % 2)
print('''# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
# Made by program.sh from sr541_patch.c, do not edit.  %d bytes.''' % len(code))
for i in range(0, len(code), 16):
    print(' '.join('%02x%02x' % tuple(code[j:j + 2])
                   for j in range(i, min(i + 16, len(code)), 2)))
P
