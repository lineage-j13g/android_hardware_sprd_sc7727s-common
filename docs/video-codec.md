# The codec chip "VSP", as far as H.264 decoding needs it

There is no public manual. "Seen" means: the vendor's library does it in all streams that were tried. Where the meaning is a guess, it says so.

Base address: the codec's block, mapped through `/dev/sprd_vsp` (0xa000 bytes). Memory addresses are always written divided by 8.

The chip decodes one slice at a time: CAVLC or CABAC, frames only, 4:2:0 with 8 bits, Baseline, Main and High profile. It has no idea of streams, pictures in order or lost data. That is the driver's work.

## Around each picture

| Step | |
|---|---|
| 1 | `VSP_ACQUIRE`, `VSP_CONFIG_FREQ` (speed 0 to 3 by picture size: up to 76800 pixels, 414720, 921600, more), `VSP_ENABLE`, `VSP_RESET` |
| 2 | 0x0000 = 0, wait for 0x0004 bits 0-1 to be 0, 0x0014 = 0, 0x1010 = 0x30828, 0x1028 = 0, 0x1020 = 4 |
| 3 | each slice, see below |
| 4 | after an error 0x1018 = 1; wait for 0x101c bits 1 and 2 to be 0; `VSP_RESET`, `VSP_DISABLE`, `VSP_RELEASE` |

**No reset and no power off between the slices of a picture.** The chip filters the edge between two slices when it comes to the second one, and keeps what it needs for that inside. With a reset in between, the left column of the row above the second slice came out wrong: brightness only, not in every picture, and never at the lowest speed (76.8 MHz). The closed library gets all slices of a picture in one buffer and resets only around that.

## Each slice

| Step | |
|---|---|
| 1 | open the bit reader, read the slice header |
| 2 | write the slice's registers |
| 3 | 0x1008 = 0xfff, 0x0014 = 4, 0x1004 = 0x25, 0x1028 = 1, 0x1030 = 0xa for CABAC or 0xb for CAVLC. It runs |
| 4 | `VSP_COMPLETE` gives the status: 2 = slice done, 4 = picture done, bit 0 = error of the chip, 0x10 and 0x20 = error in the stream |
| 5 | 0x1004 = 0x24; errors in 0x100c (mask 0xc0000030); 0x1008 = 0x1ff, 0x1028 = 0 |
| 6 | 0x1100 = last macroblock: row in bits 0-7, column in bits 8-15 |

0x1010 = 0x30868 gives CrCb instead of CbCr.

## Reader for bits

It removes the emulation prevention bytes itself.

| Register | |
|---|---|
| 0x1060, 0x1064 | address of the stream |
| 0x8000 | size, with bit 31 to start (8 at least) |
| 0x8004 | offset, with bit 31; also bit 30: look for the next start code |
| 0x8008 | 6 = reset, 8 = go to the next byte; `n<<24` = look at n bits, `n<<24 \| 1` = take them |
| 0x8010 | the bits looked at |
| 0x8014 | position |
| 0x8018 | bit 27: busy |
| 0x801c | bit 2: the search has ended |
| 0x8020 | bit 0: ready for the next command |
| 0x8024, 0x8028 | read a number: 1 = ue(v), 2 = se(v); the value. Not good for 16 zeros and more |
| 0x802c, 0x8034, 0x8038 | after a search: emulation bytes removed, distance to behind the start code, bytes without the emulation bytes |

The slice data starts where the reader stands. So the driver has to read the header through the chip, or at least as many bits.

Behind the data the vendor always puts the bytes f4 f3 f2 f1.

A CAVLC slice of more than 0xfffff bytes: write 0xfffff as size, start, wait until 0x8014 has both bits of 0x600000, then 0x8008 = 4. (Seen in the code only, no stream had it.)

## Registers of a slice

