/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Spreadtrum's video codec "VSP" as it decodes H.264.  There is no public
 * description of it.  See docs/video-codec.md for how this was found out.
 */

#ifndef SPRD_OMX_AVC_VSP_H_
#define SPRD_OMX_AVC_VSP_H_

#include <stddef.h>
#include <stdint.h>

#include "Headers.h"

namespace sprd {

/* The way to the registers.  The tests put a model of the chip here. */
class VspPort {
  public:
    virtual ~VspPort() {}
    /* takes the chip, switches it on and resets it */
    virtual bool take(unsigned int level) = 0;
    virtual void give() = 0;
    virtual void reset() = 0;
    virtual uint32_t read(uint32_t reg) = 0;
    virtual void write(uint32_t reg, uint32_t value) = 0;
    /* returns once the chip can see all that the CPU wrote to memory */
    virtual void settle() = 0;
    /* waits until the slice is done; the status, or -1 */
    virtual int wait() = 0;
    virtual void sleep(unsigned int us) = 0;
};

/* Everything that one slice needs.  Addresses are those of the chip. */
struct VspSlice {
    struct Picture {
        uint32_t luma, chroma, motion;
        int32_t poc;
        uint8_t slot;           /* stays the same as long as the picture is kept */
        bool longTerm;
    };

    const SliceHeader* header;
    uint32_t stream;            /* the unit, with a start code of 3 bytes before it */
    size_t size;                /* without the start code */
    size_t plainSize;           /* without the emulation prevention bytes */
    uint32_t tables;            /* see kVspTablesSize */
    Picture current;
    Picture list[2][16];        /* as many as the header says */
    uint32_t available[2];      /* that many of them are not a makeshift */
    uint32_t number;            /* of the slice in its picture */
    bool firstOfPicture;
};

constexpr size_t kVspTablesSize = 276;
/* what is allowed to be read behind a unit */
constexpr size_t kVspGuard = 4;

/* Fills the memory for VspSlice::tables: codes of the CAVLC coefficient tokens */
void vspFillTables(uint8_t* tables);
/* Size of the memory in which the chip keeps a picture's motion */
size_t vspMotionSize(uint32_t mbs);

struct VspResult {
    enum { kDecoded, kStreamError, kChipError } state;
    uint32_t lastMb;            /* that was decoded */
    uint32_t bits;              /* what the chip did not like, for the log */
};

/*
 * The chip through all slices of a picture.  It filters the edge between two
 * slices when it comes to the second one, and has what it needs for that in
 * itself.  So it must not be reset or switched off before the picture is done.
 */
class Vsp {
  public:
    explicit Vsp(VspPort* port) : mPort(port) {}
    ~Vsp() { rest(); }

    /* Takes the chip if need be, and keeps it unless there was an error */
    VspResult decode(const VspSlice& slice);
    /* The picture is complete, or others shall have the chip: switches it off */
    void rest();

  private:
    bool take(const VspSlice& slice);
    void finish(bool broken);

    VspPort* mPort;
    bool mTaken = false;
};

/* the 308 start values for CABAC, in the chip's order */
void vspContexts(const SliceHeader& slice, uint8_t values[308]);

}  // namespace sprd

#endif
