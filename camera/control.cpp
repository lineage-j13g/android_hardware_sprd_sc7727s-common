/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "control.h"

#include <algorithm>

#include <log/log.h>
#include <utils/Timers.h>

#include "light.h"

namespace {

constexpr int64_t kMs = 1000000;
constexpr int64_t kLightSettles = 800 * kMs;    /* what the vendor allows, too */
constexpr int64_t kFocusStart = 2500 * kMs;     /* the lens may still be on its way */
constexpr int64_t kFocusMost = 5000 * kMs;
constexpr int64_t kMeteringMost = 1500 * kMs;
constexpr int64_t kPrepared = 3000 * kMs;       /* then nobody takes the photo */
constexpr int kWindow = 256;                    /* points of the largest picture */
constexpr int kLightPictures = 6;               /* until brightness means something */
constexpr int kDarkEvery = 8;                   /* pictures */

int64_t now() {
    return systemTime(SYSTEM_TIME_MONOTONIC);
}

uint8_t byteOf(const CameraMetadata& m, uint32_t tag, uint8_t fallback) {
    camera_metadata_ro_entry e = m.find(tag);
    return e.count ? e.data.u8[0] : fallback;
}

void putByte(CameraMetadata* m, uint32_t tag, uint8_t value) {
    if (m->update(tag, &value, 1)) ALOGE("metadata %#x", tag);
}

}  // namespace

bool Control::automaticLight(const CameraMetadata& s) const {
    if (!mConfig.light) return false;
    uint8_t ae = byteOf(s, ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_MODE_ON);
    return ae == ANDROID_CONTROL_AE_MODE_ON_ALWAYS_FLASH ||
           (ae == ANDROID_CONTROL_AE_MODE_ON_AUTO_FLASH && mDark);
}

bool Control::wantsLight(const CameraMetadata& s) {
    if (!mConfig.light) return false;
    uint8_t ae = byteOf(s, ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_MODE_ON);
    if (ae == ANDROID_CONTROL_AE_MODE_ON || ae == ANDROID_CONTROL_AE_MODE_OFF)
        return mTorch || byteOf(s, ANDROID_FLASH_MODE, 0) == ANDROID_FLASH_MODE_SINGLE;
    return automaticLight(s);
}

void Control::light(bool on) {
    if (!mConfig.light) return;
    on |= mTorch;
    if (on != mLight && lightSet(on)) {
        mLight = on;
        mCapture->unsettle(kLightPictures);
    }
    if (!on) mPreparedAt = 0;
}

void Control::restart() {
    if (mFocus == Focus::kMoving && mCapture->running())
        mCapture->set(Capture::kFocusStop, 1);
    mFocus = Focus::kIdle;
    if (mFocusLight && !mPreparedAt) light(false);
    mFocusLight = false;
}

void Control::reset() {
    restart();
    mTorch = false;
    mLooks = 0;
    mMeteringSince = 0;
    light(false);
}

void Control::startFocus(const CameraMetadata& s) {
    camera_metadata_ro_entry e = s.find(ANDROID_CONTROL_AF_REGIONS);
    const Mode& all = mConfig.still;

    for (int& value : mWindow) value = 0;
    if (mFocus == Focus::kMoving) mCapture->set(Capture::kFocusStop, 1);
    if (e.count >= 5 && e.data.i32[4] > 0) {
        int x = (e.data.i32[0] + e.data.i32[2]) / 2 - kWindow / 2;
        int y = (e.data.i32[1] + e.data.i32[3]) / 2 - kWindow / 2;
        mWindow[0] = std::max(0, std::min(x, all.width - kWindow));
        mWindow[1] = std::max(0, std::min(y, all.height - kWindow));
        mWindow[2] = mWindow[3] = kWindow;
    }
    mFocus = Focus::kWaiting;
    mFocusSince = now();
    mFocusNotBefore = 0;
    /* it needs something to see */
    if (!mLight && mDark && automaticLight(s)) {
        light(true);
        mFocusLight = mLight;
        mFocusSince = mFocusNotBefore = now() + kLightSettles;
    }
}

/* false: not yet, the lens is busy */
bool Control::moveLens() {
    return mCapture->set(Capture::kFocusNear, mFocusMode == ANDROID_CONTROL_AF_MODE_MACRO) &&
           mCapture->setFocusWindow(mWindow) && mCapture->set(Capture::kFocusStart, 1);
}

