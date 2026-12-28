/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * What Broadcom's GPS daemon and its library, built for Android 5, miss in
 * Android 9.
 *
 * The daemon can use the motion sensors to help itself along.  The classes for
 * that have changed since, so it is told that there are none.
 */

#include <pthread.h>
#include <stdlib.h>

#define OLD_NAME(name) __asm__(name) __attribute__((visibility("default")))

/* ---- STLport: std::__node_alloc ---- */

void* allocateNode(size_t& size) OLD_NAME("_ZNSt12__node_alloc11_M_allocateERj");
void freeNode(void* node, size_t size) OLD_NAME("_ZNSt12__node_alloc13_M_deallocateEPvj");

void* allocateNode(size_t& size) {
    void* node = malloc(size);
    if (!node) abort();
    return node;
}

void freeNode(void* node, size_t) {
    free(node);
}

/* ---- OpenSSL ---- */

extern "C" __attribute__((visibility("default"))) void* CRYPTO_malloc(int size, const char*, int) {
    return size > 0 ? malloc(size) : nullptr;
}

/* modes and options, all of them optional */
extern "C" __attribute__((visibility("default"))) long SSL_CTX_ctrl(void*, int, long, void*) {
    return 0;
}

/* ---- android::SensorManager ---- */

struct Manager;

/* what android::sp<> looks like to its callers */
struct Queue {
    void* pointer;
    Queue() : pointer(nullptr) {}
    ~Queue() {}
};

extern "C" {
/* of android::Singleton<SensorManager> */
extern pthread_mutex_t singletonLock OLD_NAME("_ZN7android9SingletonINS_13SensorManagerEE5sLockE");
extern Manager* singleton OLD_NAME("_ZN7android9SingletonINS_13SensorManagerEE9sInstanceE");
}
pthread_mutex_t singletonLock = PTHREAD_MUTEX_INITIALIZER;
Manager* singleton = nullptr;

Manager* construct(Manager* self) OLD_NAME("_ZN7android13SensorManagerC1Ev");
const void* defaultSensor(Manager*, int) OLD_NAME("_ZN7android13SensorManager16getDefaultSensorEi");
ssize_t sensorList(const Manager*, const void* const** list)
        OLD_NAME("_ZNK7android13SensorManager13getSensorListEPPKPKNS_6SensorE");
Queue createQueue(Manager*) OLD_NAME("_ZN7android13SensorManager16createEventQueueEv");

Manager* construct(Manager* self) {
    return self;
}

const void* defaultSensor(Manager*, int) {
    return nullptr;
}

ssize_t sensorList(const Manager*, const void* const** list) {
    *list = nullptr;
    return 0;
}

Queue createQueue(Manager*) {
    return Queue();
}

/* ---- android::Sensor and SensorEventQueue ---- */

/* The linker wants them, but without a sensor there is nothing to call them
 * for.  All of them return a number, an error, or a reference. */
static const void* const kNothing[4] = {};

#define NEVER(number, name)                       \
    const void* never##number() OLD_NAME(name);   \
    const void* never##number() { return kNothing; }

NEVER(1, "_ZNK7android6Sensor7getNameEv")
NEVER(2, "_ZNK7android6Sensor9getVendorEv")
#undef NEVER

#define NEVER(number, name)                       \
    int never##number() OLD_NAME(name);           \
    int never##number() { return -1; }

NEVER(3, "_ZNK7android6Sensor7getTypeEv")
NEVER(4, "_ZNK7android6Sensor9getHandleEv")
NEVER(5, "_ZNK7android6Sensor11getMinDelayEv")
NEVER(6, "_ZNK7android6Sensor11getMaxValueEv")
NEVER(7, "_ZNK7android6Sensor13getPowerUsageEv")
NEVER(8, "_ZNK7android6Sensor13getResolutionEv")
NEVER(9, "_ZN7android16SensorEventQueue4readEP12ASensorEventj")
NEVER(10, "_ZNK7android16SensorEventQueue5getFdEv")
NEVER(11, "_ZNK7android16SensorEventQueue12enableSensorEPKNS_6SensorE")
NEVER(12, "_ZNK7android16SensorEventQueue12setEventRateEPKNS_6SensorEx")
NEVER(13, "_ZNK7android16SensorEventQueue13disableSensorEPKNS_6SensorE")
