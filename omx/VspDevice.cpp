/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "VspDevice.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <log/log.h>

namespace android {

namespace {

/* include/uapi/linux/sprd_vsp.h of the kernel */
constexpr size_t kMapSize = 0xa000;
#define VSP_CONFIG_FREQ _IOW('m', 1, unsigned int)
#define VSP_ENABLE _IO('m', 3)
#define VSP_DISABLE _IO('m', 4)
#define VSP_ACQUIRE _IO('m', 5)
#define VSP_RELEASE _IO('m', 6)
#define VSP_COMPLETE _IO('m', 7)
#define VSP_RESET _IO('m', 8)

constexpr int kInterrupted = 1 << 30;

}  // namespace

VspDevice::VspDevice() : mFd(open("/dev/sprd_vsp", O_RDWR | O_CLOEXEC)) {
    if (mFd < 0) return;
    void* map = mmap(nullptr, kMapSize, PROT_READ | PROT_WRITE, MAP_SHARED, mFd, 0);
    if (map != MAP_FAILED) mRegisters = static_cast<volatile uint32_t*>(map);
}

VspDevice::~VspDevice() {
    if (mRegisters) munmap(const_cast<uint32_t*>(mRegisters), kMapSize);
    if (mFd >= 0) close(mFd);
}

bool VspDevice::take(unsigned int level) {
    /* the registers can only be touched between VSP_ENABLE and VSP_DISABLE */
    if (TEMP_FAILURE_RETRY(ioctl(mFd, VSP_ACQUIRE, 0))) {
        ALOGE("the codec is not free: %s", strerror(errno));
        return false;
    }
    if (!ioctl(mFd, VSP_CONFIG_FREQ, &level) && !ioctl(mFd, VSP_ENABLE, 0) &&
        !ioctl(mFd, VSP_RESET, 0))
        return true;
    ALOGE("the codec does not start: %s", strerror(errno));
    give();
    return false;
}

void VspDevice::give() {
    ioctl(mFd, VSP_DISABLE, 0);
    ioctl(mFd, VSP_RELEASE, 0);
}

void VspDevice::reset() {
    ioctl(mFd, VSP_RESET, 0);
}

void VspDevice::settle() {
#ifdef __arm__
    __asm__ volatile("dsb" : : : "memory");
#else
    __sync_synchronize();
#endif
}

int VspDevice::wait() {
    int status = -1;

    /* a signal only interrupts the waiting, not the codec */
    for (int i = 0; i < 10; i++) {
        ioctl(mFd, VSP_COMPLETE, &status);
        if (status < 0 || !(status & kInterrupted)) break;
    }
    return status;
}

void VspDevice::sleep(unsigned int us) {
    usleep(us);
}

}  // namespace android
