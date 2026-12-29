/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_TESTS_USB_H_
#define SPRD_TESTS_USB_H_

/* own: nothing of Android's Java part runs, and the kernel has dummy_hcd */
int testUsb(bool own);

#endif
