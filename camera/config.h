/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <vector>

#include <CameraMetadata.h>

#include "capture.h"

using android::hardware::camera::common::V1_0::helper::CameraMetadata;

/* What the phone's tree says about one camera */
struct Config {
    int input;
    bool front;
    int orientation;            /* degrees, clockwise */
    float focal;                /* mm */
    float sensorWidth, sensorHeight;
    Mode preview, still;        /* may be the same */
    bool focus, light;
};

/*
 * ro.vendor.camera.<input>=<back|front>,<orientation>,<focal length>,
 *                          <sensor width>x<height>,<mode>[,<mode>][,focus][,light]
 * Lengths are in mm.  A mode is <width>x<height>: first the one for preview
 * and video, then the one for photos.  "focus": the lens moves; "light": the
 * lamp called "torch" is next to it.
 */
bool readConfig(int input, Config* out);

/* Sizes that get made from the preview mode, and from the photo mode */
std::vector<Mode> streamSizes(const Config& config);
std::vector<Mode> jpegSizes(const Config& config);
int maxJpegSize(const Config& config);

/* What Android asks before it opens the camera */
void fillStatic(const Config& config, CameraMetadata* out);
/* Settings for a CAMERA3_TEMPLATE_* */
void fillTemplate(const Config& config, int type, CameraMetadata* out);
/* The request's settings become what the picture was taken with.  Focus and
 * light come from Control::report(). */
void fillResult(int64_t time, CameraMetadata* settings);
