/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SC8830_HALTEST_VIDEO_H_
#define SC8830_HALTEST_VIDEO_H_

/*
 * Decodes a plain H.264 file (.264) with the phone's codec and with Android's
 * software decoder, and compares picture by picture.
 */
int testVideo(const char* file);
/* the chip alone, in several ways, against the software decoder */
int testChipWith(const char* file);
/* encodes a drawn scene with the chip and in software, decodes it and compares;
 * "save": the beginning of the names under which the chip's streams are kept */
int testEncoder(const char* save);

#endif
