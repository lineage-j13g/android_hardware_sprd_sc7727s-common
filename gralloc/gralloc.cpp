/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Graphics buffers from ION.
 *
 * What the composer may show must be contiguous, because the display has no
 * address translation: it comes from ION's CMA heap.  That memory is small.
 * When it is used up, a window gets scattered memory instead; the display
 * driver refuses that, and the GPU draws the window into the screen's own
 * buffer.  Only the screen's own buffers have to be contiguous.
 *
 * Why not GBM on the display's node: allocating there needs rights that the
 * allocator service does not have, and the first one to open that node takes
 * the control over the screen away from the composer.
 *
 * Every buffer is linear.  The handle is libdrm's, which the composer reads.
 */

#include <errno.h>
#include <pthread.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <map>

#include <cutils/native_handle.h>
#include <drm_fourcc.h>
#include <gralloc_handle.h>
#include <hardware/gralloc.h>
#include <ion/ion.h>
#include <linux/dma-buf.h>
#include <log/log.h>

/* outside the namespace, or the loader would not find the module */
struct IonMapping {
    void* addr = nullptr;
    size_t size = 0;
    int locks = 0;
    int usage = 0;
};

struct IonGrallocModule {
    gralloc_module_t base;
    pthread_mutex_t mutex;
    std::map<buffer_handle_t, IonMapping>* buffers;
};

