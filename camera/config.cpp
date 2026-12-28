/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The sensors contain their own image processor, which looks after exposure
 * and white balance and takes no orders yet.  So nearly everything but focus
 * and light says "automatic" or "not available" here.
 */

#include "config.h"

#include <stdio.h>
#include <string.h>

#include <cutils/properties.h>
#include <hardware/camera3.h>
#include <log/log.h>
#include <system/graphics.h>

#include "light.h"

namespace {

/* The sensors choose their pace by the light, 8 to 17 pictures per second were
 * seen.  Android 9 passes over sizes that promise less than 20. */
constexpr int kFps = 30, kSlowFps = 7;
constexpr int kVideoFps = 15;       /* what the media profiles ask for */

/* 1/m, estimates: the sensor does not tell where its lens is */
constexpr float kNearest = 10, kHyperfocal = 0.3;

constexpr int kSmall[][2] = {{640, 480}, {352, 288}, {320, 240}, {176, 144}};
constexpr int kBig[][2] = {{2048, 1536}, {1600, 1200}, {1280, 960}, {1024, 768}};

template <typename T, size_t N>
void put(CameraMetadata* m, uint32_t tag, const T (&values)[N]) {
    if (m->update(tag, values, N)) ALOGE("metadata %#x", tag);
}

template <typename T>
void put(CameraMetadata* m, uint32_t tag, const std::vector<T>& values) {
    if (m->update(tag, values.data(), values.size())) ALOGE("metadata %#x", tag);
}

void putByte(CameraMetadata* m, uint32_t tag, uint8_t value) {
    if (m->update(tag, &value, 1)) ALOGE("metadata %#x", tag);
}

void putInt(CameraMetadata* m, uint32_t tag, int32_t value) {
    if (m->update(tag, &value, 1)) ALOGE("metadata %#x", tag);
}

void putFloat(CameraMetadata* m, uint32_t tag, float value) {
    if (m->update(tag, &value, 1)) ALOGE("metadata %#x", tag);
}

}  // namespace

bool readConfig(int input, Config* c) {
    char name[PROPERTY_KEY_MAX], value[PROPERTY_VALUE_MAX], side[8];
    int used = 0;

    snprintf(name, sizeof(name), "ro.vendor.camera.%d", input);
    if (property_get(name, value, "") <= 0) return false;
    *c = {};
    c->input = input;
    Mode& p = c->preview;
    if (sscanf(value, "%7[a-z],%d,%f,%fx%f,%dx%d%n", side, &c->orientation, &c->focal,
               &c->sensorWidth, &c->sensorHeight, &p.width, &p.height, &used) != 7 ||
        p.width < 176 || p.height < 144) {
        ALOGE("%s makes no sense: %s", name, value);
        return false;
    }
    c->front = !strcmp(side, "front");
    Mode& s = c->still;
    if (sscanf(value + used, ",%dx%d", &s.width, &s.height) != 2) s = p;
    c->focus = strstr(value + used, ",focus");
    c->light = strstr(value + used, ",light") && lightExists();
    return true;
}

std::vector<Mode> streamSizes(const Config& c) {
    std::vector<Mode> sizes = {c.preview};

    for (const auto& s : kSmall) {
        Mode m = {s[0], s[1]};
        if (m.width <= c.preview.width && m.height <= c.preview.height && !(m == c.preview))
            sizes.push_back(m);
    }
    return sizes;
}

std::vector<Mode> jpegSizes(const Config& c) {
    std::vector<Mode> sizes = {c.still};

    for (const auto& s : kBig) {
        Mode m = {s[0], s[1]};
        if (m.width < c.still.width && m.height < c.still.height && m.width > c.preview.width)
            sizes.push_back(m);
    }
    if (!(c.still == c.preview))
        for (const Mode& m : streamSizes(c)) sizes.push_back(m);
    return sizes;
}

int maxJpegSize(const Config& c) {
    /* 6 bits per point: more than quality 95 needs, plus thumbnail */
    return c.still.width * c.still.height * 3 / 4 + 128 * 1024;
}

