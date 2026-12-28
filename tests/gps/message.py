# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
"""parses the messages between HAL and gpsd"""
import struct
KIND={2:'int',3:'i32',4:'i16',5:'bool',6:'ptr',7:'f64',8:'f32',9:'str'}
def parse(b):
    n,=struct.unpack_from('<I',b,0); assert n==len(b) and n%8==0,(n,len(b)); p=8; out=[]
    def take(k):
        nonlocal p; v=b[p:p+k]; p+=(k+7)&~7; return v
    while p<n:
        w,=struct.unpack('<I',take(4))
        if w>>8==0x5245ff:
            k=KIND[w&255]
            v={'int':lambda:struct.unpack('<q',take(8))[0],'i32':lambda:struct.unpack('<i',take(4))[0],'i16':lambda:struct.unpack('<h',take(2))[0],'bool':lambda:take(1)[0],'ptr':lambda:struct.unpack('<I',take(4))[0],'f64':lambda:struct.unpack('<d',take(8))[0],'f32':lambda:struct.unpack('<f',take(4))[0]}
            if k=='str': l,=struct.unpack('<I',take(4)); v=take(l) if l else None
            else: v=v[k]()
            out.append((k,v))
        else: out.append(('bytes',w,take(w).hex()))
    return out