namespace {

using Module = IonGrallocModule;
using Mapping = IonMapping;

constexpr int kSwRead = GRALLOC_USAGE_SW_READ_MASK;
constexpr int kSwWrite = GRALLOC_USAGE_SW_WRITE_MASK;

/* The Mali-400 works in blocks of 16 pixels and wants planes at 64 bytes */
constexpr uint32_t kBlock = 16;
constexpr uint32_t kYuvStride = 64;
/* YV12's planes for the colors are half as wide, and both have to start there */
constexpr uint32_t kYv12Stride = 128;

/* struct ion_heap_data of kernels since 4.12; libion's headers are older */
struct HeapData {
    char name[32];
    uint32_t type;
    uint32_t heap_id;
    uint32_t reserved[3];
};

uint32_t align(uint32_t value, uint32_t to) {
    return (value + to - 1) & ~(to - 1);
}

struct Device {
    alloc_device_t base;
    int ion;
    unsigned int contiguous;    /* heap masks */
    unsigned int scattered;
};

struct Layout {
    uint32_t stride;            /* bytes, first plane */
    uint32_t bpp;               /* bytes, first plane */
    size_t size;
};

bool isYuv(int format) {
    return format == HAL_PIXEL_FORMAT_YV12 || format == HAL_PIXEL_FORMAT_YCrCb_420_SP ||
           format == HAL_PIXEL_FORMAT_YCbCr_420_888;
}

int getLayout(uint32_t width, uint32_t height, int format, Layout* out) {
    switch (format) {
        case HAL_PIXEL_FORMAT_RGBA_8888:
        case HAL_PIXEL_FORMAT_RGBX_8888:
        case HAL_PIXEL_FORMAT_BGRA_8888:
        case HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED:
            out->bpp = 4;
            break;
        case HAL_PIXEL_FORMAT_RGB_888:
            out->bpp = 3;
            break;
        case HAL_PIXEL_FORMAT_RGB_565:
            out->bpp = 2;
            break;
        case HAL_PIXEL_FORMAT_YV12:
        case HAL_PIXEL_FORMAT_YCrCb_420_SP:
        case HAL_PIXEL_FORMAT_YCbCr_420_888:
            out->bpp = 1;
            out->stride = align(width, format == HAL_PIXEL_FORMAT_YV12 ? kYv12Stride : kYuvStride);
            out->size = out->stride * (size_t)align(height, kBlock) * 3 / 2;
            return 0;
        case HAL_PIXEL_FORMAT_BLOB:
            if (height != 1) return -EINVAL;
            out->bpp = 1;
            out->stride = width;
            out->size = width;
            return 0;
        default:
            return -EINVAL;
    }
    out->stride = align(width, kBlock) * out->bpp;
    out->size = out->stride * (size_t)align(height, kBlock);
    return 0;
}

/* The handle's numbers come from another process */
const gralloc_handle_t* checkHandle(buffer_handle_t handle) {
    if (!handle || handle->numFds != GRALLOC_HANDLE_NUM_FDS ||
        handle->numInts != GRALLOC_HANDLE_NUM_INTS)
        return nullptr;
    const gralloc_handle_t* h = gralloc_handle(handle);
    if (h->magic != GRALLOC_HANDLE_MAGIC || h->version != GRALLOC_HANDLE_VERSION) return nullptr;
    return h;
}

size_t bufferSize(const gralloc_handle_t* h) {
    Layout layout;
    return getLayout(h->width, h->height, h->format, &layout) ? 0 : layout.size;
}

int deviceAlloc(alloc_device_t* dev, int width, int height, int format, int usage,
                buffer_handle_t* outHandle, int* outStride) {
    Device* d = reinterpret_cast<Device*>(dev);
    Layout layout;
    int fd = -1;
    int err;

    /* the cameras deliver YUV; everybody asks the handle what is inside */
    if (format == HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED && (usage & GRALLOC_USAGE_HW_CAMERA_WRITE))
        format = HAL_PIXEL_FORMAT_YCbCr_420_888;
    /* a BLOB is a line with one byte per point: a photo has some millions */
    int widest = format == HAL_PIXEL_FORMAT_BLOB ? 64 << 20 : 4096;
    if (width <= 0 || height <= 0 || width > widest || height > 4096) return -EINVAL;
    err = getLayout(width, height, format, &layout);
    if (err) {
        ALOGE("format %#x is not supported", format);
        return err;
    }

    /*
     * Always cached, and lock() and unlock() keep it in order.  ION clears new
     * memory through the cache and does not write it back.  An uncached mapping
     * goes past that, and later the zeros would land on top of the picture: in
     * YUV, that is dark green.
     */
    const unsigned int flags = ION_FLAG_CACHED;
    size_t size = align(layout.size, 4096);
    /* The video codec also needs contiguous memory; it only does YUV */
    bool shown = (usage & (GRALLOC_USAGE_HW_FB | GRALLOC_USAGE_HW_COMPOSER)) || isYuv(format);

    err = -ENOMEM;
    if (shown && d->contiguous) {
        err = ion_alloc_fd(d->ion, size, 0, d->contiguous, flags, &fd);
        if (err) ALOGW("no contiguous memory for %dx%d", width, height);
    }
    if (err && !(usage & GRALLOC_USAGE_HW_FB)) {
        err = ion_alloc_fd(d->ion, size, 0, d->scattered, flags, &fd);
    }
    if (err) {
        ALOGE("no memory for %dx%d, format %#x, usage %#x: %d", width, height, format, usage, err);
        return -ENOMEM;
    }

    native_handle_t* handle = gralloc_handle_create(width, height, format, usage);
    if (!handle) {
        close(fd);
        return -ENOMEM;
    }
    gralloc_handle_t* h = gralloc_handle(handle);
    h->prime_fd = fd;
    h->stride = layout.stride;
    h->modifier = DRM_FORMAT_MOD_LINEAR;

    *outHandle = handle;
    *outStride = layout.stride / layout.bpp;
    return 0;
}

int deviceFree(alloc_device_t* dev, buffer_handle_t handle) {
    Module* m = reinterpret_cast<Module*>(dev->common.module);

    pthread_mutex_lock(&m->mutex);
    auto it = m->buffers->find(handle);
    if (it != m->buffers->end()) {
        if (it->second.addr) munmap(it->second.addr, it->second.size);
        m->buffers->erase(it);
    }
    pthread_mutex_unlock(&m->mutex);

    native_handle_close(handle);
    native_handle_delete(const_cast<native_handle_t*>(handle));
    return 0;
}

int deviceClose(hw_device_t* dev) {
    Device* d = reinterpret_cast<Device*>(dev);

    ion_close(d->ion);
    delete d;
    return 0;
}

/* Heap numbers can change with the kernel, their types do not */
int findHeaps(Device* d) {
    int count = 0;
    int err = ion_query_heap_cnt(d->ion, &count);

    if (err || count <= 0 || count > 32) return -ENODEV;
    HeapData heaps[32] = {};
    err = ion_query_get_heaps(d->ion, count, heaps);
    if (err) return -ENODEV;
    for (int i = 0; i < count; i++) {
        if (heaps[i].type == ION_HEAP_TYPE_DMA) d->contiguous |= 1U << heaps[i].heap_id;
        if (heaps[i].type == ION_HEAP_TYPE_SYSTEM) d->scattered |= 1U << heaps[i].heap_id;
    }
    if (!d->contiguous) ALOGE("ION has no contiguous heap: the screen will stay dark");
    return d->scattered ? 0 : -ENODEV;
}

int moduleOpen(const hw_module_t* module, const char* name, hw_device_t** out) {
    if (strcmp(name, GRALLOC_HARDWARE_GPU0)) return -EINVAL;

    Device* d = new Device();
    d->ion = ion_open();
    if (d->ion < 0) {
        ALOGE("cannot open ION: %s", strerror(errno));
        delete d;
        return -ENODEV;
    }
    int err = findHeaps(d);
    if (err) {
        ALOGE("ION has no usable heap");
        ion_close(d->ion);
        delete d;
        return err;
    }
    d->base.common.tag = HARDWARE_DEVICE_TAG;
    d->base.common.module = const_cast<hw_module_t*>(module);
    d->base.common.close = deviceClose;
    d->base.alloc = deviceAlloc;
    d->base.free = deviceFree;
    *out = &d->base.common;
    return 0;
}

int registerBuffer(const gralloc_module_t* module, buffer_handle_t handle) {
    Module* m = const_cast<Module*>(reinterpret_cast<const Module*>(module));
    const gralloc_handle_t* h = checkHandle(handle);

    if (!h || h->prime_fd < 0) return -EINVAL;
    size_t size = bufferSize(h);
    off_t real = lseek(h->prime_fd, 0, SEEK_END);
    if (!size || real < 0 || size > (size_t)real) {
        ALOGE("handle does not fit its buffer");
        return -EINVAL;
    }

    pthread_mutex_lock(&m->mutex);
    bool fresh = m->buffers->emplace(handle, Mapping()).second;
    pthread_mutex_unlock(&m->mutex);
    return fresh ? 0 : -EINVAL;
}

int unregisterBuffer(const gralloc_module_t* module, buffer_handle_t handle) {
    Module* m = const_cast<Module*>(reinterpret_cast<const Module*>(module));
    int err = -EINVAL;

    pthread_mutex_lock(&m->mutex);
    auto it = m->buffers->find(handle);
    if (it != m->buffers->end()) {
        if (it->second.addr) munmap(it->second.addr, it->second.size);
        m->buffers->erase(it);
        err = 0;
    }
    pthread_mutex_unlock(&m->mutex);
    return err;
}

/* Waits for the GPU and writes back or drops what the CPU's cache holds */
int sync(int fd, int usage, uint64_t when) {
    dma_buf_sync arg = {};
    int err;

    arg.flags = when;
    if (usage & kSwRead) arg.flags |= DMA_BUF_SYNC_READ;
    /* who writes a part of a cache line needs the rest of it as well */
    if (usage & kSwWrite) arg.flags |= DMA_BUF_SYNC_RW;
    do {
        err = ioctl(fd, DMA_BUF_IOCTL_SYNC, &arg);
    } while (err && (errno == EINTR || errno == EAGAIN));
    return err ? -errno : 0;
}

int lock(const gralloc_module_t* module, buffer_handle_t handle, int usage, int, int, int, int,
         void** vaddr) {
    Module* m = const_cast<Module*>(reinterpret_cast<const Module*>(module));
    const gralloc_handle_t* h = checkHandle(handle);
    int err = 0;

    if (!h) return -EINVAL;
    *vaddr = nullptr;
    /* Nobody wants to touch it.  Mesa asks for the planes' places this way,
     * and may do so with a handle that is not registered here. */
    if (!(usage & (kSwRead | kSwWrite))) return 0;

    pthread_mutex_lock(&m->mutex);
    auto it = m->buffers->find(handle);
    if (it == m->buffers->end()) {
        /* locked by the process that allocated it */
        it = m->buffers->emplace(handle, Mapping()).first;
    }
    Mapping& map = it->second;
    if (!map.addr) {
        size_t size = bufferSize(h);
        void* addr = size ? mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, h->prime_fd, 0)
                          : MAP_FAILED;
        if (addr == MAP_FAILED) {
            err = -ENOMEM;
        } else {
            map.addr = addr;
            map.size = size;
        }
    }
    if (!err) {
        map.locks++;
        map.usage |= usage;
        *vaddr = map.addr;
    }
    pthread_mutex_unlock(&m->mutex);
    if (err) {
        ALOGE("cannot map a buffer: %d", err);
        return err;
    }

