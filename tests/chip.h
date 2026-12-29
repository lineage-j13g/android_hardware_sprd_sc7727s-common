/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_TESTS_CHIP_H_
#define SPRD_TESTS_CHIP_H_

#include <stdint.h>

#include <vector>

/* the right pictures: Y, Cb, Cr one after the other, without borders */
struct Reference {
    int width = 0, height = 0;
    std::vector<std::vector<uint8_t>> pictures;
    size_t most = 12;           /* so many are kept */
};

int testChip(const std::vector<uint8_t>& stream, const Reference& right);

#endif