void fillStatic(const Config& c, CameraMetadata* m) {
    putByte(m, ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL,
            ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL_LIMITED);
    putByte(m, ANDROID_COLOR_CORRECTION_AVAILABLE_ABERRATION_MODES,
            ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF);

    putByte(m, ANDROID_CONTROL_AE_AVAILABLE_ANTIBANDING_MODES,
            ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO);
    const uint8_t lights[] = {ANDROID_CONTROL_AE_MODE_ON, ANDROID_CONTROL_AE_MODE_ON_AUTO_FLASH,
                              ANDROID_CONTROL_AE_MODE_ON_ALWAYS_FLASH};
    if (c.light)
        put(m, ANDROID_CONTROL_AE_AVAILABLE_MODES, lights);
    else
        putByte(m, ANDROID_CONTROL_AE_AVAILABLE_MODES, ANDROID_CONTROL_AE_MODE_ON);
    putByte(m, ANDROID_CONTROL_AWB_AVAILABLE_MODES, ANDROID_CONTROL_AWB_MODE_AUTO);
    const uint8_t lens[] = {ANDROID_CONTROL_AF_MODE_OFF, ANDROID_CONTROL_AF_MODE_AUTO,
                            ANDROID_CONTROL_AF_MODE_MACRO};
    if (c.focus)
        put(m, ANDROID_CONTROL_AF_AVAILABLE_MODES, lens);
    else
        putByte(m, ANDROID_CONTROL_AF_AVAILABLE_MODES, ANDROID_CONTROL_AF_MODE_OFF);
    putByte(m, ANDROID_CONTROL_AVAILABLE_EFFECTS, ANDROID_CONTROL_EFFECT_MODE_OFF);
    putByte(m, ANDROID_CONTROL_AVAILABLE_SCENE_MODES, ANDROID_CONTROL_SCENE_MODE_DISABLED);
    putByte(m, ANDROID_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES,
            ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF);
    const uint8_t modes[] = {ANDROID_CONTROL_MODE_OFF, ANDROID_CONTROL_MODE_AUTO};
    put(m, ANDROID_CONTROL_AVAILABLE_MODES, modes);
    putByte(m, ANDROID_CONTROL_AE_LOCK_AVAILABLE, ANDROID_CONTROL_AE_LOCK_AVAILABLE_FALSE);
    putByte(m, ANDROID_CONTROL_AWB_LOCK_AVAILABLE, ANDROID_CONTROL_AWB_LOCK_AVAILABLE_FALSE);
    const int32_t regions[] = {0, 0, c.focus}, compensation[] = {0, 0};
    put(m, ANDROID_CONTROL_MAX_REGIONS, regions);
    put(m, ANDROID_CONTROL_AE_COMPENSATION_RANGE, compensation);
    const camera_metadata_rational_t step[] = {{0, 1}};
    put(m, ANDROID_CONTROL_AE_COMPENSATION_STEP, step);
    const int32_t rates[] = {kSlowFps, kVideoFps, kVideoFps, kVideoFps,
                             kSlowFps, kFps,      kFps,      kFps};
    put(m, ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, rates);

    putByte(m, ANDROID_EDGE_AVAILABLE_EDGE_MODES, ANDROID_EDGE_MODE_OFF);
    putByte(m, ANDROID_FLASH_INFO_AVAILABLE, c.light ? ANDROID_FLASH_INFO_AVAILABLE_TRUE
                                                     : ANDROID_FLASH_INFO_AVAILABLE_FALSE);
    putByte(m, ANDROID_HOT_PIXEL_AVAILABLE_HOT_PIXEL_MODES, ANDROID_HOT_PIXEL_MODE_OFF);
    putByte(m, ANDROID_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES,
            ANDROID_NOISE_REDUCTION_MODE_OFF);
    putByte(m, ANDROID_SHADING_AVAILABLE_MODES, ANDROID_SHADING_MODE_OFF);
    putByte(m, ANDROID_STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES,
            ANDROID_STATISTICS_FACE_DETECT_MODE_OFF);
    putInt(m, ANDROID_STATISTICS_INFO_MAX_FACE_COUNT, 0);
    putByte(m, ANDROID_STATISTICS_INFO_AVAILABLE_HOT_PIXEL_MAP_MODES,
            ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF);
    putByte(m, ANDROID_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES,
            ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF);

    const int32_t thumbnails[] = {0, 0, 160, 120, 320, 240};
    put(m, ANDROID_JPEG_AVAILABLE_THUMBNAIL_SIZES, thumbnails);
    putInt(m, ANDROID_JPEG_MAX_SIZE, maxJpegSize(c));

    putByte(m, ANDROID_LENS_FACING, c.front ? ANDROID_LENS_FACING_FRONT : ANDROID_LENS_FACING_BACK);
    putFloat(m, ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, c.focal);
    putFloat(m, ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE, c.focus ? kNearest : 0);
    putFloat(m, ANDROID_LENS_INFO_HYPERFOCAL_DISTANCE, c.focus ? kHyperfocal : 0);
    putByte(m, ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION,
            ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_UNCALIBRATED);
    putByte(m, ANDROID_LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION,
            ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF);

    putByte(m, ANDROID_REQUEST_AVAILABLE_CAPABILITIES,
            ANDROID_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE);
    putInt(m, ANDROID_REQUEST_PARTIAL_RESULT_COUNT, 1);
    putByte(m, ANDROID_REQUEST_PIPELINE_MAX_DEPTH, 4);
    putInt(m, ANDROID_REQUEST_MAX_NUM_INPUT_STREAMS, 0);
    const int32_t streams[] = {0, 3, 1};    /* raw, processed, JPEG */
    put(m, ANDROID_REQUEST_MAX_NUM_OUTPUT_STREAMS, streams);

    std::vector<int32_t> sizes;
    std::vector<int64_t> durations, stalls;
    auto add = [&](int32_t format, const Mode& s, int fps, int64_t stall) {
        const int32_t size[] = {format, s.width, s.height,
                                ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT};
        const int64_t duration[] = {format, s.width, s.height, 1000000000LL / fps};
        const int64_t wait[] = {format, s.width, s.height, stall};
        sizes.insert(sizes.end(), size, size + 4);
        durations.insert(durations.end(), duration, duration + 4);
        stalls.insert(stalls.end(), wait, wait + 4);
    };
    for (int32_t format : {HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED, HAL_PIXEL_FORMAT_YCbCr_420_888,
                           HAL_PIXEL_FORMAT_YV12})
        for (const Mode& s : streamSizes(c)) add(format, s, kFps, 0);
    /* The sensor changes over to its large mode.  Slow photos make Android set
     * them up only when it takes one. */
    for (const Mode& s : jpegSizes(c))
        add(HAL_PIXEL_FORMAT_BLOB, s, kSlowFps, s.width > c.preview.width ? 2000000000LL : 200000000LL);
    put(m, ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, sizes);
    put(m, ANDROID_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, durations);
    put(m, ANDROID_SCALER_AVAILABLE_STALL_DURATIONS, stalls);
    putFloat(m, ANDROID_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM, 4);
    putByte(m, ANDROID_SCALER_CROPPING_TYPE, ANDROID_SCALER_CROPPING_TYPE_FREEFORM);

    const int32_t area[] = {0, 0, c.still.width, c.still.height};
    const int32_t points[] = {c.still.width, c.still.height};
    const float size[] = {c.sensorWidth, c.sensorHeight};
    const int64_t longest[] = {1000000000LL};
    put(m, ANDROID_SENSOR_INFO_ACTIVE_ARRAY_SIZE, area);
    put(m, ANDROID_SENSOR_INFO_PRE_CORRECTION_ACTIVE_ARRAY_SIZE, area);
    put(m, ANDROID_SENSOR_INFO_PIXEL_ARRAY_SIZE, points);
    put(m, ANDROID_SENSOR_INFO_PHYSICAL_SIZE, size);
    put(m, ANDROID_SENSOR_INFO_MAX_FRAME_DURATION, longest);
    putByte(m, ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE, ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE_UNKNOWN);
    putInt(m, ANDROID_SENSOR_AVAILABLE_TEST_PATTERN_MODES, ANDROID_SENSOR_TEST_PATTERN_MODE_OFF);
    putInt(m, ANDROID_SENSOR_ORIENTATION, c.orientation);
    putInt(m, ANDROID_SYNC_MAX_LATENCY, ANDROID_SYNC_MAX_LATENCY_UNKNOWN);

    std::vector<int32_t> requests = {
        ANDROID_COLOR_CORRECTION_ABERRATION_MODE,
        ANDROID_CONTROL_AE_ANTIBANDING_MODE,
        ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION,
        ANDROID_CONTROL_AE_LOCK,
        ANDROID_CONTROL_AE_MODE,
        ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER,
        ANDROID_CONTROL_AE_TARGET_FPS_RANGE,
        ANDROID_CONTROL_AF_MODE,
        ANDROID_CONTROL_AF_TRIGGER,
        ANDROID_CONTROL_AWB_LOCK,
        ANDROID_CONTROL_AWB_MODE,
        ANDROID_CONTROL_CAPTURE_INTENT,
        ANDROID_CONTROL_EFFECT_MODE,
        ANDROID_CONTROL_MODE,
        ANDROID_CONTROL_SCENE_MODE,
        ANDROID_CONTROL_VIDEO_STABILIZATION_MODE,
        ANDROID_FLASH_MODE,
        ANDROID_JPEG_GPS_COORDINATES,
        ANDROID_JPEG_GPS_PROCESSING_METHOD,
        ANDROID_JPEG_GPS_TIMESTAMP,
        ANDROID_JPEG_ORIENTATION,
        ANDROID_JPEG_QUALITY,
        ANDROID_JPEG_THUMBNAIL_QUALITY,
        ANDROID_JPEG_THUMBNAIL_SIZE,
        ANDROID_LENS_FOCAL_LENGTH,
        ANDROID_LENS_OPTICAL_STABILIZATION_MODE,
        ANDROID_NOISE_REDUCTION_MODE,
        ANDROID_SCALER_CROP_REGION,
        ANDROID_SENSOR_TEST_PATTERN_MODE,
        ANDROID_STATISTICS_FACE_DETECT_MODE,
        ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE,
    };
    if (c.focus) requests.push_back(ANDROID_CONTROL_AF_REGIONS);
    put(m, ANDROID_REQUEST_AVAILABLE_REQUEST_KEYS, requests);

    std::vector<int32_t> results = requests;
    for (int32_t tag : {ANDROID_CONTROL_AE_STATE, ANDROID_CONTROL_AF_STATE,
                        ANDROID_CONTROL_AWB_STATE, ANDROID_FLASH_STATE, ANDROID_LENS_STATE,
                        ANDROID_REQUEST_PIPELINE_DEPTH, ANDROID_SENSOR_TIMESTAMP,
                        ANDROID_STATISTICS_LENS_SHADING_MAP_MODE,
                        ANDROID_STATISTICS_SCENE_FLICKER})
        results.push_back(tag);
    put(m, ANDROID_REQUEST_AVAILABLE_RESULT_KEYS, results);

    /* everything so far, and this list itself */
    std::vector<int32_t> all = {ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS};
    const camera_metadata_t* raw = m->getAndLock();
    for (size_t i = 0; i < get_camera_metadata_entry_count(raw); i++) {
        camera_metadata_ro_entry_t e;
        if (!get_camera_metadata_ro_entry(raw, i, &e)) all.push_back(e.tag);
    }
    m->unlock(raw);
    put(m, ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS, all);
}

