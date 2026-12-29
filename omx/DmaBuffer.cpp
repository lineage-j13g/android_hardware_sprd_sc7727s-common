/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "DmaBuffer.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <ion/ion.h>
#include <linux/dma-buf.h>
#include <log/log.h>

namespace android {

namespace {

/* include/uapi/linux/sprd_vsp.h of the kernel */
struct VspBuffer {
    int32_t fd;
    uint32_t address;
    uint32_t size;
};
#define VSP_MAP_BUFFER _IOWR('m', 0x40, VspBuffer)

/* struct ion_heap_data of kernels since 4.12 */
struct HeapData {
    char name[32];
    uint32_t type;
    uint32_t heap_id;
    uint32_t reserved[3];
};

}  // namespace

DmaPool::DmaPool()
    : mIon(ion_open()), mVsp(open("/dev/sprd_vsp", O_RDWR | O_CLOEXEC)), mContiguous(0), mScattered(0) {
    HeapData heaps[32] = {};
    int count = 0;

    if (mIon < 0 || ion_query_heap_cnt(mIon, &count) || count <= 0 || count > 32 ||
        ion_query_get_heaps(mIon, count, heaps))
        return;
    for (int i = 0; i < count; i++) {
        if (heaps[i].type == ION_HEAP_TYPE_DMA) mContiguous |= 1U << heaps[i].heap_id;
        if (heaps[i].type == ION_HEAP_TYPE_SYSTEM) mScattered |= 1U << heaps[i].heap_id;
    }
}

DmaPool::~DmaPool() {
    if (mVsp >= 0) close(mVsp);
    if (mIon >= 0) ion_close(mIon);
}

bool DmaPool::address(int fd, uint32_t* address, uint32_t* size) const {
    VspBuffer request = {fd, 0, 0};

    if (ioctl(mVsp, VSP_MAP_BUFFER, &request)) return false;
    *address = request.address;
    *size = request.size;
    return true;
}

DmaBuffer::~DmaBuffer() {
    if (mData) munmap(mData, mSize);
    if (mFd >= 0) close(mFd);
}

std::unique_ptr<DmaBuffer> DmaBuffer::make(const std::shared_ptr<DmaPool>& pool, size_t size,
                                           bool cached) {
    std::unique_ptr<DmaBuffer> b;

    size = (size + 4095) & ~4095;
    /* contiguous memory is small, and the screen has no way without it */
    if (pool->mScattered) b = make(pool, size, cached, pool->mScattered);
    if (!b) b = make(pool, size, cached, pool->mContiguous);
    if (!b) ALOGE("no memory for %zu bytes", size);
    return b;
}

std::unique_ptr<DmaBuffer> DmaBuffer::make(const std::shared_ptr<DmaPool>& pool, size_t size,
                                           bool cached, unsigned int heaps) {
    std::unique_ptr<DmaBuffer> b(new DmaBuffer());

    b->mPool = pool;
    if (!heaps ||
        ion_alloc_fd(pool->ion(), size, 0, heaps, cached ? ION_FLAG_CACHED : 0, &b->mFd)) {
        b->mFd = -1;
        return nullptr;
    }
    void* data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, b->mFd, 0);
    if (data == MAP_FAILED) return nullptr;
    b->mData = static_cast<uint8_t*>(data);
    b->mSize = size;

    VspBuffer request = {b->mFd, 0, 0};
    if (ioctl(pool->vsp(), VSP_MAP_BUFFER, &request) || request.size < size) {
        if (heaps == pool->mScattered && errno == EINVAL) {
            ALOGI("this kernel has no IOMMU for the codec");
            pool->mScattered = 0;
        } else {
            ALOGE("the codec does not take a buffer: %s", strerror(errno));
        }
        return nullptr;
    }
    b->mAddress = request.address;
    return b;
}

static void syncBuffer(int fd, uint64_t flags) {
    dma_buf_sync arg = {};
    int err;

    arg.flags = flags;
    do {
        err = ioctl(fd, DMA_BUF_IOCTL_SYNC, &arg);
    } while (err && (errno == EINTR || errno == EAGAIN));
}

void DmaBuffer::begin(bool write) const {
    syncBuffer(mFd, DMA_BUF_SYNC_START | (write ? DMA_BUF_SYNC_RW : DMA_BUF_SYNC_READ));
}

void DmaBuffer::end(bool write) const {
    syncBuffer(mFd, DMA_BUF_SYNC_END | (write ? DMA_BUF_SYNC_RW : DMA_BUF_SYNC_READ));
}

}  // namespace android
