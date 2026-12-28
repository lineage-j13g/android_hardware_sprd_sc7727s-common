/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>

#include <string>
#include <vector>

#include <system/graphics.h>

#include "capture.h"

struct Rect16 {
    int x, y, width, height;
};

/* Copies the part "crop" of a picture into an Android buffer and scales it.
 * The crop is cut further to the output's proportions. */
bool pictureToYuv(const Picture& in, const Rect16& crop, const android_ycbcr& out, int width,
                  int height);
bool pictureToRgba(const Picture& in, const Rect16& crop, uint8_t* out, int stride, int width,
                   int height);

/* Returns the number of bytes, or 0 if they do not fit into max */
size_t pictureToJpeg(const Picture& in, const Rect16& crop, int width, int height, int quality,
                     const uint8_t* app1, size_t app1Size, uint8_t* out, size_t max);
