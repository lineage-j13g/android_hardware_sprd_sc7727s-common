# The H.264 encoder

| File in `omx/` | |
|---|---|
| `avc/Encoder` | headers, registers for each picture, rate control |
| `AvcEncoder` | Android's side: the OMX component `OMX.sprd.h264.encoder` |
| `VspDevice`, `DmaBuffer` | the same as for the [decoder](video-decoder.md) |

`avc/` does not depend on Android and can be built on a PC. It replaces `libomx_avcenc_hw_sprd.so`.

## What it can do

Constrained Baseline: I and P pictures, CAVLC, one reference, one slice and one QP for each picture. Up to 1280x720 with 30 pictures per second in Android; the chip takes up to 1920x1088.

The closed library has a second mode with CABAC (Main). It cannot have been in use: in that mode the library writes the contexts to a wrong address and would crash. So nobody knows whether it works on this chip, and ours does not offer it.

Pictures of the cameras are read where they are. Other ones (planes in memory, RGB from a screen recorder, YV12) are copied into a buffer for the chip first; the edges go on to the end of the last macroblocks.

## The program for the chip

To encode, the chip loads 3248 bytes from memory (register 0x180c): about 1300 bytes of instructions for a small unit that writes the macroblocks' syntax, then the code tables of the standard. There is no description of these instructions. So this piece stays as it is, like a firmware: `sc8830-avcenc.bin` in the phone's vendor tree, taken out of the closed library with `tests/avc/encprogram.py`. The table for the decoder is something else, and ours.

## Each picture

Take, reset and release the chip as in [video-codec.md](video-codec.md), at speed 3 (76.8 MHz). In between:

| Register | Value |
|---|---|
| 0x1010 | 0x30828 |
| 0x1014 | 0 (0x180 on other chips of the family) |
| 0x1020 | 0x14: bit 4 makes it an encoder. Bit 9 would be CABAC |
| 0x1024 | width and height in macroblocks (bits 0-7, 8-15), bytes per row of the source / 8 from bit 16 |
| 0x103c | 0 = I, 1 = P; macroblocks from bit 3; QP from bit 25; bit 31 |
| 0x1040 | 0x1ff3800 (0x1e71800 for 1920x1088), QP from bit 25, bit 31; bits 0-7: a limit under which blocks are dropped, 0 below QP 30, then 96, 128 from 35, 160 from 38, 192 from 50 |
| 0x1044 | last row; bits 8-14 first row |
| 0x1048, 0x104c | tools and references as for decoding, here 0 |
| 0x1050 | POC |
| 0x1068, 0x1200 | 0 |
| 0x1820, 0x1824 | source: Y, CbCr |
| 0x1800, 0x1804 | where the picture as decoded goes |
| 0x1880, 0x1900 | the reference |
| 0x180c | the program |
| 0x1034 | 300 |

Then the output: 0x1060 = address, 0x8008 = 4 (empty the writer), 0x8000 = size with bit 31, 0x8004 = 0.

The driver writes start code and slice header through the chip: wait for 0x8020 bit 0, 0x8008 = number of bits << 24, 0x800c = bits. The start code is sent as ff ff ff ff and put right in memory afterwards, because the chip adds the emulation prevention bytes itself and looks at the zeros before them.

Start: 0x0014 = 4, 0x1004 = 0x22, 0x1028 = 1, 0x1030 = 0xd. Status 2 is success. Then wait until 0x8018 bit 27 is 0, 0x8008 = 2 (write out the rest), wait for 0x8018 bit 31, for 0x101c bit 1 to be 0 and for 0x100c bit 2. The length in bits is 0x8014 + 8 x 0x802c.

## Rate control

Our own, not the closed library's, whose calculation is long and undocumented. Each picture gets one QP between 16 and 40, the same limits as before. The size of the last picture of its kind tells what QP would bring the next one to its share of the bitrate, by the time since the picture before. What was too much is paid back within about half a second. QP goes in steps of 2, and of 6 when the scene changes.

## Tests

| Test | Result |
|---|---|
| `enccompare.py`: all registers, header bits and the order of starts and resets against the closed library | 254 pictures in 7 sizes from 176x144 to 1920x1080: all the same |
| `rate.py`: rate control with made-up pictures | 96 to 102 % of the bitrate in 9 cases, never above it when nothing moves; at QP 40 it can no longer keep a bitrate that is much too low |
| `encfail.py`: a chip that fails in one of five pictures, odd sizes, headers read by ffmpeg | a key picture after each failure, sizes refused as they should be, headers right |
| Android 9 in the emulator, `sc8830_haltest encode`: planes, NV12 and a window, 320x240, 354x202, 640x368 | 45 of 45 pictures exactly as they went in (for 640x368 checked with ffmpeg; Android's software decoder gets such oversized pictures slightly wrong) |
| the phone | **not tried yet** |

The emulator's codec does not compress: it sends macroblocks as samples or skips them. So its pictures must come back exactly, and its sizes say nothing.

Until the phone has shown that it works, Android uses its software encoder. `setprop persist.vendor.media.h264_chip_enc true` and a restart turn the chip on. `sc8830_haltest encode` encodes a scene with both and compares quality and size.
