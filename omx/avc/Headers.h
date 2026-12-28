/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* The headers of an H.264 stream: ITU-T H.264, 7.3 and 7.4 */

#ifndef SPRD_OMX_AVC_HEADERS_H_
#define SPRD_OMX_AVC_HEADERS_H_

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <vector>

namespace sprd {

enum Result {
    kOk,
    kBroken,            /* damaged data, or something is missing */
    kUnsupported,       /* the codec chip cannot do this */
    kNoMemory,
    kNoHardware,        /* the chip does not answer */
};

enum UnitType {
    kUnitSlice = 1,
    kUnitIdrSlice = 5,
    kUnitSps = 7,
    kUnitPps = 8,
    kUnitEndOfSequence = 10,
};

/* row by row, not in the order in which they are sent */
struct ScalingLists {
    uint8_t four[6][16];        /* Y, Cb, Cr intra, then Y, Cb, Cr inter */
    uint8_t eight[2][64];       /* intra, inter */
};

struct Sps {
    uint8_t profile = 0, constraints = 0, level = 0;
    uint32_t id = 0;
    bool hasScaling = false;
    ScalingLists scaling;
    uint32_t frameNumBits = 0;
    uint32_t pocType = 0;
    uint32_t pocBits = 0;
    bool deltaPocAlwaysZero = false;
    int32_t offsetForNonRef = 0, offsetForBottom = 0;
    std::vector<int32_t> offsetForRef;
    uint32_t references = 0;
    bool gapsAllowed = false;
    uint32_t mbWidth = 0, mbHeight = 0;
    bool direct8x8 = false;
    uint32_t cropLeft = 0, cropTop = 0, cropWidth = 0, cropHeight = 0;     /* in pixels */
    /* how many pictures can overtake one, and how many must fit; -1 if not told */
    int32_t reorder = -1, buffering = -1;

    uint32_t mbs() const { return mbWidth * mbHeight; }
    /* the most pictures that the level allows to keep, 1 to 16 */
    uint32_t levelPictures() const;
};

struct Pps {
    uint32_t id = 0, spsId = 0;
    bool cabac = false;
    bool pocPresent = false;
    uint32_t refs[2] = {};
    bool weightedP = false;
    uint32_t weightedB = 0;
    int32_t qp = 0;
    int32_t chromaQpOffset[2] = {};
    bool deblockingPresent = false;
    bool constrainedIntra = false;
    bool redundantPresent = false;
    bool transform8x8 = false;
    bool hasScaling = false;
    ScalingLists scaling;       /* what is in force: the SPS's rules are applied */
};

struct Weight {
    int16_t scale[3];           /* Y, Cb, Cr */
    int16_t offset[3];
};

struct Reorder {
    uint8_t what;
    uint32_t value;
};

struct Marking {
    uint8_t what;
    uint32_t first, second;
};

struct SliceHeader {
    enum Type { kP = 0, kB = 1, kI = 2 };

    std::shared_ptr<const Sps> sps;
    std::shared_ptr<const Pps> pps;
    bool idr = false;
    uint8_t refIdc = 0;
    uint32_t firstMb = 0;
    Type type = kI;
    uint32_t frameNum = 0;
    uint32_t idrId = 0;
    uint32_t pocLsb = 0;
    int32_t deltaPocBottom = 0;
    int32_t deltaPoc[2] = {};
    uint32_t redundant = 0;
    bool spatialDirect = false;
    uint32_t refs[2] = {};
    std::vector<Reorder> reorder[2];
    uint32_t lumaShift = 0, chromaShift = 0;
    Weight weights[2][16];
    bool longTermIdr = false;
    bool adaptiveMarking = false;
    std::vector<Marking> marking;
    uint32_t cabacInit = 0;
    int32_t qp = 0;
    uint32_t noDeblocking = 0;
    int32_t alphaOffset = 0, betaOffset = 0;    /* already doubled */
    size_t bits = 0;            /* length, without emulation prevention bytes */

    bool resetsPictures() const;        /* has a "forget everything" command */
    /* 7.4.1.2.4 */
    bool startsPictureAfter(const SliceHeader& previous) const;
};

/* All that the stream has sent.  Units come without their start code. */
class Headers {
  public:
    Result readSps(const uint8_t* data, size_t size);
    Result readPps(const uint8_t* data, size_t size);
    Result readSlice(const uint8_t* data, size_t size, SliceHeader* slice) const;

  private:
    std::vector<uint8_t> mSpsData[32];
    std::shared_ptr<const Sps> mSps[32];
    /* kept as sent: their meaning depends on the SPS that is there later */
    std::vector<uint8_t> mPpsData[256];
    std::shared_ptr<const Pps> mPps[256];

    std::shared_ptr<const Pps> parsePps(const uint8_t* data, size_t size, Result* result) const;
};

}  // namespace sprd

#endif
