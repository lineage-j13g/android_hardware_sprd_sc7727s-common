/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_OMX_AVC_ENCODER_H_
#define SPRD_OMX_AVC_ENCODER_H_

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <vector>

#include "Decoder.h"
#include "Vsp.h"

namespace sprd {

/* What the chip loads to encode: tables for CAVLC and a small program.  It
 * comes from the phone's firmware, see docs/video-encoder.md. */
constexpr size_t kEncoderProgramSize = 3248;

/* How to measure out the bits: one QP for each picture */
class RateControl {
  public:
    static constexpr int kMinQp = 16, kMaxQp = 40;

    /* bits per second, pictures per second * 65536 */
    void start(uint32_t bitrate, uint32_t rate, uint32_t mbs);
    void setBitrate(uint32_t bitrate);
    /* "time" in us: what a picture may cost depends on how long it is shown */
    int choose(bool key, uint64_t time);
    void done(size_t bits);
    /* bits that are above (or below) what the bitrate allows so far */
    double debt() const { return mDebt; }

  private:
    struct Kind {
        double bits = 0;            /* of a picture at Qstep 1, as far as known */
        int qp = 0;
    };
    static double step(int qp);

    double mBitrate = 0, mInterval = 0, mDebt = 0;
    uint32_t mMbs = 0;
    uint64_t mTime = 0;
    bool mFirst = true, mKey = false;
    Kind mKinds[2];                 /* P, I */
};

/*
 * H.264 on Spreadtrum's codec: Baseline profile, one slice for each picture,
 * one reference, one QP per picture.
 */
class Encoder {
  public:
    struct Source {                 /* as the chip sees it */
        uint32_t luma, chroma;      /* chroma: Cb and Cr in turn */
        uint32_t stride;            /* bytes per row, a multiple of 8 */
    };

    Encoder(VspPort* port, Allocator* allocator, std::vector<uint8_t> program);

    /* The size in pixels, even numbers.  "level" is the lowest to write into
     * the headers, 10 * the level's number. */
    Result start(uint32_t width, uint32_t height, uint32_t bitrate, uint32_t rate, int level);
    /* sequence and picture parameters, each with a start code */
    const std::vector<uint8_t>& headers() const { return mHeaders; }

    Result encode(const Source& source, bool key, int qp);
    /* the unit with its start code, until the next picture */
    const uint8_t* data() const { return mOut->data(); }
    size_t size() const { return mSize; }
    bool isKey() const { return mIsKey; }

  private:
    struct Picture {
        std::unique_ptr<Memory> pixels;
        int32_t poc = 0;
    };

    bool putBits(uint32_t value, uint32_t count);
    bool putUe(uint32_t value);
    bool putSe(int32_t value);
    bool writeHeader(bool key, int qp);
    void writePicture(const Source& source, bool key, int qp);
    bool run(uint32_t* bits);
    void give(bool broken);

    VspPort* mPort;
    Allocator* mAllocator;
    std::vector<uint8_t> mProgramBytes, mHeaders;
    std::unique_ptr<Memory> mProgram, mOut;
    Picture mPictures[2];
    size_t mOutSize = 0, mSize = 0;
    uint32_t mMbWidth = 0, mMbHeight = 0;
    uint32_t mCurrent = 0;          /* of mPictures */
    uint32_t mFrameNum = 0, mIdrId = 0;
    bool mHasReference = false, mIsKey = false;
};

/* the lowest level that allows this, at least "level" */
int lowestLevel(uint32_t mbs, uint32_t mbsPerSecond, uint32_t bitrate, int level);

}  // namespace sprd

#endif
