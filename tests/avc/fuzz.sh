#!/bin/bash
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
# fuzz.sh SEED SECONDS FILE.264...
D=$(cd "$(dirname "$0")" && pwd)
export PYTHONPATH=$D
export SHIM=${SHIM:-/tmp/libavcfuzz.so}
python3 -c "import ours; ours.build(['-fsanitize=address,undefined','-fno-sanitize-recover=undefined'])"
LD_PRELOAD="$(gcc -print-file-name=libasan.so) $(gcc -print-file-name=libubsan.so) $(gcc -print-file-name=libstdc++.so)" \
    ASAN_OPTIONS=detect_leaks=0 exec python3 "$D/fuzz.py" "$@"