| Register | Bits | |
|---|---|---|
| 0x1024 | 0-7, 8-15 | width, height in macroblocks |
| 0x1034 | | 0x45, only with the first slice of a picture |
| 0x103c | 0-2 | 0 = I, 1 = P, 2 = B |
| | 3-15 | macroblocks of the picture |
| | 16-24 | number of the slice in its picture |
| | 25-30 | QP; bit 31 is always set |
| 0x1040 | 0-19 | bytes of the unit without emulation bytes |
| 0x1044 | 0-6, 8-14, 16-28 | first macroblock: column, row, number |
| | 29 | use the scaling lists |
| | 31 | not Baseline |
| 0x1048 | 0-4, 5-9 | deblocking offsets alpha and beta, doubled |
| | 10, 11, 12, 13, 14 | constrained intra, spatial direct, direct 8x8 inference, 8x8 transform, CABAC |
| | 15 | weighted prediction in this slice |
| | 16, 17-18 | `weighted_pred_flag`, `weighted_bipred_idc` |
| | 19-20 | `disable_deblocking_filter_idc` |
| 0x104c | 0-4, 5-9 | QP offsets of Cb, Cr |
| | 10-14, 15-19 | active references minus 1, list 0 and 1 |
| | 20-24, 25-29 | how many of them really exist |
| 0x1050 | | picture order count (POC) |
| 0x1068, 0x106c, 0x1070 | 6 each | list 0: a number for each picture, five in a register. It must not change while the picture is kept, since the chip stores it with the motion. 63 = none. The sixteenth is spread over the bits 30-31, lowest first |
| 0x1074, 0x1078, 0x107c | | list 1 |
| 0x1200, 0x1240 | 16 x 32 | POC of the pictures in list 0, list 1 |
| 0x1280 | | long-term references, list 1 from bit 16; also set where there is none |
| 0x1284 | 0-7, 8-15 | shift of the weights for Y and for color; 5 and 5 for implicit weights |
| 0x1288 | 16 x 2 | list 0: Y, Cb, Cr weights in 9 bits each; then the offsets in 8 bits each |
| 0x1308 | | list 1 |
| 0x1400, 0x1440 | 12 words each | 4x4 scaling lists for inter, intra; Y, Cb, Cr; row by row |
| 0x1480, 0x1500 | 16 words each | 8x8 scaling lists for inter, intra |
| 0x1800, 0x1804, 0x1808 | | current picture: Y, CbCr, motion |
| 0x180c | | tables for CAVLC, only with the first slice of a picture |
| 0x1880, 0x1900, 0x1980 | 16 each | list 0: Y, CbCr, motion. Unused ones get the current picture |
| 0x18c0, 0x1940, 0x19c0 | | list 1 |
| 0x1a00 | 308 | CABAC contexts, then 0x1020 = 0x44 |

Memory for motion: 80 bytes for each macroblock and 0x400.

### CABAC contexts

The value is 2 x (distance from the middle) + (the likelier symbol): for `preCtxState` p below 64 it is (63 - p) x 2, else (p - 64) x 2 + 1.

| Chip | ctxIdx of the standard, I slice | P and B slice |
|---|---|---|
| 0-7 | 0, 1, 2, 6, 7, 8, 9, 10 | not used (1) |
| 8-17 | 0, 1, 2, 4, 5, 6, 7, 8, 9, 10 | 11-20 |
| 18-29 | not used (1) | 21-32 |
| 30-53 | not used (1) | 36-59 |
| 54-269 | 60-275 | 60-275 |
| 270 | 0 (end of slice) | 0 |
| 271-307 | 399-435 | 399-435 |

### Tables for CAVLC

276 bytes, 69 words. Each byte is one entry of table 9-5 of the standard: trailing ones in bits 6-7, number of coefficients in bits 0-4. The highest byte of a word is for 0 <= nC < 2, then come 2 <= nC < 4 and 4 <= nC < 8, and the lowest is for 8 <= nC. The entries are sorted by the zeros in front of the code, see `kTokens` in `omx/avc/Vsp.cpp`.
