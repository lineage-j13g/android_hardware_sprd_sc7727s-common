/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Accelerometer and proximity sensor through IIO.
 *
 * The sensors are found by the kind of value they offer, not by chip, so
 * other phones of this platform need no change here.  Values are read when
 * they are due; a sensor that nobody uses is not touched and stays off.
 */

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

#include <android-base/file.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <hardware/sensors.h>
#include <log/log.h>
#include <utils/SystemClock.h>

using android::base::ReadFileToString;
using android::base::Trim;

namespace {

enum { ACCELEROMETER, PROXIMITY, COUNT };

constexpr int64_t kSlowestNs = 1000000000;
constexpr int64_t kAccelFastestNs = 20000000;
constexpr int64_t kProximityFastestNs = 200000000;

/* Proximity counts reflected light.  Two limits, or it flickers in between. */
constexpr int kNearDefault = 60;
constexpr int kFarDefault = 40;
constexpr float kFarCm = 5.0f;

int64_t now() {
    return android::elapsedRealtimeNano();
}

bool readNumber(const std::string& path, double* value) {
    std::string text;

    if (!ReadFileToString(path, &text)) return false;
    text = Trim(text);
    char* end;
    *value = strtod(text.c_str(), &end);
    return end != text.c_str();
}

struct State {
    std::string dir;            /* empty: not there */
    bool enabled = false;
    bool changed = false;       /* on-change sensor: must report once */
    int flushes = 0;
    int64_t period = kSlowestNs;
    int64_t due = 0;
    float last = -1;
};

struct Device {
    sensors_poll_device_1 base;
    std::mutex mutex;
    std::condition_variable wake;
    State sensors[COUNT];
    double scale = 1;
    double matrix[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    int near = kNearDefault;
    int far = kFarDefault;
};

void findSensors(State* sensors) {
    for (int i = 0; i < 16; i++) {
        std::string dir = "/sys/bus/iio/devices/iio:device" + std::to_string(i) + "/";
        std::string unused;

        if (sensors[ACCELEROMETER].dir.empty() && !access((dir + "in_accel_x_raw").c_str(), F_OK))
            sensors[ACCELEROMETER].dir = dir;
        if (sensors[PROXIMITY].dir.empty()) {
            for (const char* name : {"in_proximity_raw", "in_proximity0_raw"})
                if (!access((dir + name).c_str(), F_OK)) sensors[PROXIMITY].dir = dir + name;
        }
    }
}

void readMatrix(Device* d) {
    std::string text;
    const std::string& dir = d->sensors[ACCELEROMETER].dir;

    if (!ReadFileToString(dir + "in_accel_mount_matrix", &text) &&
        !ReadFileToString(dir + "in_mount_matrix", &text))
        return;
    /* "a, b, c; d, e, f; g, h, i" */
    std::vector<std::string> numbers = android::base::Split(Trim(text), ",;");
    if (numbers.size() != 9) return;
    for (int i = 0; i < 9; i++) d->matrix[i] = atof(numbers[i].c_str());
}

bool readAccelerometer(Device* d, sensors_event_t* event) {
    const std::string& dir = d->sensors[ACCELEROMETER].dir;
    double raw[3];

    if (!readNumber(dir + "in_accel_x_raw", &raw[0]) ||
        !readNumber(dir + "in_accel_y_raw", &raw[1]) ||
        !readNumber(dir + "in_accel_z_raw", &raw[2]))
        return false;
    for (int i = 0; i < 3; i++) {
        double sum = 0;
        for (int j = 0; j < 3; j++) sum += d->matrix[i * 3 + j] * raw[j];
        event->acceleration.v[i] = (float)(sum * d->scale);
    }
    event->acceleration.status = SENSOR_STATUS_ACCURACY_MEDIUM;
    return true;
}

/* true if there is something to report */
bool readProximity(Device* d, State* s, sensors_event_t* event) {
    double raw;

    if (!readNumber(s->dir, &raw)) return false;
    float distance = s->last;
    if (raw >= d->near)
        distance = 0;
    else if (raw <= d->far || distance < 0)
        distance = kFarCm;
    if (distance == s->last && !s->changed) return false;
    s->last = distance;
    s->changed = false;
    event->distance = distance;
    return true;
}

bool valid(Device* d, int handle) {
    return handle >= 0 && handle < COUNT && !d->sensors[handle].dir.empty();
}

int activate(sensors_poll_device_t* dev, int handle, int enabled) {
    Device* d = reinterpret_cast<Device*>(dev);
    std::lock_guard<std::mutex> lock(d->mutex);

    if (!valid(d, handle)) return -EINVAL;
    State& s = d->sensors[handle];
    if (s.enabled != !!enabled) {
        s.enabled = enabled;
        s.changed = true;
        s.due = now();
        d->wake.notify_all();
    }
    return 0;
}

int batch(sensors_poll_device_1* dev, int handle, int, int64_t period, int64_t) {
    Device* d = reinterpret_cast<Device*>(dev);
    std::lock_guard<std::mutex> lock(d->mutex);

    if (!valid(d, handle)) return -EINVAL;
    int64_t fastest = handle == PROXIMITY ? kProximityFastestNs : kAccelFastestNs;
    d->sensors[handle].period = std::min(std::max(period, fastest), kSlowestNs);
    d->sensors[handle].due = now();
    d->wake.notify_all();
    return 0;
}

int setDelay(sensors_poll_device_t* dev, int handle, int64_t period) {
    return batch(reinterpret_cast<sensors_poll_device_1*>(dev), handle, 0, period, 0);
}

int flush(sensors_poll_device_1* dev, int handle) {
    Device* d = reinterpret_cast<Device*>(dev);
    std::lock_guard<std::mutex> lock(d->mutex);

    if (!valid(d, handle) || !d->sensors[handle].enabled) return -EINVAL;
    d->sensors[handle].flushes++;
    d->wake.notify_all();
    return 0;
}

int poll(sensors_poll_device_t* dev, sensors_event_t* events, int count) {
    Device* d = reinterpret_cast<Device*>(dev);
    std::unique_lock<std::mutex> lock(d->mutex);
    int filled = 0;

    for (;;) {
        int64_t next = INT64_MAX;

        for (int i = 0; i < COUNT && filled < count; i++) {
            State& s = d->sensors[i];
            sensors_event_t event = {};

            if (s.flushes) {
                s.flushes--;
                event.version = META_DATA_VERSION;
                event.type = SENSOR_TYPE_META_DATA;
                event.meta_data.what = META_DATA_FLUSH_COMPLETE;
                event.meta_data.sensor = i;
                events[filled++] = event;
                next = 0;
                continue;
            }
            if (!s.enabled) continue;
            if (s.due <= now()) {
                bool report;

                event.version = sizeof(event);
                event.sensor = i;
                event.timestamp = now();
                /* Reading takes a while.  Others may switch sensors meanwhile. */
                if (i == ACCELEROMETER) {
                    event.type = SENSOR_TYPE_ACCELEROMETER;
                    lock.unlock();
                    report = readAccelerometer(d, &event);
                    lock.lock();
                } else {
                    event.type = SENSOR_TYPE_PROXIMITY;
                    report = readProximity(d, &s, &event);
                }
                if (report && s.enabled) events[filled++] = event;
                s.due += s.period;
                if (s.due < now()) s.due = now() + s.period / 2;
            }
            if (s.enabled) next = std::min(next, s.due);
        }
        if (filled) return filled;
        if (next == INT64_MAX) {
            d->wake.wait(lock);
        } else {
            int64_t wait = next - now();
            if (wait > 0) d->wake.wait_for(lock, std::chrono::nanoseconds(wait));
        }
    }
}

int closeDevice(hw_device_t* dev) {
    delete reinterpret_cast<Device*>(dev);
    return 0;
}

int openDevice(const hw_module_t* module, const char* name, hw_device_t** out) {
    if (strcmp(name, SENSORS_HARDWARE_POLL)) return -EINVAL;

    Device* d = new Device();
    findSensors(d->sensors);
    if (!d->sensors[ACCELEROMETER].dir.empty()) {
        if (!readNumber(d->sensors[ACCELEROMETER].dir + "in_accel_scale", &d->scale))
            ALOGE("the accelerometer has no scale");
        readMatrix(d);
    }
    /* depends on the glass above the sensor, so a phone may set its own */
    d->near = android::base::GetIntProperty("ro.vendor.sensors.proximity.near", kNearDefault);
    d->far = android::base::GetIntProperty("ro.vendor.sensors.proximity.far", kFarDefault);

    d->base.common.tag = HARDWARE_DEVICE_TAG;
    d->base.common.version = SENSORS_DEVICE_API_VERSION_1_3;
    d->base.common.module = const_cast<hw_module_t*>(module);
    d->base.common.close = closeDevice;
    d->base.activate = activate;
    d->base.setDelay = setDelay;
    d->base.poll = poll;
    d->base.batch = batch;
    d->base.flush = flush;
    *out = &d->base.common;
    return 0;
}

int getSensorsList(sensors_module_t*, sensor_t const** out) {
    static sensor_t list[COUNT];
    static int count = [] {
        State found[COUNT];
        int n = 0;

        findSensors(found);
        if (!found[ACCELEROMETER].dir.empty()) {
            sensor_t& s = list[n++];
            s.name = "Accelerometer";
            s.vendor = "Linux IIO";
            s.version = 1;
            s.handle = ACCELEROMETER;
            s.type = SENSOR_TYPE_ACCELEROMETER;
            s.maxRange = 2 * GRAVITY_EARTH;
            s.resolution = 2 * GRAVITY_EARTH / 32768;
            s.power = 0.1f;
            s.minDelay = kAccelFastestNs / 1000;
            s.maxDelay = kSlowestNs / 1000;
            s.stringType = SENSOR_STRING_TYPE_ACCELEROMETER;
            s.requiredPermission = "";
            s.flags = SENSOR_FLAG_CONTINUOUS_MODE;
        }
        if (!found[PROXIMITY].dir.empty()) {
            sensor_t& s = list[n++];
            s.name = "Proximity";
            s.vendor = "Linux IIO";
            s.version = 1;
            s.handle = PROXIMITY;
            s.type = SENSOR_TYPE_PROXIMITY;
            s.maxRange = kFarCm;
            s.resolution = kFarCm;
            s.power = 1.0f;
            s.minDelay = 0;
            s.maxDelay = kSlowestNs / 1000;
            s.stringType = SENSOR_STRING_TYPE_PROXIMITY;
            s.requiredPermission = "";
            s.flags = SENSOR_FLAG_ON_CHANGE_MODE;
        }
        return n;
    }();
    *out = list;
    return count;
}

hw_module_methods_t methods = {
    .open = openDevice,
};

}  // namespace

sensors_module_t HAL_MODULE_INFO_SYM = {
    .common =
        {
            .tag = HARDWARE_MODULE_TAG,
            .version_major = 1,
            .version_minor = 0,
            .id = SENSORS_HARDWARE_MODULE_ID,
            .name = "IIO sensors",
            .author = "The LineageOS Project",
            .methods = &methods,
        },
    .get_sensors_list = getSensorsList,
};
