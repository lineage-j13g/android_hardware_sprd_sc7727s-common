/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_OMX_DMA_BUFFER_H_
#define SPRD_OMX_DMA_BUFFER_H_

#include <stddef.h>
#include <stdint.h>

#include <memory>

#include "avc/Decoder.h"

namespace android {

/*
 * Opens ION and the codec's node once for the buffers of a decoder.  The kernel
 * lets go of them all together, when the last buffer has closed its pool.
 */
class DmaPool {
  public:
    DmaPool();
    ~DmaPool();
    bool ready() const { return mIon >= 0 && mVsp >= 0 && (mContiguous || mScattered); }
    int ion() const { return mIon; }
    int vsp() const { return mVsp; }
    /* where the codec finds somebody else's buffer */
    bool address(int fd, uint32_t* address, uint32_t* size) const;

  private:
    friend class DmaBuffer;
    int mIon;
    int mVsp;
    unsigned int mContiguous, mScattered;   /* ION's heaps */
};

/* Memory with an address that the codec can use.  In pieces, if the kernel has an
 * IOMMU for the codec: contiguous memory is rare. */
class DmaBuffer : public sprd::Memory {
  public:
    ~DmaBuffer() override;
    static std::unique_ptr<DmaBuffer> make(const std::shared_ptr<DmaPool>& pool, size_t size,
                                           bool cached);
    void begin(bool write) const override;
    void end(bool write) const override;
    uint8_t* data() const override { return mData; }
    uint32_t address() const override { return mAddress; }

  private:
    DmaBuffer() {}
    static std::unique_ptr<DmaBuffer> make(const std::shared_ptr<DmaPool>& pool, size_t size,
                                           bool cached, unsigned int heaps);

    std::shared_ptr<DmaPool> mPool;
    int mFd = -1;
    uint8_t* mData = nullptr;
    uint32_t mAddress = 0;
    size_t mSize = 0;
};

}  // namespace android

#endif
