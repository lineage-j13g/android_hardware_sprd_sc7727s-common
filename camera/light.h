/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

/* The lamp next to the back camera: a steady light, not a flash.  It serves
 * photos and the flashlight tile, but never both. */
bool lightExists();
bool lightSet(bool on);
