/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "capture.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <linux/videodev2.h>
#include <log/log.h>

namespace {

constexpr int kFirstMs = 4000;      /* the sensor is switched on and set up */
constexpr int kNextMs = 1500;       /* it is slow in the dark */
constexpr int kSteadyMax = 15;      /* pictures */

/* include/soc/sprd/sprd-camera.h of the kernel */
constexpr uint32_t kFocusWindowId = V4L2_CID_USER_BASE + 0x1f00;
constexpr uint32_t kLowLightId = V4L2_CID_USER_BASE + 0x1f01;

int xioctl(int fd, unsigned long request, void* arg) {
    return TEMP_FAILURE_RETRY(ioctl(fd, request, arg));
}

int openInterface() {
    for (int i = 0; i < 16; i++) {
        char path[32];
        v4l2_capability cap = {};

        snprintf(path, sizeof(path), "/dev/video%d", i);
        int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (!xioctl(fd, VIDIOC_QUERYCAP, &cap) &&
            !strcmp(reinterpret_cast<char*>(cap.driver), "sprd-dcam"))
            return fd;
        close(fd);
    }
    return -1;
}

}  // namespace

bool captureHasInput(int input) {
    v4l2_input in = {};
    int fd = openInterface();

    if (fd < 0) return false;
    in.index = input;
    bool ok = !xioctl(fd, VIDIOC_ENUMINPUT, &in) && !in.status;
    close(fd);
    return ok;
}

bool Capture::start(const Mode& mode, bool still) {
    if (running() && mMode == mode) return true;
    halt();

    const char* what = "no camera interface";
    v4l2_format format = {};
    v4l2_requestbuffers request = {};
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    int input = mInput;

    if (mFd < 0) mFd = openInterface();
    if (mFd < 0) goto fail;
    what = "sensor";
    if (xioctl(mFd, VIDIOC_S_INPUT, &input)) goto fail;

    what = "size";
    format.type = type;
    format.fmt.pix.width = mode.width;
    format.fmt.pix.height = mode.height;
    format.fmt.pix.pixelformat = V4L2_PIX_FMT_NV16;
    if (xioctl(mFd, VIDIOC_S_FMT, &format)) goto fail;
    if ((int)format.fmt.pix.width != mode.width || (int)format.fmt.pix.height != mode.height) {
        errno = EINVAL;
        goto fail;
    }

    /* A big picture has 10 MB, in one piece.  The driver fills one while
     * another waits, and a third is needed only to keep up the pace. */
    what = "memory";
    request.count = still ? 2 : 4;
    request.type = type;
    request.memory = V4L2_MEMORY_MMAP;
    if (xioctl(mFd, VIDIOC_REQBUFS, &request)) goto fail;
    if (request.count < 2) {
        errno = ENOMEM;
        goto fail;
    }
    for (unsigned int i = 0; i < request.count; i++) {
        v4l2_buffer b = {};
        b.type = type;
        b.memory = V4L2_MEMORY_MMAP;
        b.index = i;
        if (xioctl(mFd, VIDIOC_QUERYBUF, &b)) goto fail;
        void* addr = mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, mFd, b.m.offset);
        if (addr == MAP_FAILED) goto fail;
        mBuffers.push_back({addr, b.length});
        if (xioctl(mFd, VIDIOC_QBUF, &b)) goto fail;
    }

    what = "start";
    if (xioctl(mFd, VIDIOC_STREAMON, &type)) goto fail;
    mMode = mode;
    mStill = still;
    mStreaming = true;
    mSeen = 0;
    unsettle();
    return true;

fail:
    ALOGE("input %d, %dx%d: %s: %s", mInput, mode.width, mode.height, what, strerror(errno));
    stop();
    return false;
}

void Capture::halt() {
    if (mFd < 0) return;
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    v4l2_requestbuffers request = {};

    xioctl(mFd, VIDIOC_STREAMOFF, &type);
    for (const Buffer& b : mBuffers) munmap(b.addr, b.size);
    mBuffers.clear();
    request.type = type;
    request.memory = V4L2_MEMORY_MMAP;
    xioctl(mFd, VIDIOC_REQBUFS, &request);
    mStreaming = false;
}

/* The last one who closes the camera interface switches the sensor off */
void Capture::stop() {
    halt();
    if (mFd >= 0) close(mFd);
    mFd = -1;
}

