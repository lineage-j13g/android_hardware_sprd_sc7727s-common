/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Vsp.h"

#include <algorithm>

namespace sprd {

namespace {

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
    kClocks = 0x1020,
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
    kRefLuma = 0x1880,              /* 2 * 16 */
    kRefChroma = 0x1900,
    kRefMotion = 0x1980,

    kContexts = 0x1a00,             /* 308 */

    /* reader for bits */
    kBitsSize = 0x8000,
    kBitsOffset = 0x8004,
    kBitsCommand = 0x8008,
    kBitsValue = 0x8010,
    kBitsPosition = 0x8014,
    kBitsState = 0x8018,            /* bit 27: busy; bits 2 and 3: stopped */
    kBitsFound = 0x801c,            /* bit 2: end of the search */
    kBitsReady = 0x8020,
};

constexpr uint32_t kGo = 0x80000000;
constexpr uint32_t kSearch = 0x40000000;
constexpr uint32_t kBitsBusy = 1u << 27;

/* status that wait() gives: an error of the chip, or no answer */
constexpr int kStatusChipError = 1 << 0 | 1 << 30;

/* in kIrqRaw */
constexpr uint32_t kRawErrors = 0xc0000030;

constexpr uint32_t kMostCavlc = 0xfffff;

/* {trailing ones, all coefficients} */
#define T(ones, all) ((ones) << 6 | (all))
/*
 * Table 9-5 sorted by the number of zeros in front of a code and then by what
 * follows the first one.
 */
const uint8_t kTokens[3][69] = {
    {
        /* 0 <= nC < 2 */
        T(0, 0), T(1, 1), T(2, 2), T(0, 0),
        T(1, 2), T(0, 1), T(3, 3), T(3, 3),
        T(3, 5), T(2, 3), T(3, 4), T(3, 4),
        T(3, 6), T(2, 4), T(1, 3), T(0, 2),
        T(3, 7), T(2, 5), T(1, 4), T(0, 3),
        T(3, 8), T(2, 6), T(1, 5), T(0, 4),
        T(3, 9), T(2, 7), T(1, 6), T(0, 5),
        T(0, 0), T(0, 0), T(0, 0), T(0, 0),
        T(0, 8), T(2, 9), T(1, 8), T(0, 7), T(3, 10), T(2, 8), T(1, 7), T(0, 6),
        T(3, 12), T(2, 11), T(1, 10), T(0, 10), T(3, 11), T(2, 10), T(1, 9), T(0, 9),
        T(3, 14), T(2, 13), T(1, 12), T(0, 12), T(3, 13), T(2, 12), T(1, 11), T(0, 11),
        T(3, 16), T(2, 15), T(1, 15), T(0, 14), T(3, 15), T(2, 14), T(1, 14), T(0, 13),
        T(0, 16), T(2, 16), T(1, 16), T(0, 15),
        T(1, 13),
    },
    {
        /* 2 <= nC < 4 */
        T(1, 1), T(0, 0), T(0, 0), T(0, 0),
        T(3, 4), T(3, 3), T(2, 2), T(2, 2),
        T(3, 6), T(2, 3), T(1, 3), T(0, 1), T(3, 5), T(3, 5), T(1, 2), T(1, 2),
        T(3, 7), T(2, 4), T(1, 4), T(0, 2),
        T(3, 8), T(2, 5), T(1, 5), T(0, 3),
        T(0, 5), T(2, 6), T(1, 6), T(0, 4),
        T(3, 9), T(2, 7), T(1, 7), T(0, 6),
        T(3, 11), T(2, 9), T(1, 9), T(0, 8), T(3, 10), T(2, 8), T(1, 8), T(0, 7),
        T(0, 11), T(2, 11), T(1, 11), T(0, 10), T(3, 12), T(2, 10), T(1, 10), T(0, 9),
        T(3, 14), T(2, 13), T(1, 13), T(0, 13), T(3, 13), T(2, 12), T(1, 12), T(0, 12),
        T(1, 15), T(0, 15), T(2, 15), T(1, 14), T(2, 14), T(2, 14), T(0, 14), T(0, 14),
        T(3, 16), T(2, 16), T(1, 16), T(0, 16),
        T(3, 15),
    },
    {
        /* 4 <= nC < 8 */
        T(3, 7), T(3, 6), T(3, 5), T(3, 4), T(3, 3), T(2, 2), T(1, 1), T(0, 0),
        T(1, 5), T(2, 5), T(1, 4), T(2, 4), T(1, 3), T(3, 8), T(2, 3), T(1, 2),
        T(0, 3), T(2, 7), T(1, 7), T(0, 2), T(3, 9), T(2, 6), T(1, 6), T(0, 1),
        T(0, 7), T(0, 6), T(2, 9), T(0, 5), T(3, 10), T(2, 8), T(1, 8), T(0, 4),
        T(3, 12), T(2, 11), T(1, 10), T(0, 9), T(3, 11), T(2, 10), T(1, 9), T(0, 8),
        T(0, 12), T(2, 13), T(1, 12), T(0, 11), T(3, 13), T(2, 12), T(1, 11), T(0, 10),
        T(1, 15), T(0, 14), T(3, 14), T(2, 14), T(1, 14), T(0, 13), T(1, 13), T(1, 13),
        T(1, 16), T(0, 15), T(3, 15), T(2, 15),
        T(3, 16), T(2, 16),
        T(0, 16),
    },
};
#undef T

bool poll(VspPort& p, uint32_t reg, uint32_t mask, uint32_t value) {
    for (int i = 0; i < 20000; i++) {
        if ((p.read(reg) & mask) == value) return true;
        if (i > 1000) p.sleep(10);
    }
    return false;
}

class Slice {
  public:
    Slice(VspPort& port, const VspSlice& slice) : p(port), s(slice), h(*slice.header) {}
    VspResult decode();

