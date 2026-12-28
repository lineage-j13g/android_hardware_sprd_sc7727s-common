/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Android's GPS service without Java.  Positions are not printed, only that
 * there is one: logs get passed on. */

#include "gps.h"

#include <stdio.h>
#include <unistd.h>

#include <atomic>

#include <android/hardware/gnss/1.0/IGnss.h>

using namespace android;
using namespace android::hardware::gnss::V1_0;
using hardware::hidl_bitfield;
using hardware::hidl_string;
using hardware::Return;
using hardware::Void;

namespace {

struct Callback : public IGnssCallback {
    std::atomic<int> positions{0}, reports{0}, sentences{0}, seen{0}, engine{0};

    Return<void> gnssLocationCb(const GnssLocation& l) override {
        positions++;
        printf("  a position, good to %.0f m\n", l.horizontalAccuracyMeters);
        return Void();
    }
    Return<void> gnssStatusCb(GnssStatusValue status) override {
        printf("  status %d\n", (int)status);
        if (status == GnssStatusValue::ENGINE_ON) engine++;
        return Void();
    }
    Return<void> gnssSvStatusCb(const GnssSvStatus& s) override {
        int heard = 0;
        for (uint32_t i = 0; i < s.numSvs; i++) heard += s.gnssSvList[i].cN0Dbhz > 0;
        if (heard != seen || !reports) printf("  %d satellites heard\n", heard);
        seen = heard;
        reports++;
        return Void();
    }
    Return<void> gnssNmeaCb(int64_t, const hidl_string&) override {
        sentences++;
        return Void();
    }
    Return<void> gnssSetCapabilitesCb(hidl_bitfield<Capabilities> c) override {
        printf("  capabilities %#x\n", (unsigned)c);
        return Void();
    }
    Return<void> gnssAcquireWakelockCb() override { return Void(); }
    Return<void> gnssReleaseWakelockCb() override { return Void(); }
    Return<void> gnssRequestTimeCb() override { return Void(); }
    Return<void> gnssSetSystemInfoCb(const GnssSystemInfo&) override { return Void(); }
};

}  // namespace

int testGps(int seconds) {
    sp<IGnss> gnss = IGnss::getService();
    if (gnss == nullptr) {
        printf("FAIL no GPS service\n");
        return 1;
    }
    sp<Callback> callback = new Callback();
    bool ok = gnss->setCallback(callback);
    printf("%s connects to the daemon\n", ok ? "PASS" : "FAIL");
    if (!ok) return 1;
    sleep(2);
    ok = gnss->setPositionMode(IGnss::GnssPositionMode::STANDALONE,
                               IGnss::GnssPositionRecurrence::RECURRENCE_PERIODIC, 1000, 0, 0);
    ok = gnss->start() && ok;
    printf("%s starts\n", ok ? "PASS" : "FAIL");
    fflush(stdout);
    for (int i = 0; i < seconds && callback->positions < 3; i++) sleep(1);
    printf("%d reports, %d sentences, %d positions\n", (int)callback->reports,
           (int)callback->sentences, (int)callback->positions);
    printf("%s the receiver answers\n", callback->reports ? "PASS" : "FAIL");
    printf("%s position (needs open sky and some minutes)\n", callback->positions ? "PASS" : "FAIL");
    gnss->stop();
    sleep(2);
    gnss->cleanup();
    return !callback->positions;
}