bool Capture::set(Order what, int value) {
    v4l2_control c = {};

    switch (what) {
        case kFocusStart:
            c.id = V4L2_CID_AUTO_FOCUS_START;
            break;
        case kFocusStop:
            c.id = V4L2_CID_AUTO_FOCUS_STOP;
            break;
        case kFocusNear:
            c.id = V4L2_CID_AUTO_FOCUS_RANGE;
            value = value ? V4L2_AUTO_FOCUS_RANGE_MACRO : V4L2_AUTO_FOCUS_RANGE_NORMAL;
            break;
        default:
            return false;
    }
    c.value = value;
    if (!xioctl(mFd, VIDIOC_S_CTRL, &c)) return true;
    if (errno != EBUSY) ALOGE("input %d, order %d: %s", mInput, what, strerror(errno));
    return false;
}

int Capture::get(Order what) {
    v4l2_control c = {};

    c.id = what == kDark ? kLowLightId : V4L2_CID_AUTO_FOCUS_STATUS;
    return xioctl(mFd, VIDIOC_G_CTRL, &c) ? 0 : c.value;
}

int Capture::focusStatus() {
    int status = get(kFocusStart);

    if (status & V4L2_AUTO_FOCUS_STATUS_REACHED) return 1;
    return status & V4L2_AUTO_FOCUS_STATUS_FAILED ? -1 : 0;
}

bool Capture::setFocusWindow(const int (&window)[4]) {
    __u16 values[4];
    v4l2_ext_control c = {};
    v4l2_ext_controls all = {};

    for (int i = 0; i < 4; i++) values[i] = window[i];
    c.id = kFocusWindowId;
    c.size = sizeof(values);
    c.p_u16 = values;
    all.which = V4L2_CTRL_WHICH_CUR_VAL;
    all.count = 1;
    all.controls = &c;
    if (!xioctl(mFd, VIDIOC_S_EXT_CTRLS, &all)) return true;
    ALOGE("input %d, focus window: %s", mInput, strerror(errno));
    return false;
}

bool Capture::dequeue(Picture* out, int timeoutMs) {
    v4l2_buffer b = {};

    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    if (xioctl(mFd, VIDIOC_DQBUF, &b)) {
        if (errno != EAGAIN || !timeoutMs) return false;
        pollfd p = {mFd, POLLIN, 0};
        if (TEMP_FAILURE_RETRY(poll(&p, 1, timeoutMs)) <= 0) {
            ALOGE("input %d: no picture within %d ms", mInput, timeoutMs);
            return false;
        }
        if (xioctl(mFd, VIDIOC_DQBUF, &b)) {
            ALOGE("input %d: %s", mInput, strerror(errno));
            return false;
        }
    }
    mSeen++;
    out->y = static_cast<const uint8_t*>(mBuffers[b.index].addr);
    out->uv = out->y + mMode.width * mMode.height;
    out->width = out->stride = mMode.width;
    out->height = mMode.height;
    out->time = b.timestamp.tv_sec * 1000000000LL + b.timestamp.tv_usec * 1000LL;
    out->index = b.index;
    return true;
}

/* a few thousand of its points will do */
int Capture::brightness(const Picture& picture) const {
    int sum = 0, count = 0;

    for (int y = 16; y < picture.height; y += picture.height / 40)
        for (int x = 8; x < picture.width; x += picture.width / 50, count++)
            sum += picture.y[y * picture.stride + x];
    return sum / count;
}

bool Capture::take(Picture* out, bool steady) {
    if (!running() || !dequeue(out, mSeen ? kNextMs : kFirstMs)) return false;

    Picture newer;
    while (dequeue(&newer, 0)) {
        give(*out);
        *out = newer;
    }
    /* a large mode keeps the exposure it has started with */
    if (!steady || (mStill && mSteady)) return true;

    for (int tries = 0; !settled(*out) && tries < kSteadyMax; tries++) {
        give(*out);
        if (!dequeue(out, kNextMs)) return false;
    }
    mSteady = true;
    return true;
}

void Capture::unsettle(int pictures) {
    mSettleFrom = mSeen + pictures;
    mBrightness = -1;
    mSteady = false;
}

bool Capture::settled(const Picture& picture) {
    int last = mBrightness;

    mBrightness = brightness(picture);
    return mSeen >= mSettleFrom && last >= 0 && abs(mBrightness - last) <= 2;
}

void Capture::give(const Picture& picture) {
    v4l2_buffer b = {};

    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = picture.index;
    if (running() && xioctl(mFd, VIDIOC_QBUF, &b)) ALOGE("buffer: %s", strerror(errno));
}
