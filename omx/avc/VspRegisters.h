/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Registers of the codec chip, see docs/video-codec.md */

#ifndef SPRD_OMX_AVC_VSP_REGISTERS_H_
#define SPRD_OMX_AVC_VSP_REGISTERS_H_

#include <stdint.h>

namespace sprd {

/* All addresses are written in units of 8 bytes. */
enum Register : uint32_t {
    /* bus */
    kBusStop = 0x0000,
    kBusState = 0x0004,             /* bits 0 and 1: busy */
    kBusMode = 0x0014,              /* bit 2: the chip itself reads and writes */

    /* control */
    kIrqMask = 0x1004,
    kIrqClear = 0x1008,
    kIrqRaw = 0x100c,
    kMode = 0x1010,
    kStop = 0x1018,
    kEndState = 0x101c,             /* bits 1 and 2: still writing */
    kEncoderMode = 0x1014,          /* 0 on this chip */
    kClocks = 0x1020,               /* bit 4: encode; bit 6: contexts for CABAC */
    kStart = 0x1028,
    kStartMode = 0x1030,
    kFrameMode = 0x1034,
    kSliceType = 0x103c,
    kSliceSize = 0x1040,
    kSlicePlace = 0x1044,
    kSliceTools = 0x1048,
    kSliceRefs = 0x104c,
    kPoc = 0x1050,
    kStreamStart = 0x1060,
    kStreamFirst = 0x1064,
    kSlots = 0x1068,                /* 2 * 3, five pictures in each */
    kPictureSize = 0x1024,
    kLastMb = 0x1100,

    /* parameters of the slice */
    kRefPoc = 0x1200,               /* 2 * 16 */
    kLongTerm = 0x1280,
    kWeightShift = 0x1284,
    kWeights = 0x1288,              /* 2 * 16 * 2 */
    kScaling4Inter = 0x1400,
    kScaling4Intra = 0x1440,
    kScaling8Inter = 0x1480,
    kScaling8Intra = 0x1500,

    /* addresses */
    kLuma = 0x1800,
    kChroma = 0x1804,
    kMotion = 0x1808,
    kTables = 0x180c,
    kSourceLuma = 0x1820,           /* what to encode */
    kSourceChroma = 0x1824,
    kRefLuma = 0x1880,              /* 2 * 16 */
    kRefChroma = 0x1900,
    kRefMotion = 0x1980,

    kContexts = 0x1a00,             /* 308 */

    /* reader for bits */
    kBitsSize = 0x8000,
    kBitsOffset = 0x8004,
    kBitsCommand = 0x8008,
    kBitsWrite = 0x800c,
    kBitsValue = 0x8010,
    kBitsPosition = 0x8014,
    kBitsState = 0x8018,            /* bit 27: busy; bits 2 and 3: stopped;
                                     * bit 31: all is written */
    kBitsFound = 0x801c,            /* bit 2: end of the search */
    kBitsReady = 0x8020,
    kBitsPrevented = 0x802c,        /* bytes 3 put in between zeros */
};

constexpr uint32_t kGo = 0x80000000;
constexpr uint32_t kBitsBusy = 1u << 27;

/* status that wait() gives: an error of the chip, or no answer */
constexpr int kStatusChipError = 1 << 0 | 1 << 30;

/* in kIrqRaw */
constexpr uint32_t kRawErrors = 0xc0000030;

class VspPort;
/* waits until these bits have that value */
bool vspPoll(VspPort& port, uint32_t reg, uint32_t mask, uint32_t value);

}  // namespace sprd

#endif
