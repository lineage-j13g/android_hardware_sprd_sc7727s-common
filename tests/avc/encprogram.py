#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""encprogram.py libomx_avcenc_hw_sprd.so sc8830-avcenc.bin: takes out what the
codec chip loads to encode, from the library of the phone's firmware"""
import sys
from elftools.elf.elffile import ELFFile
SIZE=3248                       # one for each kind of chip; the second is for SC8830/SC7727S
e=ELFFile(open(sys.argv[1],'rb'))
at=[s['st_value'] for s in e.get_section_by_name('.dynsym').iter_symbols() if s.name=='g_vlc_hw_tbl'][0]+SIZE
for p in e.iter_segments():
    if p['p_type']=='PT_LOAD' and p['p_vaddr']<=at<p['p_vaddr']+p['p_filesz']:
        d=p.data()[at-p['p_vaddr']:][:SIZE]
assert len(d)==SIZE; open(sys.argv[2],'wb').write(d)
