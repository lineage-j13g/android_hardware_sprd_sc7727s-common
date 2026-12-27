/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_OMX_DMA_BUFFER_H_
#define SPRD_OMX_DMA_BUFFER_H_

#include <stddef.h>
#include <stdint.h>

namespace android {

/* Opens ION and the codec's node once for all buffers of a decoder */
class DmaPool {
  public:
    DmaPool();
    ~DmaPool();
    bool ready() const { return mIon >= 0 && mVsp >= 0 && mHeaps; }
    int ion() const { return mIon; }
    int vsp() const { return mVsp; }
    unsigned int heaps() const { return mHeaps; }

  private:
    int mIon;
    int mVsp;
    unsigned int mHeaps;
};

/* Contiguous memory with an address that the codec can use */
class DmaBuffer {
  public:
    ~DmaBuffer();
    bool allocate(const DmaPool& pool, size_t size, bool cached);
    /* around every access by the CPU to a cached buffer */
    void begin(bool write) const;
    void end(bool write) const;
    uint8_t* data() const { return mData; }
    uint32_t address() const { return mAddress; }
    size_t size() const { return mSize; }

  private:
    int mFd = -1;
    uint8_t* mData = nullptr;
    uint32_t mAddress = 0;
    size_t mSize = 0;
};

}  // namespace android

#endif
