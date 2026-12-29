/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Decoder.h"

#include <string.h>

#include <algorithm>

namespace sprd {

namespace {

constexpr size_t kMostFrames = 22;      /* 16 references and what is on the way */
constexpr int kMostChipErrors = 8;      /* in a row */

}  // namespace

Decoder::Decoder(VspPort* port, Allocator* allocator, uint32_t maxMbs)
    : mVsp(port), mAllocator(allocator), mMaxMbs(maxMbs) {}

/* ---- what goes in and out ---- */

Result Decoder::decode(const uint8_t* unit, size_t size, uint64_t time) {
    /* zeros at the end do not belong to the unit */
    while (size && !unit[size - 1]) size--;
    if (!size) return kOk;

    const int type = unit[0] & 31;
    if (type == kUnitSlice || type == kUnitIdrSlice) return decodeSlice(unit, size, time);
    if (type >= 2 && type <= 4) return kUnsupported;    /* slices in parts */

    /* all of these stand between pictures */
    if (type >= 6 && type <= 11) {
        finishPicture();
        mFinished = false;
    }
    if (type == kUnitSps) return mHeaders.readSps(unit, size);
    if (type == kUnitPps) return mHeaders.readPps(unit, size);
    return kOk;
}

bool Decoder::next(Shown* shown) {
    if (mShown.empty()) return false;
    *shown = std::move(mShown.front());
    mShown.pop_front();
    return true;
}

void Decoder::drain() {
    finishPicture();
    showAll();
    clean();
}

void Decoder::forget() {
    mVsp.rest();
    mCurrent.reset();
    mFinished = false;
    mKept.clear();
    mShown.clear();
    mNeedsKey = true;
}

/* ---- one slice ---- */

Result Decoder::decodeSlice(const uint8_t* unit, size_t size, uint64_t time) {
    SliceHeader slice;
    Result result = mHeaders.readSlice(unit, size, &slice);

    if (result != kOk) return result;
    if (slice.redundant) return kOk;
    if (mCurrent && slice.startsPictureAfter(mSlice)) finishPicture();
    /* sent twice, or the chip said too early that all was there */
    if (mFinished && slice.firstMb && !slice.startsPictureAfter(mSlice)) return kOk;
    if (!mCurrent) {
        if (mNeedsKey && !slice.idr && (slice.type != SliceHeader::kI || !slice.refIdc))
            return kOk;
        result = startPicture(slice, time);
        if (result != kOk) return result;
        if (!mCurrent) return kOk;
    }
    mSlice = slice;

    List lists[2];
    VspSlice job = {};
    if (slice.type != SliceHeader::kI) {
        numberPictures(slice.frameNum);
        makeLists(slice, lists);
    }
    auto describe = [](const Picture& p) {
        const uint32_t pixels = p.frame->pixels->address();
        return VspSlice::Picture{pixels, pixels + p.sps->mbs() * 256, p.frame->motion->address(),
                                 p.poc, p.slot, p.ref == Ref::kLong};
    };
    job.header = &slice;
    job.current = describe(*mCurrent);
    for (int l = 0; l < 2; l++) {
        for (uint32_t i = 0; i < slice.refs[l]; i++) {
            PicturePtr ref = lists[l][i];
            if (ref) job.available[l] = i + 1;
            else ref = newestRef();
            if (!ref) return kBroken;       /* nothing at all to start from */
            job.list[l][i] = describe(*ref);
        }
    }

    if (!mTables) {
        mTables = mAllocator->allocate(kVspTablesSize, false);
        if (!mTables) return kNoMemory;
        vspFillTables(mTables->data());
    }
    /* the slices of a picture one after the other, as the chip may still have
     * something of the one before */
    if (!mSlices || mStreamUsed + size + 3 + kVspGuard > mStreamSize) mStreamUsed = 0;
    if (mStreamSize < size + 3 + kVspGuard) {
        const size_t more = std::max<size_t>(2 * size, 256 * 1024);
        mStream = mAllocator->allocate(more, false);
        mStreamSize = mStream ? more : 0;
        if (!mStream) return kNoMemory;
    }
    uint8_t* stream = mStream->data() + mStreamUsed;
    memcpy(stream, "\0\0\1", 3);
    memcpy(stream + 3, unit, size);
    memcpy(stream + 3 + size, "\xf4\xf3\xf2\xf1", kVspGuard);

    job.stream = mStream->address() + mStreamUsed;
    mStreamUsed = (mStreamUsed + 3 + size + kVspGuard + 255) & ~size_t(255);
    job.size = job.plainSize = size;
    for (size_t i = 0, zeros = 0; i < size; i++) {
        if (zeros >= 2 && unit[i] == 3) {
            zeros = 0;
            job.plainSize--;
            continue;
        }
        zeros = unit[i] ? 0 : zeros + 1;
    }
    job.tables = mTables->address();
    job.firstOfPicture = !mSlices;
    job.number = mSlices++;

    const VspResult did = mVsp.decode(job);
    if (did.state == VspResult::kChipError)
        return ++mChipErrors < kMostChipErrors ? kBroken : kNoHardware;
    mChipErrors = 0;
    /* where it went wrong, the last one is not to be trusted */
    const uint32_t end = did.lastMb + (did.state == VspResult::kDecoded);
    for (uint32_t i = slice.firstMb; i < end && i < mDone.size(); i++) {
        if (!mDone[i]) mDoneCount++;
        mDone[i] = true;
    }
    if (mDoneCount == mDone.size()) finishPicture();
    return did.state == VspResult::kDecoded ? kOk : kBroken;
}

/* ---- pictures ---- */

Result Decoder::useSps(const SliceHeader& slice) {
    const std::shared_ptr<const Sps>& sps = slice.sps;

    if (sps == mSps) return kOk;
    if (sps->mbs() > mMaxMbs) return kUnsupported;
    const bool sameSize =
            mSps && sps->mbWidth == mSps->mbWidth && sps->mbHeight == mSps->mbHeight;
    if (!sameSize) {
        /* only a picture that needs no others may do this */
        if (!slice.idr && !mNeedsKey) {
            mNeedsKey = true;
            return kBroken;
        }
        showAll();
        mKept.clear();
        mFrames.clear();
        mTables.reset();
        mStream.reset();
        mStreamSize = 0;
        mReorder = 0;
        mAllocator->startOver();
    }
    mSps = sps;
    mRoom = std::max(sps->buffering >= 0 ? sps->buffering : sps->levelPictures(),
                     std::max(sps->references, 1u));
    if (sps->reorder >= 0)
        mReorder = sps->reorder;
    else if (sps->pocType == 2)
        mReorder = 0;                       /* the order cannot change */
    else if (sps->profile != 66)
        mReorder = mRoom;
    /* else: hardly ever used there, so wait only once it was seen */
    return kOk;
}

Result Decoder::startPicture(const SliceHeader& slice, uint64_t time) {
    Result result = useSps(slice);

    if (result != kOk) return result;
    if (slice.idr || mNeedsKey) {
        /* always shows what is left, even if the stream would rather not */
        showAll();
        mKept.clear();
        mRefFrameNum = mFrameNum = slice.idr ? 0 : slice.frameNum;
        mFrameNumOffset = 0;
        mPocMsb = 0;
        mPocLsb = slice.idr ? 0 : slice.pocLsb;
        mLastShownPoc = mFirstPoc = INT32_MIN;
    } else if (slice.frameNum != mRefFrameNum &&
               slice.frameNum != ((mRefFrameNum + 1) & ((1u << mSps->frameNumBits) - 1))) {
        fillGap(slice);
    }

    PicturePtr picture = std::make_shared<Picture>();
    picture->poc = countPoc(slice, slice.refIdc);
    if (mNeedsKey && !slice.idr) mFirstPoc = picture->poc;
    mNeedsKey = false;
    picture->number = mNumber++;
    picture->sps = mSps;
    picture->time = time;
    picture->frameNum = slice.frameNum;
    picture->waiting = picture->poc >= mFirstPoc;
    if (!picture->waiting && !slice.refIdc) {
        mFrameNum = slice.frameNum;
        mFrameNumOffset = mNewFrameNumOffset;
        return kOk;                         /* of no use to anybody */
    }
    picture->slot = freeSlot();
    picture->frame = newFrame();
    if (!picture->frame) return kNoMemory;

    mCurrent = picture;
    mFinished = false;
    mSlices = 0;
    mDone.assign(mSps->mbs(), false);
    mDoneCount = 0;
    return kOk;
}

/* 8.2.1.  Gives the order number and prepares the numbers for the next. */
int32_t Decoder::countPoc(const SliceHeader& slice, bool isRef) {
    const Sps& sps = *slice.sps;
    const uint32_t maxFrameNum = 1u << sps.frameNumBits;
    int32_t top, bottom;

    mNewFrameNumOffset =
            slice.idr ? 0 : mFrameNumOffset + (mFrameNum > slice.frameNum ? maxFrameNum : 0);
    if (sps.pocType == 0) {
        const int32_t maxLsb = 1 << sps.pocBits;
        const int32_t lsb = slice.pocLsb, before = mPocLsb;

        mNewPocMsb = mPocMsb;
        if (lsb < before && before - lsb >= maxLsb / 2) mNewPocMsb += maxLsb;
        else if (lsb > before && lsb - before > maxLsb / 2) mNewPocMsb -= maxLsb;
        top = mNewPocMsb + lsb;
        bottom = top + slice.deltaPocBottom;
    } else if (sps.pocType == 1) {
        const uint32_t cycle = sps.offsetForRef.size();
        uint32_t count = cycle ? mNewFrameNumOffset + slice.frameNum : 0;
        int32_t expected = 0;

        if (!isRef && count) count--;
        if (count) {
            int32_t all = 0;
            for (int32_t offset : sps.offsetForRef) all += offset;
            expected = static_cast<int32_t>((count - 1) / cycle) * all;
            for (uint32_t i = 0; i <= (count - 1) % cycle; i++) expected += sps.offsetForRef[i];
        }
        if (!isRef) expected += sps.offsetForNonRef;
        top = expected + slice.deltaPoc[0];
        bottom = top + sps.offsetForBottom + slice.deltaPoc[1];
    } else {
        top = slice.idr ? 0 : 2 * (mNewFrameNumOffset + slice.frameNum) - !isRef;
        bottom = top;
    }
    mNewTopPoc = top;
    return std::min(top, bottom);
}

/*
 * 8.2.5.2.  The numbers of some pictures were left out, or the pictures were
 * lost.  Put the newest picture in their place, so that the others find theirs.
 */
void Decoder::fillGap(const SliceHeader& slice) {
    const uint32_t mask = (1u << mSps->frameNumBits) - 1;
    PicturePtr newest = newestRef();
    SliceHeader missing;

    if (!newest) return;
    missing.sps = slice.sps;
    missing.pps = slice.pps;
    missing.refIdc = 1;
    for (uint32_t n = (mRefFrameNum + 1) & mask; n != slice.frameNum; n = (n + 1) & mask) {
        PicturePtr picture = std::make_shared<Picture>();

        missing.frameNum = n;
        numberPictures(n);
        slideWindow();
        clean();
        if (mSps->pocType) picture->poc = countPoc(missing, true);
        picture->sps = mSps;
        picture->frame = newest->frame;
        picture->slot = freeSlot();
        picture->frameNum = n;
        picture->ref = Ref::kShort;
        picture->real = false;
        picture->number = newest->number;
        mFrameNumOffset = mSps->pocType ? mNewFrameNumOffset : mFrameNumOffset;
        mFrameNum = mRefFrameNum = n;
        keep(picture);
    }
}

uint8_t Decoder::freeSlot() const {
    uint8_t slot = 0;

    while (std::any_of(mKept.begin(), mKept.end(),
                       [slot](const PicturePtr& p) { return p->slot == slot; }))
        slot++;
    return slot;
}

std::shared_ptr<Decoder::Frame> Decoder::newFrame() {
    for (const auto& f : mFrames)
        if (f.use_count() == 1) return f;
    if (mFrames.size() >= kMostFrames) return nullptr;

    std::shared_ptr<Frame> frame = std::make_shared<Frame>();
    frame->pixels = mAllocator->allocate(mSps->mbs() * 384, true);
    frame->motion = mAllocator->allocate(vspMotionSize(mSps->mbs()), false);
    if (!frame->pixels || !frame->motion) return nullptr;
    mFrames.push_back(frame);
    return frame;
}

void Decoder::finishPicture() {
    mVsp.rest();
    if (!mCurrent) return;
    PicturePtr picture = mCurrent;
    const SliceHeader& slice = mSlice;

    if (mDoneCount < mDone.size()) hideDamage();
    mFrameNum = slice.frameNum;
    mFrameNumOffset = mNewFrameNumOffset;
    if (slice.refIdc) {
        mRefFrameNum = slice.frameNum;
        mPocMsb = mNewPocMsb;
        mPocLsb = slice.pocLsb;
        mark(slice);
        if (slice.resetsPictures()) {
            /* 8.2.1: from now on as if this had been the first picture */
            showAll();
            mRefFrameNum = mFrameNum = mFrameNumOffset = 0;
            mPocMsb = 0;
            mPocLsb = mNewTopPoc - picture->poc;
            picture->frameNum = 0;
            picture->poc = 0;
            mLastShownPoc = mFirstPoc = INT32_MIN;
        }
    }
    mCurrent.reset();
    mFinished = true;
    clean();
    if (picture->waiting && picture->poc < mLastShownPoc && mReorder < mRoom) mReorder++;
    keep(picture);
}

/* ---- the lists of references: 8.2.4 ---- */

void Decoder::numberPictures(uint32_t frameNum) {
    for (const PicturePtr& p : mKept)
        p->picNum = p->frameNum > frameNum
                            ? static_cast<int32_t>(p->frameNum) - (1 << mSps->frameNumBits)
                            : static_cast<int32_t>(p->frameNum);
}

Decoder::PicturePtr Decoder::find(Ref kind, int32_t number) const {
    for (const PicturePtr& p : mKept)
        if (p->ref == kind &&
            number == (kind == Ref::kShort ? p->picNum : static_cast<int32_t>(p->longIndex)))
            return p;
    return nullptr;
}

Decoder::PicturePtr Decoder::newestRef() const {
    PicturePtr newest;

    for (const PicturePtr& p : mKept)
        if (p->ref != Ref::kNone && (!newest || p->number >= newest->number))
            newest = p;
    return newest;
}

void Decoder::makeLists(const SliceHeader& slice, List lists[2]) const {
    const bool isB = slice.type == SliceHeader::kB;
    const int32_t poc = mCurrent->poc;
    List recent, lasting;

    for (const PicturePtr& p : mKept) {
        if (p->ref == Ref::kLong) lasting.push_back(p);
        /* a stand-in has no place in the order of the pictures */
        if (p->ref == Ref::kShort && (p->real || !isB || mSps->pocType)) recent.push_back(p);
    }
    std::sort(lasting.begin(), lasting.end(), [](const PicturePtr& a, const PicturePtr& b) {
        return a->longIndex < b->longIndex;
    });

    if (!isB) {
        std::sort(recent.begin(), recent.end(), [](const PicturePtr& a, const PicturePtr& b) {
            return a->picNum > b->picNum;
        });
        lists[0] = recent;
        lists[0].insert(lists[0].end(), lasting.begin(), lasting.end());
    } else {
        /* the nearest first: list 0 looks back, list 1 ahead */
        std::sort(recent.begin(), recent.end(), [](const PicturePtr& a, const PicturePtr& b) {
            return a->poc < b->poc;
        });
        auto ahead = std::find_if(recent.begin(), recent.end(),
                                  [poc](const PicturePtr& p) { return p->poc > poc; });
        const List back(std::make_reverse_iterator(ahead),
                        std::make_reverse_iterator(recent.begin()));
        const List front(ahead, recent.end());
        for (int l = 0; l < 2; l++) {
            const List& first = l ? front : back;
            const List& second = l ? back : front;
            lists[l] = first;
            lists[l].insert(lists[l].end(), second.begin(), second.end());
            lists[l].insert(lists[l].end(), lasting.begin(), lasting.end());
        }
        if (lists[1].size() > 1 && lists[0] == lists[1]) std::swap(lists[1][0], lists[1][1]);
    }
    for (int l = 0; l < 2; l++) {
        lists[l].resize(slice.refs[l]);
        if (!slice.reorder[l].empty()) reorderList(slice, slice.reorder[l], &lists[l]);
    }
}

/* 8.2.4.3 */
void Decoder::reorderList(const SliceHeader& slice, const std::vector<Reorder>& commands,
                          List* list) const {
    const int32_t max = 1 << mSps->frameNumBits;
    const size_t size = list->size();
    int32_t number = slice.frameNum;
    size_t at = 0;

    for (const Reorder& c : commands) {
        PicturePtr picture;

        if (at >= size) break;
        if (c.what == 2) {
            picture = find(Ref::kLong, c.value);
        } else {
            const int32_t by = c.value % max + 1;
            number = (number + (c.what ? by : -by) + max) % max;
            picture = find(Ref::kShort, number > static_cast<int32_t>(slice.frameNum)
                                                ? number - max : number);
        }
        if (!picture) continue;             /* lost: leave the list as it is */
        list->insert(list->begin() + at++, picture);
        for (size_t i = at; i < list->size(); i++) {
            if ((*list)[i] == picture) {
                list->erase(list->begin() + i);
                break;
            }
        }
        list->resize(size);
    }
}

/* ---- which pictures are kept: 8.2.5 ---- */

void Decoder::slideWindow() {
    for (;;) {
        PicturePtr oldest;
        uint32_t count = 0;

        for (const PicturePtr& p : mKept) {
            if (p->ref == Ref::kNone) continue;
            count++;
            if (p->ref == Ref::kShort && (!oldest || p->picNum < oldest->picNum)) oldest = p;
        }
        if (count < std::max(mSps->references, 1u) || !oldest) return;
        oldest->ref = Ref::kNone;
    }
}

void Decoder::mark(const SliceHeader& slice) {
    Picture& current = *mCurrent;

    current.ref = Ref::kShort;
    if (slice.idr) {
        if (slice.longTermIdr) {
            current.ref = Ref::kLong;
            current.longIndex = 0;
        }
        return;
    }
    numberPictures(slice.frameNum);
    if (!slice.adaptiveMarking) {
        slideWindow();
        return;
    }

    auto freeLong = [this](uint32_t index) {
        PicturePtr p = find(Ref::kLong, index);
        if (p) p->ref = Ref::kNone;
    };
    for (const Marking& m : slice.marking) {
        const int32_t number = slice.frameNum - (m.first + 1);
        PicturePtr p;

        switch (m.what) {
            case 1:
                p = find(Ref::kShort, number);
                if (p) p->ref = Ref::kNone;
                break;
            case 2:
                freeLong(m.first);
                break;
            case 3:
                p = find(Ref::kShort, number);
                freeLong(m.second);
                if (p) {
                    p->ref = Ref::kLong;
                    p->longIndex = m.second;
                }
                break;
            case 4:
                for (const PicturePtr& q : mKept)
                    if (q->ref == Ref::kLong && q->longIndex >= m.first) q->ref = Ref::kNone;
                break;
            case 5:
                for (const PicturePtr& q : mKept) q->ref = Ref::kNone;
                break;
            case 6:
                freeLong(m.first);
                current.ref = Ref::kLong;
                current.longIndex = m.first;
                break;
        }
    }
    /* only a damaged stream leaves too many */
    slideWindow();
}

/* ---- the order for the screen: C.4 ---- */

void Decoder::keep(const PicturePtr& picture) {
    mKept.push_back(picture);
    for (;;) {
        const uint32_t waiting = std::count_if(mKept.begin(), mKept.end(),
                                               [](const PicturePtr& p) { return p->waiting; });
        if (!waiting || (waiting <= mReorder && mKept.size() <= mRoom)) break;
        showFirst();
        clean();
    }
    clean();
}

void Decoder::showFirst() {
    PicturePtr first;

    for (const PicturePtr& p : mKept)
        if (p->waiting && (!first || p->poc < first->poc)) first = p;
    if (!first) return;
    first->waiting = false;
    mLastShownPoc = first->poc;
    mShown.push_back({first->sps, first->frame, first->time, first->number, first->damaged});
}

void Decoder::showAll() {
    while (std::any_of(mKept.begin(), mKept.end(), [](const PicturePtr& p) { return p->waiting; }))
        showFirst();
}

void Decoder::clean() {
    mKept.erase(std::remove_if(mKept.begin(), mKept.end(),
                               [](const PicturePtr& p) {
                                   return !p->waiting && p->ref == Ref::kNone;
                               }),
                mKept.end());
}

/* ---- damage ---- */

/* Fills the macroblocks that never came from the newest picture */
void Decoder::hideDamage() {
    const uint32_t width = mSps->mbWidth, rowSize = width * 16;
    const PicturePtr from = newestRef();
    const Memory& to = *mCurrent->frame->pixels;
    const Memory* old = from ? from->frame->pixels.get() : nullptr;

    mCurrent->damaged = true;
    if (old == &to) old = nullptr;
    if (old) old->begin(false);
    to.begin(true);
    for (uint32_t mb = 0; mb < mDone.size(); mb++) {
        if (mDone[mb]) continue;
        const uint32_t x = mb % width * 16, y = mb / width * 16;
        for (uint32_t row = 0; row < 24; row++) {
            /* 16 rows of brightness and 8 of color */
            const size_t at = row < 16 ? (y + row) * rowSize + x
                                       : mDone.size() * 256 + (y / 2 + row - 16) * rowSize + x;
            if (old) memcpy(to.data() + at, old->data() + at, 16);
            else memset(to.data() + at, row < 16 ? 16 : 128, 16);
        }
    }
    to.end(true);
    if (old) old->end(false);
}

}  // namespace sprd