  private:
    bool poll(uint32_t reg, uint32_t mask, uint32_t value) {
        return sprd::poll(p, reg, mask, value);
    }
    bool openStream(uint32_t offset, uint32_t size);
    bool findStart(uint32_t offset, uint32_t size);
    bool skipHeader();
    void writePictures();
    void writeContexts();
    void writeSlice();
    void writeWeights();
    void writeScaling();
    VspResult run();

    VspPort& p;
    const VspSlice& s;
    const SliceHeader& h;
};

bool Slice::openStream(uint32_t offset, uint32_t size) {
    if (!poll(kBitsState, kBitsBusy, 0)) return false;
    p.write(kStreamStart, s.stream >> 3);
    p.write(kStreamFirst, s.stream >> 3);
    p.write(kBitsCommand, 6);
    p.write(kBitsOffset, offset);
    p.write(kBitsSize, size | kGo);
    return true;
}

/*
 * The chip looks for the next start code from here on, and could tell its
 * place.  We know that already, but the vendor always did it, so nobody can
 * tell whether the reader works without.
 */
bool Slice::findStart(uint32_t offset, uint32_t size) {
    if (!openStream(offset | kGo | kSearch, size)) return false;
    if (!poll(kBitsFound, 4, 4) || !poll(kBitsState, kBitsBusy, 0)) return false;
    p.write(kBitsOffset, 0);
    return true;
}

/* The chip reads on where the header ends, so it has to be read there too */
bool Slice::skipHeader() {
    for (size_t left = h.bits; left;) {
        uint32_t count = std::min<size_t>(left, 16);

        if (!poll(kBitsReady, 1, 1)) return false;
        /* look, then go on: always both */
        p.write(kBitsCommand, count << 24);
        p.read(kBitsValue);
        p.write(kBitsCommand, count << 24 | 1);
        left -= count;
    }
    return poll(kBitsReady, 1, 1);
}

void Slice::writePictures() {
    p.write(kLuma, s.current.luma >> 3);
    p.write(kChroma, s.current.chroma >> 3);
    p.write(kMotion, s.current.motion >> 3);
    for (uint32_t list = 0; list < 2; list++) {
        for (uint32_t i = 0; i < 16; i++) {
            const VspSlice::Picture& ref = i < h.refs[list] ? s.list[list][i] : s.current;
            uint32_t at = (list * 16 + i) * 4;

            p.write(kRefLuma + at, ref.luma >> 3);
            p.write(kRefChroma + at, ref.chroma >> 3);
            p.write(kRefMotion + at, ref.motion >> 3);
        }
    }
}

void Slice::writeContexts() {
    uint8_t values[308];

    vspContexts(h, values);
    for (uint32_t i = 0; i < 308; i++) p.write(kContexts + 4 * i, values[i]);
    p.write(kClocks, 0x44);
}

void Slice::writeWeights() {
    const uint32_t lists = h.type == SliceHeader::kB ? 2 : 1;
    /* in this mode the chip takes the weights from the order of the pictures */
    const bool implicit = h.type == SliceHeader::kB && h.pps->weightedB == 2;
    const bool given = h.type == SliceHeader::kB ? h.pps->weightedB == 1
                                                 : h.type == SliceHeader::kP && h.pps->weightedP;
    const uint32_t lumaShift = implicit ? 5 : h.lumaShift;
    const uint32_t chromaShift = implicit ? 5 : h.chromaShift;

    if (given || implicit) {
        for (uint32_t list = 0; list < 2; list++) {
            for (uint32_t i = 0; i < 16; i++) {
                Weight w = {{int16_t(1 << lumaShift), int16_t(1 << chromaShift),
                             int16_t(1 << chromaShift)}, {0, 0, 0}};
                uint32_t at = kWeights + (list * 16 + i) * 8;

                if (given && list < lists && i < h.refs[list]) w = h.weights[list][i];
                p.write(at, (w.scale[0] & 0x1ff) | (w.scale[1] & 0x1ff) << 9 |
                                (w.scale[2] & 0x1ff) << 18);
                p.write(at + 4, (w.offset[0] & 0xff) | (w.offset[1] & 0xff) << 8 |
                                    uint32_t(w.offset[2]) << 16);
            }
        }
    }
    p.write(kWeightShift, given || implicit ? lumaShift | chromaShift << 8 : 0);
}

void Slice::writeScaling() {
    auto put = [this](uint32_t reg, const uint8_t* bytes, uint32_t count) {
        for (uint32_t i = 0; i < count; i += 4)
            p.write(reg + i, bytes[i] | bytes[i + 1] << 8 | bytes[i + 2] << 16 |
                                 uint32_t(bytes[i + 3]) << 24);
    };

    if (!h.pps->hasScaling) return;
    for (int i = 0; i < 3; i++) {
        put(kScaling4Inter + 16 * i, h.pps->scaling.four[3 + i], 16);
        put(kScaling4Intra + 16 * i, h.pps->scaling.four[i], 16);
    }
    put(kScaling8Inter, h.pps->scaling.eight[1], 64);
    put(kScaling8Intra, h.pps->scaling.eight[0], 64);
}

void Slice::writeSlice() {
    const Sps& sps = *h.sps;
    const Pps& pps = *h.pps;
    const bool isP = h.type == SliceHeader::kP, isB = h.type == SliceHeader::kB;
    /* the chip wants I, P, B */
    const uint32_t type = isP ? 1 : isB ? 2 : 0;
    /* means nothing in an I slice, but this is what the chip always got */
    const uint32_t refs[2] = {isP || isB ? h.refs[0] : pps.refs[0], h.refs[1]};

    p.write(kPictureSize, sps.mbWidth | sps.mbHeight << 8);
    p.write(kSliceType, type | (sps.mbs() & 0x1fff) << 3 | (s.number & 0x1ff) << 16 |
                            uint32_t(h.qp) << 25 | kGo);
    p.write(kSliceSize, pps.cabac ? s.plainSize & 0xfffff
                                  : std::min<uint32_t>(s.plainSize, kMostCavlc));
    p.write(kSlicePlace, h.firstMb % sps.mbWidth | (h.firstMb / sps.mbWidth) << 8 |
                             (h.firstMb & 0x1fff) << 16 | uint32_t(pps.hasScaling) << 29 |
                             uint32_t(sps.profile != 66) << 31);
    p.write(kSliceTools,
            (h.alphaOffset & 31) | (h.betaOffset & 31) << 5 | uint32_t(pps.constrainedIntra) << 10 |
                uint32_t(h.spatialDirect) << 11 | uint32_t(sps.direct8x8) << 12 |
                uint32_t(pps.transform8x8) << 13 | uint32_t(pps.cabac) << 14 |
                uint32_t((isP && pps.weightedP) || (isB && pps.weightedB)) << 15 |
                uint32_t(pps.weightedP) << 16 | pps.weightedB << 17 | h.noDeblocking << 19);
    p.write(kSliceRefs, (pps.chromaQpOffset[0] & 31) | (pps.chromaQpOffset[1] & 31) << 5 |
                            ((refs[0] - 1) & 31) << 10 | ((refs[1] - 1) & 31) << 15 |
                            s.available[0] << 20 | s.available[1] << 25);
    p.write(kPoc, s.current.poc);

    uint32_t longTerm = 0;
    for (uint32_t list = 0; list < 2; list++) {
        uint8_t slot[16];

        for (uint32_t i = 0; i < 16; i++) {
            const bool used = i < s.available[list];
            const VspSlice::Picture& ref = s.list[list][i];

            slot[i] = used ? ref.slot & 63 : 63;
            p.write(kRefPoc + (list * 16 + i) * 4, used ? ref.poc : 0);
            if (used ? ref.longTerm : isP || isB || i >= refs[list]) longTerm |= 1u << (list * 16 + i);
        }
        /* five in each register; the last is spread over what is left */
        for (uint32_t i = 0; i < 3; i++) {
            uint32_t value = uint32_t(slot[15] >> (2 * i) & 3) << 30;
            for (uint32_t j = 0; j < 5; j++) value |= uint32_t(slot[5 * i + j]) << (6 * j);
            p.write(kSlots + (list * 3 + i) * 4, value);
        }
    }
    p.write(kLongTerm, longTerm);
    writeWeights();
    writeScaling();
}

VspResult Slice::run() {
    p.write(kIrqClear, 0xfff);
    p.write(kBusMode, 4);
    p.write(kIrqMask, 0x25);
    p.write(kStart, 1);
    /* bit 0: fetch the table for CAVLC */
    p.write(kStartMode, 0xa | !h.pps->cabac);
    if (!h.pps->cabac && s.plainSize > kMostCavlc) {
        /* more than the size register can say: it goes on once the reader is there */
        if (!poll(kBitsPosition, 0x600000, 0x600000)) return {VspResult::kChipError, 0, 0};
        p.write(kBitsCommand, 4);
    }

    int status = p.wait();
    p.write(kIrqMask, 0x24);
    if (status < 0 || (status & kStatusChipError)) {
        p.write(kIrqClear, 0x1ff);
        p.write(kStart, 0);
        return {VspResult::kChipError, 0, static_cast<uint32_t>(status)};
    }

    const uint32_t errors = (p.read(kIrqRaw) & kRawErrors) | (status & 0x30);
    if (errors) {
        poll(kBitsState, kBitsBusy, 0);
        for (int i = 0; i < 1000 && !(p.read(kBitsState) & 0xc); i++) p.sleep(10);
    }
    uint32_t last = p.read(kLastMb);
    last = (last & 0xff) * h.sps->mbWidth + (last >> 8 & 0xff);
    p.write(kIrqClear, 0x1ff);
    p.write(kStart, 0);
    return {errors ? VspResult::kStreamError : VspResult::kDecoded, last, errors};
}

VspResult Slice::decode() {
    const uint32_t all = s.size + 3;

    p.settle();
    if (!findStart(0, all) || !findStart(3, std::max(all, 11u)) ||
        !openStream(3 | kGo, (all + 0x80) & ~3u) || !skipHeader())
        return {VspResult::kChipError, 0, 0};
    if (s.firstOfPicture) {
        p.write(kTables, s.tables >> 3);
        p.write(kFrameMode, 0x45);
    }
    writePictures();
    if (h.pps->cabac) writeContexts();
    writeSlice();
    return run();
}

}  // namespace

