/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>

#include <vector>

/* One picture in the driver's memory: NV16, which is a plane with brightness
 * and one of the same size with pairs of Cb and Cr.  Reading it is slow,
 * because it is not cached, so nobody should do that twice. */
struct Picture {
    const uint8_t* y;
    const uint8_t* uv;
    int width, height, stride;
    int64_t time;       /* ns, CLOCK_MONOTONIC */
    int index;          /* of the buffer, for Capture::give() */
};

struct Mode {
    int width, height;
    bool operator==(const Mode& o) const { return width == o.width && height == o.height; }
};

/* The camera interface of the SoC: one video device whose inputs are the
 * sensors.  Only one of them can work at a time. */
class Capture {
  public:
    explicit Capture(int input) : mInput(input) {}
    ~Capture() { stop(); }

    /* Does nothing if that mode is already running.  From one mode to the
     * next, the sensor keeps exposure and focus. */
    bool start(const Mode& mode, bool still);
    void stop();
    bool running() const { return mStreaming; }
    const Mode& mode() const { return mMode; }

    /* The newest picture; waits for one.  With "steady", waits until the
     * sensor's exposure control has come to rest, too. */
    bool take(Picture* out, bool steady);
    void give(const Picture& picture);

    /* The light has changed.  From then on, settled() says whether the
     * brightness has come to rest with this picture. */
    void unsettle(int pictures = 3);
    bool settled(const Picture& picture);

    enum Order { kFocusStart, kFocusStop, kFocusNear, kDark };
    bool set(Order what, int value);
    int get(Order what);
    /* left, top, width, height in points of the largest picture */
    bool setFocusWindow(const int (&window)[4]);
    /* 0: at work or idle, 1: sharp, -1: failed */
    int focusStatus();

  private:
    struct Buffer {
        void* addr;
        size_t size;
    };

    void halt();
    bool dequeue(Picture* out, int timeoutMs);
    int brightness(const Picture& picture) const;

    const int mInput;
    int mFd = -1;
    Mode mMode = {};
    bool mStill = false;
    bool mStreaming = false;
    std::vector<Buffer> mBuffers;
    int mSeen = 0;          /* pictures since the start */
    int mSettleFrom = 0;    /* not before mSeen is this */
    int mBrightness = -1;   /* of the last picture asked about */
    bool mSteady = false;
};

/* Is there a sensor on that input? */
bool captureHasInput(int input);