void Control::endFocus(Focus result) {
    if (mFocus == Focus::kMoving && result != Focus::kSharp)
        mCapture->set(Capture::kFocusStop, 1);
    mFocus = result;
    if (mFocusLight) {
        mFocusLight = false;
        if (!mMeteringSince && !mPreparedAt) light(false);
    }
}

void Control::begin(const CameraMetadata& s, bool live) {
    uint8_t ae = byteOf(s, ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_MODE_ON);
    bool torch = mConfig.light && byteOf(s, ANDROID_FLASH_MODE, 0) == ANDROID_FLASH_MODE_TORCH &&
                 (ae == ANDROID_CONTROL_AE_MODE_ON || ae == ANDROID_CONTROL_AE_MODE_OFF);
    if (torch != mTorch) {
        mTorch = torch;
        light(torch);
    }

    if (mConfig.focus) {
        uint8_t mode = byteOf(s, ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_MODE_OFF);
        uint8_t trigger = byteOf(s, ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AF_TRIGGER_IDLE);
        if (mode != mFocusMode) {
            endFocus(Focus::kIdle);
            mFocusMode = mode;
        }
        if (trigger == ANDROID_CONTROL_AF_TRIGGER_CANCEL)
            endFocus(Focus::kIdle);
        else if (trigger == ANDROID_CONTROL_AF_TRIGGER_START &&
                 mode != ANDROID_CONTROL_AF_MODE_OFF)
            startFocus(s);
        if (live && mFocus == Focus::kWaiting && now() >= mFocusNotBefore) {
            if (moveLens()) {
                mFocus = Focus::kMoving;
                mFocusSince = now();
            } else if (now() - mFocusSince > kFocusStart) {
                ALOGW("focus does not start");
                endFocus(Focus::kFailed);
            }
        }
    }

    uint8_t prepare = byteOf(s, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER,
                             ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
    if (prepare == ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_START) {
        if (automaticLight(s) && !mLight)
            light(true);
        else
            mCapture->unsettle(2);
        mPreparedAt = 0;
        mMeteringSince = now();
    } else if (prepare == ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_CANCEL) {
        mMeteringSince = 0;
        if (!mFocusLight) light(false);
    }
}

void Control::look(const Picture& picture) {
    if (mFocus == Focus::kMoving) {
        int status = mCapture->focusStatus();
        if (status > 0)
            endFocus(Focus::kSharp);
        else if (status < 0 || now() - mFocusSince > kFocusMost)
            endFocus(Focus::kFailed);
    }
    if (mMeteringSince &&
        (mCapture->settled(picture) || now() - mMeteringSince > kMeteringMost)) {
        mMeteringSince = 0;
        if (mLight && !mTorch) mPreparedAt = now();
    }
    if (mPreparedAt && now() - mPreparedAt > kPrepared) light(false);
    if (mLooks++ % kDarkEvery == 0) measure();
}

void Control::measure() {
    if (mConfig.light && !mLight) mDark = mCapture->get(Capture::kDark) > 0;
}

void Control::report(CameraMetadata* m) const {
    uint8_t state = ANDROID_CONTROL_AF_STATE_INACTIVE;
    bool searching = mFocus == Focus::kWaiting || mFocus == Focus::kMoving;

    if (searching) state = ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN;
    if (mFocus == Focus::kSharp) state = ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED;
    if (mFocus == Focus::kFailed) state = ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
    putByte(m, ANDROID_CONTROL_AF_STATE, state);
    putByte(m, ANDROID_LENS_STATE,
            searching ? ANDROID_LENS_STATE_MOVING : ANDROID_LENS_STATE_STATIONARY);

    state = ANDROID_CONTROL_AE_STATE_CONVERGED;
    if (mConfig.light && mDark && !mLight) state = ANDROID_CONTROL_AE_STATE_FLASH_REQUIRED;
    if (mMeteringSince) state = ANDROID_CONTROL_AE_STATE_PRECAPTURE;
    putByte(m, ANDROID_CONTROL_AE_STATE, state);

    state = ANDROID_FLASH_STATE_UNAVAILABLE;
    if (mConfig.light) state = mLight ? ANDROID_FLASH_STATE_FIRED : ANDROID_FLASH_STATE_READY;
    putByte(m, ANDROID_FLASH_STATE, state);
}
