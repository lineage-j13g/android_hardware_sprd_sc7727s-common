/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

int testCamera(int id, const char* path);
/* One photo, FILE.jpg: focused at (x,y), -1000 to 1000, if a focus mode is
 * given; "flash" is a flash mode */
int testPhoto(int id, const char* path, const char* focus, const char* flash, int x, int y);
/* The flashlight, for as many seconds */
int testTorch(int id, int seconds);
