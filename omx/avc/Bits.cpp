/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Bits.h"

#include <algorithm>

namespace sprd {

Bits::Bits(const uint8_t* data, size_t size, size_t most) {
    int zeros = 0;

    mBytes.reserve(std::min(size, most));
    for (size_t i = 0; i < size && mBytes.size() < most; i++) {
        if (zeros >= 2 && data[i] == 3) {
            zeros = 0;
            continue;
        }
        zeros = data[i] ? 0 : zeros + 1;
        mBytes.push_back(data[i]);
    }
}

uint32_t Bits::u(unsigned int count) {
    uint32_t value = 0;

    if (mPosition + count > mBytes.size() * 8) {
        mOk = false;
        mPosition = mBytes.size() * 8;
        return 0;
    }
    for (; count; count--, mPosition++)
        value = value << 1 | (mBytes[mPosition / 8] >> (7 - mPosition % 8) & 1);
    return value;
}

uint32_t Bits::ue() {
    unsigned int zeros = 0;

    while (mOk && !u(1)) zeros++;
    if (!mOk || zeros > 31) {
        mOk = false;
        return 0;
    }
    return (1u << zeros) - 1 + u(zeros);
}

int32_t Bits::se() {
    uint32_t value = ue();

    return value & 1 ? static_cast<int32_t>(value / 2 + 1) : -static_cast<int32_t>(value / 2);
}

bool Bits::more() const {
    size_t last = mBytes.size();

    while (last && !mBytes[last - 1]) last--;
    if (!last) return false;
    size_t end = last * 8 - 1;
    for (uint8_t byte = mBytes[last - 1]; !(byte & 1); byte >>= 1) end--;
    return mPosition < end;
}

}  // namespace sprd
