/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Encoder.h"

#include <math.h>
#include <string.h>

#include <algorithm>

#include "VspRegisters.h"

namespace sprd {

namespace {

constexpr uint32_t kFrameNumBits = 4;
constexpr uint32_t kPocBits = 5;
/* The chip runs at its lowest speed, 76.8 MHz, as it always did for this.
 * 1280x720 with 30 pictures per second leave 711 cycles for a macroblock. */
constexpr unsigned int kSpeed = 3;

/* when the slice is done */
constexpr int kStatusDone = 1 << 1;

/* Writes headers.  The chip could do that too, but it is not worth the way. */
class BitWriter {
  public:
    void put(uint32_t value, uint32_t count) {
        while (count--) {
            mByte = mByte << 1 | (value >> count & 1);
            if (++mCount == 8) flush();
        }
    }
    void ue(uint32_t value) {
        uint32_t bits = 0;

        value++;
        while (value >> (bits + 1)) bits++;
        put(value, 2 * bits + 1);
    }
    void start(uint8_t type) {
        mZeros = 0;
        mBytes.insert(mBytes.end(), {0, 0, 0, 1, type});
    }
    void stop() {
        put(1, 1);
        while (mCount) put(0, 1);
    }
    std::vector<uint8_t> take() { return std::move(mBytes); }

  private:
    void flush() {
        if (mZeros == 2 && mByte <= 3) {
            mBytes.push_back(3);
            mZeros = 0;
        }
        mBytes.push_back(mByte);
        mZeros = mByte ? 0 : mZeros + 1;
        mByte = 0;
        mCount = 0;
    }

