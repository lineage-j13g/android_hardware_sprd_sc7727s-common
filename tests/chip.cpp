/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Looks for the reason of wrong pictures from the codec chip: decodes a file
 * with our decoder, without Android around it, in several ways, and shows where
 * the pictures differ from the ones of the software decoder.
 */

#include "chip.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <memory>
#include <vector>

#include <utils/SystemClock.h>

#include "../omx/DmaBuffer.h"
#include "../omx/VspDevice.h"
#include "../omx/avc/Decoder.h"

using namespace android;

namespace {

struct Way {
    const char* name;
    bool cached;                /* the pictures' memory */
    int level;                  /* speed of the chip, -1: by size */
    unsigned int pause;         /* us between "done" and switching it off */
    size_t guard;               /* bytes behind each buffer that nobody may touch */
    bool apart;                 /* gives the chip away after each slice */
};

const Way kWays[] = {
        {"as in Android", true, -1, 0, 0, false},
        {"once more", true, -1, 0, 0, false},
        {"uncached, guarded", false, -1, 0, 65536, false},
        {"fastest", true, 0, 0, 0, false},
        /* off between the slices of a picture, as when an app sends them one by one */
        {"slices apart", true, -1, 0, 0, true},
        /* the mistake until 2026-12-29; expected to fail if there is more than one slice */
        {"slices apart, fastest", true, 0, 0, 0, true},
};

constexpr uint8_t kPattern = 0xa5;

/* passes everything on and keeps count */
class Port : public sprd::VspPort {
  public:
    explicit Port(const Way& way) : mWay(way) {}
    bool ready() const { return mChip.ready(); }

    bool take(unsigned int level) override {
        mLevel = level;
        return mChip.take(mWay.level < 0 ? level : mWay.level);
    }
    void give() override { mChip.give(); }
    void reset() override { mChip.reset(); }
    uint32_t read(uint32_t reg) override { return mChip.read(reg); }
    void write(uint32_t reg, uint32_t value) override { mChip.write(reg, value); }
    void settle() override { mChip.settle(); }
    int wait() override {
        const int64_t start = elapsedRealtimeNano();
        const int status = mChip.wait();
        mLongest = std::max(mLongest, elapsedRealtimeNano() - start);
        const uint32_t first = mChip.read(0x1100), idle = mChip.read(0x101c);
        if (mWay.pause) usleep(mWay.pause);
        /* does anything still go on after "done"? */
        if (mChip.read(0x1100) != first) mMoved++;
        if (idle & 6) mBusy++;
        mStatus[status]++;
        return status;
    }
    void sleep(unsigned int us) override { mChip.sleep(us); }

    std::map<int, int> mStatus;
    int64_t mLongest = 0;
    int mMoved = 0, mBusy = 0;
    unsigned int mLevel = 0;

  private:
    const Way mWay;
    VspDevice mChip;
};

class Guarded : public sprd::Memory {
  public:
    Guarded(std::unique_ptr<DmaBuffer> buffer, size_t size, size_t guard, int* touched)
        : mBuffer(std::move(buffer)), mSize(size), mGuard(guard), mTouched(touched) {
        if (!guard) return;
        mBuffer->begin(true);
        memset(data() + size, kPattern, guard);
        mBuffer->end(true);
    }
    ~Guarded() override {
        size_t last = 0;
        mBuffer->begin(false);
        for (size_t i = 0; i < mGuard; i++)
            if (data()[mSize + i] != kPattern) last = i + 1;
        mBuffer->end(false);
        if (last) {
            printf("     the chip wrote up to %zu bytes behind a buffer of %zu\n", last, mSize);
            ++*mTouched;
        }
    }
    uint8_t* data() const override { return mBuffer->data(); }
    uint32_t address() const override { return mBuffer->address(); }
    void begin(bool write) const override { mBuffer->begin(write); }
    void end(bool write) const override { mBuffer->end(write); }

  private:
    std::unique_ptr<DmaBuffer> mBuffer;
    size_t mSize, mGuard;
    int* mTouched;
};

class Buffers : public sprd::Allocator {
  public:
    explicit Buffers(const Way& way) : mWay(way), mPool(std::make_shared<DmaPool>()) {}
    bool ready() const { return mPool->ready(); }
    std::unique_ptr<sprd::Memory> allocate(size_t size, bool cached) override {
        auto b = DmaBuffer::make(mPool, size + mWay.guard, cached && mWay.cached);
        if (!b) return nullptr;
        if (mPrinted++ < 5) printf("     %zu bytes at %#x\n", size, b->address());
        return std::unique_ptr<sprd::Memory>(new Guarded(std::move(b), size, mWay.guard, &touched));
    }
    void startOver() override { mPool = std::make_shared<DmaPool>(); }

    int touched = 0;

