/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>

#include "capture.h"
#include "config.h"

/*
 * Focus and light, from one request to the next.
 *
 * The sensor searches the best place for its lens by itself, but only while
 * the small mode runs.  The lens stays there for the photo.  Exposure is the
 * sensor's business, too: with the light on, one waits until the brightness
 * has settled, which the large mode then keeps.
 */
class Control {
  public:
    Control(const Config& config, Capture* capture) : mConfig(config), mCapture(capture) {}

    /* What the request orders.  The small mode is running if "live". */
    void begin(const CameraMetadata& settings, bool live);
    /* A picture of the small mode has come */
    void look(const Picture& picture);
    /* Is it dark?  Only worth asking when the exposure has settled. */
    void measure();
    /* Does this photo need the light? */
    bool wantsLight(const CameraMetadata& settings);
    void light(bool on);     /* and the exposure has to settle again */
    bool lit() const { return mLight; }
    /* The states that go with the picture */
    void report(CameraMetadata* result) const;
    /* New streams.  The light may already be on for the photo they are for. */
    void restart();
    /* The sensor goes off */
    void reset();

  private:
    enum class Focus { kIdle, kWaiting, kMoving, kSharp, kFailed };

    bool automaticLight(const CameraMetadata& settings) const;
    void startFocus(const CameraMetadata& settings);
    bool moveLens();
    void endFocus(Focus result);

    const Config& mConfig;
    Capture* const mCapture;
    uint8_t mFocusMode = 0;
    Focus mFocus = Focus::kIdle;
    int64_t mFocusSince = 0;
    int64_t mFocusNotBefore = 0;    /* the light has just gone on */
    int mWindow[4] = {};            /* left, top, width, height */
    bool mFocusLight = false;
    bool mTorch = false;            /* the light is on by request */
    bool mLight = false;            /* is on */
    bool mDark = false;
    int mLooks = 0;
    int64_t mMeteringSince = 0;     /* 0: no order to prepare for a photo */
    int64_t mPreparedAt = 0;        /* the light waits for the photo */
};