    /* outside the mutex: this can wait for the GPU */
    err = sync(h->prime_fd, usage, DMA_BUF_SYNC_START);
    if (err) ALOGW("sync before use: %d", err);
    return 0;
}

int unlock(const gralloc_module_t* module, buffer_handle_t handle) {
    Module* m = const_cast<Module*>(reinterpret_cast<const Module*>(module));
    const gralloc_handle_t* h = checkHandle(handle);
    int usage = 0;

    if (!h) return -EINVAL;
    pthread_mutex_lock(&m->mutex);
    auto it = m->buffers->find(handle);
    if (it != m->buffers->end() && it->second.locks > 0) {
        usage = it->second.usage;
        if (!--it->second.locks) it->second.usage = 0;
    }
    pthread_mutex_unlock(&m->mutex);

    if (usage) {
        int err = sync(h->prime_fd, usage, DMA_BUF_SYNC_END);
        if (err) ALOGW("sync after use: %d", err);
    }
    return 0;
}

int lockYcbcr(const gralloc_module_t* module, buffer_handle_t handle, int usage, int x, int y,
              int w, int height, android_ycbcr* out) {
    const gralloc_handle_t* h = checkHandle(handle);
    void* addr;

    if (!h || !isYuv(h->format)) return -EINVAL;
    int err = lock(module, handle, usage, x, y, w, height, &addr);
    if (err) return err;

    /* without CPU usage these are offsets from zero, as Mesa expects */
    uintptr_t base = reinterpret_cast<uintptr_t>(addr);
    uintptr_t chroma = base + h->stride * h->height;
    uintptr_t cb, cr;

    memset(out, 0, sizeof(*out));
    out->ystride = h->stride;
    switch (h->format) {
        case HAL_PIXEL_FORMAT_YV12:
            out->cstride = h->stride / 2;
            out->chroma_step = 1;
            cr = chroma;
            cb = chroma + out->cstride * ((h->height + 1) / 2);
            break;
        case HAL_PIXEL_FORMAT_YCrCb_420_SP:
            out->cstride = h->stride;
            out->chroma_step = 2;
            cr = chroma;
            cb = chroma + 1;
            break;
        default:    /* YCbCr_420_888: NV12 */
            out->cstride = h->stride;
            out->chroma_step = 2;
            cb = chroma;
            cr = chroma + 1;
            break;
    }
    out->y = reinterpret_cast<void*>(base);
    out->cb = reinterpret_cast<void*>(cb);
    out->cr = reinterpret_cast<void*>(cr);
    return 0;
}

hw_module_methods_t methods = {
    .open = moduleOpen,
};

std::map<buffer_handle_t, Mapping> buffers;

}  // namespace

IonGrallocModule HAL_MODULE_INFO_SYM = {
    .base =
        {
            .common =
                {
                    .tag = HARDWARE_MODULE_TAG,
                    .module_api_version = GRALLOC_MODULE_API_VERSION_0_2,
                    .hal_api_version = HARDWARE_HAL_API_VERSION,
                    .id = GRALLOC_HARDWARE_MODULE_ID,
                    .name = "ION buffers for SC8830",
                    .author = "The LineageOS Project",
                    .methods = &methods,
                },
            .registerBuffer = registerBuffer,
            .unregisterBuffer = unregisterBuffer,
            .lock = lock,
            .unlock = unlock,
            .lock_ycbcr = lockYcbcr,
        },
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .buffers = &buffers,
};
