/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_OMX_VSP_DEVICE_H_
#define SPRD_OMX_VSP_DEVICE_H_

#include "avc/Vsp.h"

namespace android {

/* The codec behind /dev/sprd_vsp.  Several decoders take turns. */
class VspDevice : public sprd::VspPort {
  public:
    VspDevice();
    ~VspDevice() override;
    bool ready() const { return mRegisters; }

    bool take(unsigned int level) override;
    void give() override;
    void reset() override;
    uint32_t read(uint32_t reg) override { return mRegisters[reg / 4]; }
    void write(uint32_t reg, uint32_t value) override { mRegisters[reg / 4] = value; }
    void settle() override;
    int wait() override;
    void sleep(unsigned int us) override;

  private:
    int mFd;
    volatile uint32_t* mRegisters = nullptr;
};

}  // namespace android

#endif