    std::vector<uint8_t> mBytes;
    uint8_t mByte = 0;
    uint32_t mCount = 0, mZeros = 0;
};

std::vector<uint8_t> writeHeaders(uint32_t width, uint32_t height, int level) {
    const uint32_t mbWidth = (width + 15) / 16, mbHeight = (height + 15) / 16;
    const uint32_t right = (mbWidth * 16 - width) / 2, bottom = (mbHeight * 16 - height) / 2;
    BitWriter w;

    w.start(0x67);
    w.put(66, 8);                   /* Baseline, and valid as Main too */
    w.put(0xc0, 8);
    w.put(level, 8);
    w.ue(0);
    w.ue(kFrameNumBits - 4);
    w.ue(0);                        /* order of the pictures: type 0 */
    w.ue(kPocBits - 4);
    w.ue(1);                        /* one reference */
    w.put(0, 1);
    w.ue(mbWidth - 1);
    w.ue(mbHeight - 1);
    w.put(1, 1);                    /* no interlacing */
    w.put(0, 1);
    w.put(right || bottom, 1);
    if (right || bottom) {
        w.ue(0);
        w.ue(right);
        w.ue(0);
        w.ue(bottom);
    }
    w.put(1, 1);                    /* more about the video: */
    w.put(0, 8);                    /* nothing on shape, colors, time, buffers */
    w.put(1, 1);                    /* but limits, so that decoders need not wait */
    w.put(0, 1);                    /* motion stays inside of the picture */
    w.ue(0);
    w.ue(0);
    w.ue(16);
    w.ue(16);
    w.ue(0);                        /* no picture overtakes another */
    w.ue(1);
    w.stop();

    w.start(0x68);
    w.ue(0);
    w.ue(0);
    w.put(0, 1);                    /* CAVLC */
    w.put(0, 1);
    w.ue(0);
    w.ue(0);
    w.ue(0);
    w.put(0, 3);                    /* no weights */
    w.ue(0);                        /* QP 26 */
    w.ue(0);
    w.ue(0);
    w.put(1, 1);                    /* slices tell about deblocking */
    w.put(0, 2);
    w.stop();
    return w.take();
}

/* From this QP on, blocks with little left in them are dropped.  Units unknown,
 * the numbers are the ones that the chip always got. */
uint32_t skipLimit(int qp) {
    if (qp < 30) return 0;
    if (qp < 35) return 768 / 8;
    if (qp < 38) return 1024 / 8;
    return qp < 50 ? 1280 / 8 : 1536 / 8;
}

}  // namespace

/* ---- levels: table A-1 ---- */

int lowestLevel(uint32_t mbs, uint32_t mbsPerSecond, uint32_t bitrate, int level) {
    static const struct {
        int level;
        uint32_t perSecond, mbs, kbits;
    } kLevels[] = {
            {10, 1485, 99, 64},         {11, 3000, 396, 192},       {12, 6000, 396, 384},
            {13, 11880, 396, 768},      {20, 11880, 396, 2000},     {21, 19800, 792, 4000},
            {22, 20250, 1620, 4000},    {30, 40500, 1620, 10000},   {31, 108000, 3600, 14000},
            {32, 216000, 5120, 20000},  {40, 245760, 8192, 20000},  {41, 245760, 8192, 50000},
    };

    for (const auto& l : kLevels)
        if (l.level >= level && mbs <= l.mbs && mbsPerSecond <= l.perSecond &&
            bitrate <= l.kbits * 1000)
            return l.level;
    return std::max(level, 41);
}

/* ---- bits ---- */

double RateControl::step(int qp) {
    return 0.625 * pow(2, qp / 6.0);
}

void RateControl::start(uint32_t bitrate, uint32_t rate, uint32_t mbs) {
    *this = RateControl();
    mMbs = mbs;
    mInterval = rate ? 65536.0 / rate : 1 / 30.0;
    setBitrate(bitrate);
}

void RateControl::setBitrate(uint32_t bitrate) {
    mBitrate = std::max(bitrate, 1000u);
}

/*
 * The size of a picture goes about with 1 / Qstep.  So the size of the one
 * before tells which QP brings this one to what it may have: its share by time,
 * less a part of the debt.  A key picture may have more, and P pictures pay
 * that back within about a second.
 */
int RateControl::choose(bool key, uint64_t time) {
    double interval = mInterval;

    if (!mFirst) {
        const double real = time > mTime ? (time - mTime) / 1e6 : 0;
        /* times can be missing or jump */
        if (real > 0.002 && real < 1) interval = real;
        mDebt -= mBitrate * interval;
        /* silence is not saved for later: half a second at most */
        mDebt = std::max(mDebt, -mBitrate / 2);
    }
    mTime = time;
    mKey = key;

    Kind& kind = mKinds[key];
    double qp;
    if (!kind.bits) {
        const Kind& other = mKinds[!key];
        if (other.bits) {
            qp = other.qp + (key ? -2 : 2);
        } else {
            /* the first picture: by bits for each pixel, as if it were small */
            const double share = mBitrate * mInterval / (mMbs * 256.0);
            qp = 28 - 6 * log2(share / 0.08) * 0.75;
        }
    } else {
        const double part = key ? 5 : 1;
        double may = mBitrate * interval * part - mDebt * std::min(1.0, 2 * interval) * part;
        may = std::max(may, mBitrate * interval * part / 5);
        qp = 6 * log2(kind.bits / may / 0.625);
        /* pictures shall not flicker */
        qp = std::max(qp, kind.qp - (key ? 6.0 : 2.0));
        /* unless the scene has changed: then they would cost too much */
        qp = std::min(qp, kind.qp + (key || qp > kind.qp + 8 ? 6.0 : 2.0));
        /* what is seen for a long time shall not be much worse than its neighbors */
        if (key && mKinds[0].bits) qp = std::min(qp, mKinds[0].qp + 2.0);
    }
    mFirst = false;
    kind.qp = std::min(std::max(static_cast<int>(lrint(qp)), kMinQp), kMaxQp);
    return kind.qp;
}

void RateControl::done(size_t bits) {
    Kind& kind = mKinds[mKey];
    const double now = std::max<double>(bits, mMbs / 4.0) * step(kind.qp);

    /* rises at once, falls slowly */
    kind.bits = now > kind.bits ? now : (kind.bits + now) / 2;
    mDebt += bits;
}

/* ---- pictures ---- */

Encoder::Encoder(VspPort* port, Allocator* allocator, std::vector<uint8_t> program)
    : mPort(port), mAllocator(allocator), mProgramBytes(std::move(program)) {}

Result Encoder::start(uint32_t width, uint32_t height, uint32_t bitrate, uint32_t rate,
                      int level) {
    if (mProgramBytes.size() != kEncoderProgramSize || width < 32 || height < 32 || width > 1920 ||
        height > 1920 || (width | height) & 1)
        return kUnsupported;
    mMbWidth = (width + 15) / 16;
    mMbHeight = (height + 15) / 16;
    const uint32_t mbs = mMbWidth * mMbHeight;
    if (mbs > 8160) return kUnsupported;

    mHasReference = false;
    mFrameNum = mIdrId = 0;
    mAllocator->startOver();
    mProgram = mAllocator->allocate(kEncoderProgramSize, false);
    /* a picture that does not get smaller at all, and some room */
    mOutSize = mbs * 400 + 4096;
    mOut = mAllocator->allocate(mOutSize, true);
    for (Picture& p : mPictures) p.pixels = mAllocator->allocate(mbs * 384, true);
    if (!mProgram || !mOut || !mPictures[0].pixels || !mPictures[1].pixels) return kNoMemory;
    memcpy(mProgram->data(), mProgramBytes.data(), kEncoderProgramSize);

    mHeaders = writeHeaders(width, height,
                            lowestLevel(mbs, uint64_t(mbs) * rate / 65536, bitrate, level));
    return kOk;
}

bool Encoder::putBits(uint32_t value, uint32_t count) {
    if (!vspPoll(*mPort, kBitsReady, 1, 1)) return false;
    mPort->write(kBitsCommand, count << 24);
    mPort->write(kBitsWrite, value);
    return true;
}

bool Encoder::putUe(uint32_t value) {
    uint32_t bits = 0;

    value++;
    while (value >> (bits + 1)) bits++;
    return putBits(value, 2 * bits + 1);
}

bool Encoder::putSe(int32_t value) {
    return putUe(value > 0 ? 2 * value - 1 : -2 * value);
}

/* 7.3.3.  The chip goes on behind it with the macroblocks. */
bool Encoder::writeHeader(bool key, int qp) {
    /* Zeros here would count when the chip looks where a 3 has to go in
     * between.  The CPU puts the start code there later. */
    return putBits(0xffff, 16) && putBits(0xffff, 16) && putBits(key ? 0x65 : 0x41, 8) &&
           putUe(0) && putUe(key ? 7 : 5) && putUe(0) && putBits(mFrameNum & ((1 << kFrameNumBits) - 1), kFrameNumBits) &&
           (!key || putUe(mIdrId)) &&
           putBits(mPictures[mCurrent].poc, kPocBits) &&
           /* P: one reference, in the usual order */
           (key || (putBits(1, 1) && putUe(0) && putBits(0, 1))) &&
           /* how long the picture is kept: nothing special */
           putBits(0, 1) && (!key || putBits(0, 1)) &&
           putSe(qp - 26) && putUe(0) && putSe(0) && putSe(0);
}

void Encoder::writePicture(const Source& source, bool key, int qp) {
    const uint32_t mbs = mMbWidth * mMbHeight;
    const Picture &to = mPictures[mCurrent], &from = mPictures[!mCurrent];
    VspPort& p = *mPort;

    p.write(kMode, 0x30828);
    p.write(kEncoderMode, 0);
    p.write(kClocks, 0x14);
    p.write(kStart, 0);
    p.write(kPictureSize, mMbWidth | mMbHeight << 8 | (source.stride >> 3) << 16);
    p.write(kSliceType, (key ? 0 : 1) | (mbs & 0x1fff) << 3 | uint32_t(qp) << 25 | kGo);
    p.write(kSliceSize, skipLimit(qp) | (mMbWidth > 80 ? 0x1e71800 : 0x1ff3800) |
                            uint32_t(qp) << 25 | kGo);
    p.write(kSlicePlace, (mbs - 1) / mMbWidth);
    p.write(kSliceTools, 0);
    p.write(kSliceRefs, 0);
    p.write(kPoc, to.poc);
    p.write(kSlots, 0);
    p.write(kRefPoc, 0);                /* the chip never got the right one, and does not mind */
    p.write(kSourceLuma, source.luma >> 3);
    p.write(kSourceChroma, source.chroma >> 3);
    p.write(kLuma, to.pixels->address() >> 3);
    p.write(kChroma, (to.pixels->address() + mbs * 256) >> 3);
    p.write(kRefLuma, from.pixels->address() >> 3);
    p.write(kRefChroma, (from.pixels->address() + mbs * 256) >> 3);
    p.write(kTables, mProgram->address() >> 3);
    p.write(kFrameMode, 300);
}

bool Encoder::run(uint32_t* bits) {
    mPort->write(kBusMode, 4);
    mPort->write(kIrqMask, 0x22);
    mPort->write(kStart, 1);
    /* bit 3: load the program, which belongs to the first slice of a picture */
    mPort->write(kStartMode, 0xd);

    const int status = mPort->wait();
    if (status < 0 || (!(status & kStatusDone) && !(mPort->read(kIrqRaw) & kStatusDone)))
        return false;
    if (!vspPoll(*mPort, kBitsState, kBitsBusy, 0)) return false;
    mPort->write(kBitsCommand, 2);      /* write out what is left */
    if (!vspPoll(*mPort, kBitsState, kGo, kGo) || !vspPoll(*mPort, kEndState, 2, 0) ||
        !vspPoll(*mPort, kIrqRaw, 4, 4))
        return false;
    mPort->write(kIrqClear, 0x1ff);
    *bits = mPort->read(kBitsPosition) + mPort->read(kBitsPrevented) * 8;
    return true;
}

void Encoder::give(bool broken) {
    if (broken) {
        mPort->write(kStop, 1);
        mPort->sleep(1);
    }
    vspPoll(*mPort, kEndState, 2, 0);
    vspPoll(*mPort, kEndState, 4, 0);
    mPort->reset();
    mPort->give();
    if (broken) mPort->sleep(20000);
}

Result Encoder::encode(const Source& source, bool key, int qp) {
    uint32_t bits = 0;

    mSize = 0;
    if (!mOut) return kUnsupported;
    if (source.stride & 7 || (source.luma | source.chroma) & 7 || source.stride < mMbWidth * 16 - 15)
        return kUnsupported;
    if (!mHasReference) key = true;
    if (key) mFrameNum = 0;
    mPictures[mCurrent].poc = 2 * mFrameNum & ((1 << kPocBits) - 1);

    if (!mPort->take(kSpeed)) return kNoHardware;
    mPort->write(kBusStop, 0);
    bool good = vspPoll(*mPort, kBusState, 3, 0);
    if (good) {
        mPort->settle();
        mPort->write(kBusMode, 0);
        writePicture(source, key, qp);
        mPort->write(kStreamStart, mOut->address() >> 3);
        mPort->write(kBitsCommand, 4);
        mPort->write(kBitsSize, (mOutSize & 0x3ffffffc) | kGo);
        mPort->write(kBitsOffset, 0);
        good = writeHeader(key, qp) && run(&bits);
    }
    give(!good);
    if (!good || bits < 48 || bits > 8 * mOutSize) {
        mHasReference = false;          /* nobody knows what is in there now */
        return kNoHardware;
    }

    mOut->begin(true);
    memcpy(mOut->data(), "\0\0\0\1", 4);
    mSize = (bits + 7) / 8;
    while (mSize && !mOut->data()[mSize - 1]) mSize--;
    mOut->end(true);

    mIsKey = key;
    mHasReference = true;
    mCurrent = !mCurrent;
    mFrameNum = (mFrameNum + 1) & ((1 << 16) - 1);
    if (key) mIdrId = (mIdrId + 1) & 0xffff;
    return kOk;
}

}  // namespace sprd