void fillTemplate(const Config& c, int type, CameraMetadata* m) {
    uint8_t intent = ANDROID_CONTROL_CAPTURE_INTENT_PREVIEW;
    bool video = type == CAMERA3_TEMPLATE_VIDEO_RECORD || type == CAMERA3_TEMPLATE_VIDEO_SNAPSHOT;

    if (type == CAMERA3_TEMPLATE_STILL_CAPTURE)
        intent = ANDROID_CONTROL_CAPTURE_INTENT_STILL_CAPTURE;
    if (type == CAMERA3_TEMPLATE_VIDEO_RECORD)
        intent = ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_RECORD;
    if (type == CAMERA3_TEMPLATE_VIDEO_SNAPSHOT)
        intent = ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_SNAPSHOT;
    putByte(m, ANDROID_CONTROL_CAPTURE_INTENT, intent);

    putByte(m, ANDROID_COLOR_CORRECTION_ABERRATION_MODE,
            ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF);
    putByte(m, ANDROID_CONTROL_MODE, ANDROID_CONTROL_MODE_AUTO);
    putByte(m, ANDROID_CONTROL_AE_ANTIBANDING_MODE, ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO);
    putByte(m, ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_MODE_ON);
    putByte(m, ANDROID_CONTROL_AE_LOCK, ANDROID_CONTROL_AE_LOCK_OFF);
    putByte(m, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
    putInt(m, ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, 0);
    const int32_t rate[] = {video ? kFps : kSlowFps, kFps};
    put(m, ANDROID_CONTROL_AE_TARGET_FPS_RANGE, rate);
    putByte(m, ANDROID_CONTROL_AF_MODE,
            c.focus ? ANDROID_CONTROL_AF_MODE_AUTO : ANDROID_CONTROL_AF_MODE_OFF);
    const int32_t anywhere[] = {0, 0, 0, 0, 0};
    if (c.focus) put(m, ANDROID_CONTROL_AF_REGIONS, anywhere);
    putByte(m, ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AF_TRIGGER_IDLE);
    putByte(m, ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_AUTO);
    putByte(m, ANDROID_CONTROL_AWB_LOCK, ANDROID_CONTROL_AWB_LOCK_OFF);
    putByte(m, ANDROID_CONTROL_EFFECT_MODE, ANDROID_CONTROL_EFFECT_MODE_OFF);
    putByte(m, ANDROID_CONTROL_SCENE_MODE, ANDROID_CONTROL_SCENE_MODE_DISABLED);
    putByte(m, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE,
            ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF);
    putByte(m, ANDROID_FLASH_MODE, ANDROID_FLASH_MODE_OFF);
    putInt(m, ANDROID_JPEG_ORIENTATION, 0);
    putByte(m, ANDROID_JPEG_QUALITY, 92);
    putByte(m, ANDROID_JPEG_THUMBNAIL_QUALITY, 80);
    const int32_t thumbnail[] = {160, 120};
    put(m, ANDROID_JPEG_THUMBNAIL_SIZE, thumbnail);
    putFloat(m, ANDROID_LENS_FOCAL_LENGTH, c.focal);
    putByte(m, ANDROID_LENS_OPTICAL_STABILIZATION_MODE,
            ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF);
    putByte(m, ANDROID_NOISE_REDUCTION_MODE, ANDROID_NOISE_REDUCTION_MODE_OFF);
    const int32_t area[] = {0, 0, c.still.width, c.still.height};
    put(m, ANDROID_SCALER_CROP_REGION, area);
    putInt(m, ANDROID_SENSOR_TEST_PATTERN_MODE, ANDROID_SENSOR_TEST_PATTERN_MODE_OFF);
    putByte(m, ANDROID_STATISTICS_FACE_DETECT_MODE, ANDROID_STATISTICS_FACE_DETECT_MODE_OFF);
    putByte(m, ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE, ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF);
}

void fillResult(int64_t time, CameraMetadata* m) {
    if (m->update(ANDROID_SENSOR_TIMESTAMP, &time, 1)) ALOGE("no time in the result");
    putByte(m, ANDROID_CONTROL_AWB_STATE, ANDROID_CONTROL_AWB_STATE_CONVERGED);
    putByte(m, ANDROID_REQUEST_PIPELINE_DEPTH, 2);
    putByte(m, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE,
            ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF);
    putByte(m, ANDROID_STATISTICS_SCENE_FLICKER, ANDROID_STATISTICS_SCENE_FLICKER_NONE);
}