  private:
    const Way mWay;
    std::shared_ptr<DmaPool> mPool;
    int mPrinted = 0;
};

struct Difference {
    uint32_t mbs = 0, first = 0, last = 0;
    bool luma = false, chroma = false;
    int got = 0, wanted = 0;
};

Difference compare(const sprd::Decoder::Shown& p, const std::vector<uint8_t>& right, int width,
                   int height) {
    const uint32_t mbWidth = p.sps->mbWidth, stride = mbWidth * 16;
    const uint8_t* data = p.frame->pixels->data();
    const uint8_t* chroma = data + p.sps->mbs() * 256;
    std::vector<bool> bad(p.sps->mbs());
    Difference d;

    p.frame->pixels->begin(false);
    auto check = [&](uint32_t x, uint32_t y, int got, int wanted, bool* kind) {
        if (got == wanted) return;
        if (!d.luma && !d.chroma) d.got = got, d.wanted = wanted;
        *kind = true;
        bad[y / 16 * mbWidth + x / 16] = true;
    };
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++) {
            const uint32_t px = x + p.sps->cropLeft, py = y + p.sps->cropTop;
            check(px, py, data[py * stride + px], right[y * width + x], &d.luma);
        }
    for (int plane = 0; plane < 2; plane++) {
        const uint8_t* wanted = &right[width * height + plane * (width / 2) * (height / 2)];
        for (int y = 0; y < height / 2; y++)
            for (int x = 0; x < width / 2; x++) {
                const uint32_t px = x + p.sps->cropLeft / 2, py = y + p.sps->cropTop / 2;
                check(2 * px, 2 * py, chroma[py * stride + 2 * px + plane],
                      wanted[y * (width / 2) + x], &d.chroma);
            }
    }
    p.frame->pixels->end(false);
    for (uint32_t i = 0; i < bad.size(); i++) {
        if (!bad[i]) continue;
        if (!d.mbs++) d.first = i;
        d.last = i;
    }
    return d;
}

void show(const char* when, const Difference& d, uint32_t mbWidth, size_t all) {
    printf("     %s: %u of %zu blocks wrong, from %u,%u to %u,%u,%s%s first %d instead of %d\n", when,
           d.mbs, all, d.first % mbWidth, d.first / mbWidth, d.last % mbWidth, d.last / mbWidth,
           d.luma ? " brightness" : "", d.chroma ? " color" : "", d.got, d.wanted);
}

int run(const Way& way, const std::vector<uint8_t>& stream, const Reference& right) {
    printf("  %s:\n", way.name);
    Port port(way);
    Buffers buffers(way);
    if (!port.ready() || !buffers.ready()) {
        printf("     no chip or no memory\n");
        return 1;
    }
    std::unique_ptr<sprd::Decoder> decoder(new sprd::Decoder(&port, &buffers, 3600));
    std::map<int, int> results;
    size_t shown = 0, wrong = 0, damaged = 0;
    int unit = 0, printed = 0;

    auto take = [&]() {
        sprd::Decoder::Shown p;
        while (decoder->next(&p)) {
            if (p.damaged) damaged++;
            if (shown < right.pictures.size()) {
                Difference d = compare(p, right.pictures[shown], right.width, right.height);
                if (d.mbs) {
                    wrong++;
                    if (printed++ < 2) {
                        printf("     picture %zu (decoded as number %u)%s\n", shown, p.number,
                               p.damaged ? ", known to be damaged" : "");
                        show("at once", d, p.sps->mbWidth, p.sps->mbs());
                        usleep(100000);
                        d = compare(p, right.pictures[shown], right.width, right.height);
                        show("0.1 s later", d, p.sps->mbWidth, p.sps->mbs());
                    }
                }
            }
            shown++;
        }
    };
    for (size_t i = 0; i + 3 < stream.size() && shown < right.pictures.size();) {
        if (stream[i] || stream[i + 1] || stream[i + 2] != 1) {
            i++;
            continue;
        }
        size_t end = i + 3;
        while (end + 3 <= stream.size() && (stream[end] || stream[end + 1] || stream[end + 2] > 1))
            end++;
        if (end + 3 > stream.size()) end = stream.size();
        const int64_t start = elapsedRealtime();
        const sprd::Result result = decoder->decode(&stream[i + 3], end - i - 3, unit);
        if (way.apart) decoder->rest();
        if (result != sprd::kOk && results[result]++ < 3)
            printf("     unit %d (type %d, %zu bytes): result %d after %lld ms\n", unit,
                   stream[i + 3] & 31, end - i - 3, result, (long long)(elapsedRealtime() - start));
        unit++;
        i = end;
        take();
    }
    decoder->drain();
    take();
    printf("     speed %u, longest %lld us, status", way.level < 0 ? port.mLevel : way.level,
           (long long)(port.mLongest / 1000));
    for (const auto& s : port.mStatus) printf(" %#x x %d", s.first, s.second);
    printf(", still moving %d, still writing %d\n", port.mMoved, port.mBusy);
    decoder.reset();
    const size_t count = std::min(shown, right.pictures.size());
    const bool good = !wrong && !damaged && count == right.pictures.size() && !buffers.touched;
    printf("  %s %s: %zu of %zu pictures right, %zu damaged\n", good ? "PASS" : "FAIL", way.name,
           count - wrong, right.pictures.size(), damaged);
    fflush(stdout);
    return !good;
}

}  // namespace

int testChip(const std::vector<uint8_t>& stream, const Reference& right) {
    int bad = 0;
    for (const Way& way : kWays) {
        const int failed = run(way, stream, right);
        if (&way != &kWays[5]) bad += failed;
    }
    return bad;
}
