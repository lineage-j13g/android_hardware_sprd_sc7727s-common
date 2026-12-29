/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_OMX_AVC_DECODER_CORE_H_
#define SPRD_OMX_AVC_DECODER_CORE_H_

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <memory>
#include <vector>

#include "Headers.h"
#include "Vsp.h"

namespace sprd {

/* Contiguous memory that the chip can reach */
class Memory {
  public:
    virtual ~Memory() {}
    virtual uint8_t* data() const = 0;
    virtual uint32_t address() const = 0;
    /* around every access by the CPU */
    virtual void begin(bool write) const = 0;
    virtual void end(bool write) const = 0;
};

class Allocator {
  public:
    virtual ~Allocator() {}
    virtual std::unique_ptr<Memory> allocate(size_t size, bool cached) = 0;
    /* the size of the pictures changes, and all memory so far is given back soon */
    virtual void startOver() {}
};

/*
 * H.264, frame pictures with 4:2:0 and 8 bits, on Spreadtrum's codec.  This
 * part does everything but the macroblocks: it reads the headers, keeps the
 * reference pictures and brings the pictures into the order for the screen.
 */
class Decoder {
  public:
    struct Frame {
        std::unique_ptr<Memory> pixels;     /* Y, then CbCr, rows of 16 * mbWidth */
        std::unique_ptr<Memory> motion;
    };

    struct Shown {
        std::shared_ptr<const Sps> sps;
        std::shared_ptr<const Frame> frame;
        uint64_t time;
        uint32_t number;        /* in the order of decoding, counts every picture */
        bool damaged;
    };

    Decoder(VspPort* port, Allocator* allocator, uint32_t maxMbs);

    /* One unit without its start code.  kBroken is no reason to stop. */
    Result decode(const uint8_t* unit, size_t size, uint64_t time);
    /* the next picture for the screen, if there is one */
    bool next(Shown* shown);
    /* the end of the stream: gives out all that is left */
    void drain();
    /* Nothing follows for the moment: lets others have the chip.  Not needed
     * when the last picture was complete. */
    void rest() { mVsp.rest(); }
    /* before a jump in the stream: forgets all pictures, but not the headers */
    void forget();

  private:
    enum class Ref { kNone, kShort, kLong };

    struct Picture {
        std::shared_ptr<const Sps> sps;
        std::shared_ptr<Frame> frame;
        uint8_t slot = 0;
        Ref ref = Ref::kNone;
        bool waiting = false;       /* for the screen */
        bool real = true;           /* false: stands for one that never came */
        bool damaged = false;
        uint32_t frameNum = 0;
        int32_t picNum = 0;         /* short term */
        uint32_t longIndex = 0;
        int32_t poc = 0;
        uint64_t time = 0;
        uint32_t number = 0;
    };
    using PicturePtr = std::shared_ptr<Picture>;
    using List = std::vector<PicturePtr>;

    Result decodeSlice(const uint8_t* unit, size_t size, uint64_t time);
    Result startPicture(const SliceHeader& slice, uint64_t time);
    Result useSps(const SliceHeader& slice);
    void finishPicture();
    void fillGap(const SliceHeader& slice);
    int32_t countPoc(const SliceHeader& slice, bool isRef);
    std::shared_ptr<Frame> newFrame();
    uint8_t freeSlot() const;

    void numberPictures(uint32_t frameNum);
    void makeLists(const SliceHeader& slice, List lists[2]) const;
    void reorderList(const SliceHeader& slice, const std::vector<Reorder>& commands,
                     List* list) const;
    PicturePtr find(Ref kind, int32_t number) const;
    PicturePtr newestRef() const;

    void mark(const SliceHeader& slice);
    void slideWindow();
    void keep(const PicturePtr& picture);
    void showFirst();
    void showAll();
    void clean();
    void hideDamage();

    Vsp mVsp;
    Allocator* mAllocator;
    uint32_t mMaxMbs;
    std::unique_ptr<Memory> mTables, mStream;
    size_t mStreamSize = 0, mStreamUsed = 0;

    Headers mHeaders;
    std::shared_ptr<const Sps> mSps;
    std::vector<std::shared_ptr<Frame>> mFrames;
    std::vector<PicturePtr> mKept;
    std::deque<Shown> mShown;
    uint32_t mReorder = 0;          /* so many pictures wait for ones to overtake them */
    uint32_t mRoom = 1;             /* so many pictures are kept at most */
    uint32_t mNumber = 0;
    int32_t mLastShownPoc = INT32_MIN;

    bool mNeedsKey = true;
    int32_t mFirstPoc = INT32_MIN;  /* what comes before cannot be decoded */

    PicturePtr mCurrent;
    SliceHeader mSlice;             /* the latest of the current picture */
    uint32_t mSlices = 0;
    bool mFinished = false;         /* mSlice is of a picture that is complete */
    std::vector<bool> mDone;        /* macroblocks */
    uint32_t mDoneCount = 0;
    int mChipErrors = 0;

    /* 8.2.1 and 7.4.3: from the picture before */
    uint32_t mRefFrameNum = 0;
    uint32_t mFrameNum = 0;
    uint32_t mFrameNumOffset = 0;
    int32_t mPocMsb = 0;
    uint32_t mPocLsb = 0;
    /* of the current one */
    int32_t mNewPocMsb = 0;
    int32_t mNewTopPoc = 0;
    uint32_t mNewFrameNumOffset = 0;
};

}  // namespace sprd

#endif
