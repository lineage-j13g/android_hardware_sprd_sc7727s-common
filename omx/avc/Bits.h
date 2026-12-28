/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_OMX_AVC_BITS_H_
#define SPRD_OMX_AVC_BITS_H_

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace sprd {

/*
 * Reads the bits of a unit without its emulation prevention bytes (H.264,
 * 7.4.1.1).  Reading behind the end gives zeros and makes ok() false.
 */
class Bits {
  public:
    /* "most" limits how much is prepared; headers are short */
    Bits(const uint8_t* data, size_t size, size_t most = SIZE_MAX);

    uint32_t u(unsigned int count);     /* up to 32 */
    bool flag() { return u(1); }
    uint32_t ue();
    int32_t se();
    /* true if something is left besides the closing bits */
    bool more() const;

    size_t position() const { return mPosition; }
    bool ok() const { return mOk; }

  private:
    std::vector<uint8_t> mBytes;
    size_t mPosition = 0;
    bool mOk = true;
};

}  // namespace sprd

#endif
