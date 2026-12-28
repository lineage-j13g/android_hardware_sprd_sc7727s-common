/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Headers.h"

#include <stdlib.h>
#include <string.h>

#include <algorithm>

#include "Bits.h"

namespace sprd {

namespace {

constexpr uint32_t kMaxSide = 128;      /* in macroblocks: the chip has 7 bits for the place */
constexpr size_t kMostHeader = 1536;    /* enough for the longest slice header */

/* position in a block, row by row, of the coefficients as they are sent */
const uint8_t kZigzag4[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
const uint8_t kZigzag8[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/* tables 7-3 and 7-4, in the order in which they would be sent */
const uint8_t kDefault4[2][16] = {
    {6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42},
    {10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34},
};
const uint8_t kDefault8[2][64] = {
    {6,  10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23, 23, 23, 23, 23, 23, 25,
     25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31,
     31, 31, 31, 31, 31, 33, 33, 33, 33, 33, 36, 36, 36, 36, 38, 38, 38, 40, 40, 42},
    {9,  13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21, 21, 21, 21, 21, 21, 22,
     22, 22, 22, 22, 22, 22, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27,
     27, 27, 27, 27, 27, 28, 28, 28, 28, 28, 30, 30, 30, 30, 32, 32, 32, 33, 33, 35},
};

void place(uint8_t* to, const uint8_t* sent, const uint8_t* zigzag, int count) {
    for (int i = 0; i < count; i++) to[zigzag[i]] = sent[i];
}

/*
 * 7.3.2.1.1.1.  "above" holds the lists of the SPS while a PPS is read; without
 * it a missing first list means the default.  (Fall-back rules A and B.)
 */
void readScaling(Bits& in, ScalingLists* lists, const ScalingLists* above, int count) {
    for (int i = 0; i < 8; i++) {
        const bool big = i >= 6;
        const int size = big ? 64 : 16;
        const int kind = big ? i - 6 : i / 3;
        const uint8_t* zigzag = big ? kZigzag8 : kZigzag4;
        const uint8_t* standard = big ? kDefault8[kind] : kDefault4[kind];
        uint8_t* to = big ? lists->eight[i - 6] : lists->four[i];
        uint8_t sent[64];

        if (i >= count || !in.flag()) {
            if (!big && i % 3)
                memcpy(to, lists->four[i - 1], size);
            else if (above)
                memcpy(to, big ? above->eight[i - 6] : above->four[i], size);
            else
                place(to, standard, zigzag, size);
            continue;
        }

        int last = 8, next = 8;
        bool useDefault = false;
        for (int j = 0; j < size; j++) {
            if (next) {
                next = (last + in.se()) & 255;
                useDefault = !j && !next;
            }
            if (next) last = next;
            sent[j] = last;
        }
        place(to, useDefault ? standard : sent, zigzag, size);
    }
}

void skipHrd(Bits& in) {
    uint32_t count = in.ue() + 1;

    in.u(8);
    for (uint32_t i = 0; i < count && in.ok(); i++) {
        in.ue();
        in.ue();
        in.u(1);
    }
    in.u(20);
}

/* Annex E; only what decoding needs is kept */
void readVui(Bits& in, Sps* sps) {
    if (in.flag() && in.u(8) == 255) in.u(32);      /* shape of the pixels */
    if (in.flag()) in.u(1);                         /* overscan */
    if (in.flag()) {                                /* kind of signal */
        in.u(4);
        if (in.flag()) in.u(24);
    }
    if (in.flag()) {                                /* place of the chroma samples */
        in.ue();
        in.ue();
    }
    if (in.flag()) {                                /* timing */
        in.u(32);
        in.u(32);
        in.u(1);
    }
    bool nalHrd = in.flag();
    if (nalHrd) skipHrd(in);
    bool vclHrd = in.flag();
    if (vclHrd) skipHrd(in);
    if (nalHrd || vclHrd) in.u(1);
    in.u(1);
    if (!in.flag()) return;
    in.u(1);
    in.ue();
    in.ue();
    in.ue();
    in.ue();
    uint32_t reorder = in.ue();
    uint32_t buffering = in.ue();
    if (!in.ok() || reorder > buffering || buffering > 16) return;
    sps->reorder = reorder;
    sps->buffering = buffering;
}

bool readWeights(Bits& in, SliceHeader* slice) {
    slice->lumaShift = in.ue();
    slice->chromaShift = in.ue();
    if (slice->lumaShift > 7 || slice->chromaShift > 7) return false;

    for (int list = 0; list < (slice->type == SliceHeader::kB ? 2 : 1); list++) {
        for (uint32_t i = 0; i < slice->refs[list]; i++) {
            Weight& w = slice->weights[list][i];
            for (int c = 0; c < 3; c++) {
                w.scale[c] = 1 << (c ? slice->chromaShift : slice->lumaShift);
                w.offset[c] = 0;
            }
            if (in.flag()) {
                w.scale[0] = in.se();
                w.offset[0] = in.se();
            }
            if (in.flag()) {
                for (int c = 1; c < 3; c++) {
                    w.scale[c] = in.se();
                    w.offset[c] = in.se();
                }
            }
        }
    }
    return in.ok();
}

}  // namespace

uint32_t Sps::levelPictures() const {
    static const struct {
        uint8_t level;
        uint32_t mbs;
    } kLevels[] = {
        {10, 396},   {11, 900},   {20, 2376},  {21, 4752},   {30, 8100},   {31, 18000},
        {32, 20480}, {41, 32768}, {42, 34816}, {50, 110400}, {52, 184320}, {255, 696320},
    };
    uint32_t most = 396;

    /* level 1b has a mark of its own in the older profiles */
    if (!(level == 11 && (constraints & 0x10) && profile < 100))
        for (const auto& l : kLevels)
            if (level <= l.level) {
                most = l.mbs;
                break;
            }
    return std::min(std::max(most / mbs(), 1u), 16u);
}

Result Headers::readSps(const uint8_t* data, size_t size) {
    if (size < 4) return kBroken;
    Bits in(data + 1, size - 1);
    std::shared_ptr<Sps> sps = std::make_shared<Sps>();

    sps->profile = in.u(8);
    sps->constraints = in.u(8);
    sps->level = in.u(8);
    sps->id = in.ue();
    if (!in.ok() || sps->id > 31) return kBroken;

    switch (sps->profile) {
        case 66:
        case 77:
            break;
        case 100:
            if (in.ue() != 1) return kUnsupported;                  /* not 4:2:0 */
            if (in.ue() != 0 || in.ue() != 0) return kUnsupported;  /* more than 8 bits */
            in.u(1);
            sps->hasScaling = in.flag();
            if (sps->hasScaling) readScaling(in, &sps->scaling, nullptr, 8);
            break;
        default:
            return kUnsupported;
    }

    sps->frameNumBits = in.ue() + 4;
    sps->pocType = in.ue();
    if (sps->frameNumBits > 16 || sps->pocType > 2) return kBroken;
    if (sps->pocType == 0) {
        sps->pocBits = in.ue() + 4;
        if (sps->pocBits > 16) return kBroken;
    } else if (sps->pocType == 1) {
        sps->deltaPocAlwaysZero = in.flag();
        sps->offsetForNonRef = in.se();
        sps->offsetForBottom = in.se();
        uint32_t count = in.ue();
        if (count > 255) return kBroken;
        for (uint32_t i = 0; i < count; i++) sps->offsetForRef.push_back(in.se());
    }

    sps->references = in.ue();
    sps->gapsAllowed = in.flag();
    sps->mbWidth = in.ue() + 1;
    sps->mbHeight = in.ue() + 1;
    bool framesOnly = in.flag();
    if (!in.ok() || sps->references > 16) return kBroken;
    if (!framesOnly) return kUnsupported;                           /* interlaced */
    if (sps->mbWidth > kMaxSide || sps->mbHeight > kMaxSide) return kUnsupported;
    sps->direct8x8 = in.flag();

    uint32_t width = sps->mbWidth * 16, height = sps->mbHeight * 16;
    sps->cropWidth = width;
    sps->cropHeight = height;
    if (in.flag()) {
        uint32_t left = in.ue(), right = in.ue(), top = in.ue(), bottom = in.ue();
        if (left <= width && right <= width && top <= height && bottom <= height &&
            2 * (left + right) < width && 2 * (top + bottom) < height) {
            sps->cropLeft = 2 * left;
            sps->cropTop = 2 * top;
            sps->cropWidth = width - 2 * (left + right);
            sps->cropHeight = height - 2 * (top + bottom);
        }
    }
    bool hasVui = in.flag();
    if (!in.ok()) return kBroken;
    if (hasVui) readVui(in, sps.get());

    /* sent again and again for those who tune in; only a change matters */
    std::vector<uint8_t>& known = mSpsData[sps->id];
    if (mSps[sps->id] && known.size() == size && !memcmp(known.data(), data, size)) return kOk;
    known.assign(data, data + size);
    mSps[sps->id] = sps;
    for (int i = 0; i < 256; i++) {
        Result ignored;
        if (mPpsData[i].empty()) continue;
        if (mPps[i] && mPps[i]->spsId != sps->id) continue;
        mPps[i] = parsePps(mPpsData[i].data(), mPpsData[i].size(), &ignored);
    }
    return kOk;
}

std::shared_ptr<const Pps> Headers::parsePps(const uint8_t* data, size_t size,
                                             Result* result) const {
    Bits in(data + 1, size - 1);
    std::shared_ptr<Pps> pps = std::make_shared<Pps>();

    *result = kBroken;
    pps->id = in.ue();
    pps->spsId = in.ue();
    if (!in.ok() || pps->id > 255 || pps->spsId > 31) return nullptr;
    const Sps* sps = mSps[pps->spsId].get();
    pps->cabac = in.flag();
    pps->pocPresent = in.flag();
    if (in.ue()) {
        /* groups of slices: the chip has no map for them */
        *result = kUnsupported;
        return nullptr;
    }
    pps->refs[0] = in.ue() + 1;
    pps->refs[1] = in.ue() + 1;
    pps->weightedP = in.flag();
    pps->weightedB = in.u(2);
    pps->qp = 26 + in.se();
    in.se();
    pps->chromaQpOffset[0] = pps->chromaQpOffset[1] = in.se();
    pps->deblockingPresent = in.flag();
    pps->constrainedIntra = in.flag();
    pps->redundantPresent = in.flag();
    if (!in.ok() || pps->refs[0] > 16 || pps->refs[1] > 16 || pps->weightedB > 2) return nullptr;

    if (sps && sps->hasScaling) {
        pps->hasScaling = true;
        pps->scaling = sps->scaling;
    }
    if (in.more()) {
        pps->transform8x8 = in.flag();
        if (in.flag()) {
            readScaling(in, &pps->scaling, pps->hasScaling ? &sps->scaling : nullptr,
                        pps->transform8x8 ? 8 : 6);
            pps->hasScaling = true;
        }
        pps->chromaQpOffset[1] = in.se();
        if (!in.ok()) return nullptr;
    }
    *result = kOk;
    return pps;
}

Result Headers::readPps(const uint8_t* data, size_t size) {
    Result result = kBroken;

    if (size < 2) return kBroken;
    std::shared_ptr<const Pps> pps = parsePps(data, size, &result);
    if (!pps) return result;
    mPpsData[pps->id].assign(data, data + size);
    mPps[pps->id] = pps;
    return kOk;
}

Result Headers::readSlice(const uint8_t* data, size_t size, SliceHeader* slice) const {
    if (size < 2) return kBroken;
    Bits in(data, size, kMostHeader);

    in.u(1);
    slice->refIdc = in.u(2);
    slice->idr = in.u(5) == kUnitIdrSlice;
    slice->firstMb = in.ue();
    uint32_t type = in.ue();
    uint32_t id = in.ue();
    if (!in.ok() || type > 9 || id > 255 || !mPps[id]) return kBroken;
    if (type % 5 > 2) return kUnsupported;                          /* SP, SI */
    slice->type = static_cast<SliceHeader::Type>(type % 5);
    slice->pps = mPps[id];
    slice->sps = mSps[slice->pps->spsId];
    if (!slice->sps) return kBroken;
    const Sps& sps = *slice->sps;
    const Pps& pps = *slice->pps;
    if (slice->firstMb >= sps.mbs()) return kBroken;
    if (slice->idr && (slice->type != SliceHeader::kI || !slice->refIdc)) return kBroken;

    slice->frameNum = in.u(sps.frameNumBits);
    if (slice->idr) slice->idrId = in.ue();
    if (sps.pocType == 0) {
        slice->pocLsb = in.u(sps.pocBits);
        if (pps.pocPresent) slice->deltaPocBottom = in.se();
    } else if (sps.pocType == 1 && !sps.deltaPocAlwaysZero) {
        slice->deltaPoc[0] = in.se();
        if (pps.pocPresent) slice->deltaPoc[1] = in.se();
    }
    if (pps.redundantPresent) slice->redundant = in.ue();
    if (slice->type == SliceHeader::kB) slice->spatialDirect = in.flag();

    if (slice->type != SliceHeader::kI) {
        slice->refs[0] = pps.refs[0];
        if (slice->type == SliceHeader::kB) slice->refs[1] = pps.refs[1];
        if (in.flag()) {
            slice->refs[0] = in.ue() + 1;
            if (slice->type == SliceHeader::kB) slice->refs[1] = in.ue() + 1;
        }
        if (slice->refs[0] > 16 || slice->refs[1] > 16) return kBroken;

        for (int list = 0; list < (slice->type == SliceHeader::kB ? 2 : 1); list++) {
            if (!in.flag()) continue;
            for (;;) {
                uint32_t what = in.ue();
                if (!in.ok() || what > 3 || slice->reorder[list].size() > 32) return kBroken;
                if (what == 3) break;
                slice->reorder[list].push_back({static_cast<uint8_t>(what), in.ue()});
            }
        }
        if (slice->type == SliceHeader::kP ? pps.weightedP : pps.weightedB == 1)
            if (!readWeights(in, slice)) return kBroken;
    }

    if (slice->refIdc) {
        if (slice->idr) {
            in.u(1);
            slice->longTermIdr = in.flag();
        } else {
            slice->adaptiveMarking = in.flag();
            while (slice->adaptiveMarking) {
                Marking m = {static_cast<uint8_t>(in.ue()), 0, 0};
                if (!in.ok() || m.what > 6 || slice->marking.size() > 64) return kBroken;
                if (!m.what) break;
                if (m.what != 5) m.first = in.ue();
                if (m.what == 3) m.second = in.ue();
                slice->marking.push_back(m);
            }
        }
    }
    if (pps.cabac && slice->type != SliceHeader::kI) slice->cabacInit = in.ue();
    slice->qp = pps.qp + in.se();
    if (pps.deblockingPresent) {
        slice->noDeblocking = in.ue();
        if (slice->noDeblocking != 1) {
            slice->alphaOffset = 2 * in.se();
            slice->betaOffset = 2 * in.se();
        }
    }
    if (!in.ok() || slice->cabacInit > 2 || slice->qp < 0 || slice->qp > 51 ||
        slice->noDeblocking > 2 || abs(slice->alphaOffset) > 12 || abs(slice->betaOffset) > 12)
        return kBroken;
    slice->bits = in.position();
    return kOk;
}

bool SliceHeader::resetsPictures() const {
    return std::any_of(marking.begin(), marking.end(), [](const Marking& m) { return m.what == 5; });
}

bool SliceHeader::startsPictureAfter(const SliceHeader& p) const {
    return frameNum != p.frameNum || pps->id != p.pps->id || sps != p.sps ||
           !refIdc != !p.refIdc || idr != p.idr || (idr && idrId != p.idrId) ||
           pocLsb != p.pocLsb || deltaPocBottom != p.deltaPocBottom ||
           deltaPoc[0] != p.deltaPoc[0] || deltaPoc[1] != p.deltaPoc[1];
}

}  // namespace sprd