void vspFillTables(uint8_t* tables) {
    for (int i = 0; i < 69; i++) {
        /* 8 <= nC: six bits, of which the lower two are the trailing ones */
        const int ones = i & 3, all = i / 4 + 1;
        tables[4 * i] = i < 64 && ones <= all ? ones << 6 | all : 0;
        tables[4 * i + 1] = kTokens[2][i];
        tables[4 * i + 2] = kTokens[1][i];
        tables[4 * i + 3] = kTokens[0][i];
    }
    tables[4 * 3] = 0;              /* 000011 is "no coefficients" */
}

size_t vspMotionSize(uint32_t mbs) {
    return mbs * 0x50 + 0x400;
}

bool Vsp::take(const VspSlice& slice) {
    const uint64_t size = uint64_t(slice.header->sps->mbs()) * 256;
    /* how fast the chip has to run depends on the size of the picture */
    unsigned int level = size <= 0x12c00 ? 0 : size <= 0x65400 ? 1 : size <= 0xe1000 ? 2 : 3;

    /* The chip had to be given away inside a picture.  Only at the lowest speed
     * the edge comes out right all the same. */
    if (!slice.firstOfPicture) level = 3;
    if (!mPort->take(level)) return false;
    mTaken = true;
    mPort->write(kBusStop, 0);
    if (!poll(*mPort, kBusState, 3, 0)) return false;
    mPort->write(kBusMode, 0);
    mPort->write(kMode, 0x30828);
    mPort->write(kStart, 0);
    mPort->write(kClocks, 4);
    return true;
}

void Vsp::finish(bool broken) {
    if (!mTaken) return;
    if (broken) {
        mPort->write(kStop, 1);
        mPort->sleep(1);
    }
    poll(*mPort, kEndState, 2, 0);
    poll(*mPort, kEndState, 4, 0);
    mPort->reset();
    mPort->give();
    mTaken = false;
    /* the vendor gives it time to recover */
    if (broken) mPort->sleep(20000);
}

void Vsp::rest() {
    finish(false);
}

VspResult Vsp::decode(const VspSlice& slice) {
    VspResult result = {VspResult::kChipError, 0, 0};

    if (mTaken || take(slice)) result = Slice(*mPort, slice).decode();
    if (result.state != VspResult::kDecoded) finish(true);
    return result;
}

}  // namespace sprd
