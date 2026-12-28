#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""order.py FILE.264...: is the order for the screen the same as ffmpeg's?"""
import subprocess,os,sys
from streams import *; import ours
def ff(path):
    o=subprocess.run(['ffprobe','-v','error','-strict','1','-show_entries','frame=pkt_pos','-select_streams','v','-of','csv=p=0',path],capture_output=True,text=True).stdout
    return [int(x.strip(',')) for x in o.split() if x.strip(',').isdigit()]
if __name__=='__main__':
  ours.build()
  for f in sys.argv[1:]:
    try: o=ours.Open(); r=run(o,f)
    except Exception as e: print(f,repr(e)); continue
    o.drain(); mine=[x[1] for x in o.shown]; pos=ff(f); rank={p:i for i,p in enumerate(sorted(pos))}; his=[rank[p] for p in pos]
    print(os.path.basename(f),'same' if mine==his else ('DIFFERENT',len(mine),len(his),mine[:14],his[:14]), 'sorted' if mine==sorted(mine) else 'reordered', o.l.shimAllocated(o.h))
