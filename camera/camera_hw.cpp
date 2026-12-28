/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Cameras: V4L2 pictures into Android's buffers, by the CPU.
 *
 * The camera interface delivers YUV 4:2:2 in the sensor's size.  A small mode
 * feeds preview and video, a large one the photos; for a photo the sensor
 * changes over, which takes about a second, and preview stands still.  Before
 * that, the small mode has to find the exposure, which the large one keeps.
 *
 * One thread per open camera takes the requests one after the other.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <Exif.h>
#include <cutils/properties.h>
#include <gralloc_handle.h>
#include <hardware/camera3.h>
#include <hardware/camera_common.h>
#include <log/log.h>
#include <sync/sync.h>
#include <ui/GraphicBufferMapper.h>
#include <ui/Rect.h>

#include "capture.h"
#include "config.h"
#include "control.h"
#include "light.h"
#include "picture.h"

using android::GraphicBufferMapper;
using android::Rect;
using android::hardware::camera::common::V1_0::helper::ExifUtils;

namespace {

constexpr size_t kQueue = 3;                /* requests that wait */
constexpr int kBuffers = 4;                 /* of a stream, with the HAL */
constexpr int kFenceMs = 1000;
constexpr std::chrono::seconds kIdle(3);    /* then the sensor goes off */

constexpr uint32_t kCpu = GRALLOC_USAGE_SW_WRITE_OFTEN;

struct Request {
    uint32_t frame;
    CameraMetadata settings;
    std::vector<camera3_stream_buffer_t> buffers;
};

struct Device {
    camera3_device_t base;
    Config config;
    Capture capture;
    Control control;
    const camera3_callback_ops_t* callbacks = nullptr;
    camera_metadata_t* templates[CAMERA3_TEMPLATE_COUNT] = {};
    CameraMetadata last;                    /* settings of the previous request */

    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::unique_ptr<Request>> queue;
    bool busy = false;                      /* a request is in work */
    bool quit = false;
    bool broken = false;
    std::thread worker;

    explicit Device(const Config& c) : config(c), capture(c.input), control(config, &capture) {}
};

/* The sensor interface exists once, whichever camera uses it.  The flashlight
 * is only to be had while none does. */
std::mutex gOpenMutex;
bool gOpen;
bool gTorch;
const camera_module_callbacks_t* gCallbacks;

const std::vector<Config>& cameras();

void tellTorch(int status) {
    char id[4];

    if (!gCallbacks || !gCallbacks->torch_mode_status_change) return;
    for (size_t i = 0; i < cameras().size(); i++) {
        if (!cameras()[i].light) continue;
        snprintf(id, sizeof(id), "%zu", i);
        gCallbacks->torch_mode_status_change(gCallbacks, id, status);
    }
}

Device* toDevice(const camera3_device_t* d) {
    return static_cast<Device*>(d->priv);
}

/* ---- one request ---- */

bool isJpeg(const camera3_stream_buffer_t& b) {
    return b.stream->format == HAL_PIXEL_FORMAT_BLOB;
}

void notifyError(Device* d, int code, uint32_t frame, camera3_stream_t* stream = nullptr) {
    camera3_notify_msg_t msg = {};
    msg.type = CAMERA3_MSG_ERROR;
    msg.message.error.frame_number = frame;
    msg.message.error.error_stream = stream;
    msg.message.error.error_code = code;
    d->callbacks->notify(d->callbacks, &msg);
}

void sendBuffers(Device* d, uint32_t frame, const camera3_stream_buffer_t* buffers, size_t count,
                 const camera_metadata_t* metadata) {
    camera3_capture_result_t result = {};
    result.frame_number = frame;
    result.result = metadata;
    result.partial_result = metadata ? 1 : 0;
    result.num_output_buffers = count;
    result.output_buffers = buffers;
    d->callbacks->process_capture_result(d->callbacks, &result);
}

/* nothing of it can be had */
void failRequest(Device* d, Request* r) {
    notifyError(d, CAMERA3_MSG_ERROR_REQUEST, r->frame);
    for (camera3_stream_buffer_t& b : r->buffers) {
        b.status = CAMERA3_BUFFER_STATUS_ERROR;
        b.release_fence = b.acquire_fence;  /* maybe not waited for */
        b.acquire_fence = -1;
    }
    sendBuffers(d, r->frame, r->buffers.data(), r->buffers.size(), nullptr);
}

/* the request's cut-out, in points of this picture */
Rect16 cropOf(const Device* d, const CameraMetadata& settings, const Picture& p) {
    Rect16 c = {0, 0, p.width, p.height};
    camera_metadata_ro_entry e = settings.find(ANDROID_SCALER_CROP_REGION);

    if (e.count == 4 && e.data.i32[2] > 0 && e.data.i32[3] > 0) {
        const Mode& all = d->config.still;
        c.x = (int64_t)e.data.i32[0] * p.width / all.width;
        c.y = (int64_t)e.data.i32[1] * p.height / all.height;
        c.width = (int64_t)e.data.i32[2] * p.width / all.width;
        c.height = (int64_t)e.data.i32[3] * p.height / all.height;
    }
    return c;
}

std::string property(const char* name, const char* fallback) {
    char value[PROPERTY_VALUE_MAX];
    property_get(name, value, fallback);
    return value;
}

bool writeJpeg(const CameraMetadata& settings, const Picture& p, const Rect16& crop, bool lit,
               int width, int height, uint8_t* out, size_t size) {
    if (size <= sizeof(camera3_jpeg_blob_t)) return false;
    size_t room = size - sizeof(camera3_jpeg_blob_t);

    std::vector<uint8_t> thumbnail;
    camera_metadata_ro_entry e = settings.find(ANDROID_JPEG_THUMBNAIL_SIZE);
    if (e.count == 2 && e.data.i32[0] > 0 && e.data.i32[1] > 0) {
        int w = e.data.i32[0], h = e.data.i32[1];
        e = settings.find(ANDROID_JPEG_THUMBNAIL_QUALITY);
        thumbnail.resize(48 * 1024);        /* Exif has 64 KB for everything */
        thumbnail.resize(pictureToJpeg(p, crop, w, h, e.count ? e.data.u8[0] : 80, nullptr, 0,
                                       thumbnail.data(), thumbnail.size()));
    }

    std::unique_ptr<ExifUtils> exif(ExifUtils::create());
    const uint8_t* app1 = nullptr;
    size_t app1Size = 0;
    if (exif->initialize() && exif->setFromMetadata(settings, width, height) &&
        exif->setMake(property("ro.product.manufacturer", "Android")) &&
        exif->setModel(property("ro.product.model", "Android")) &&
        exif->setFlash(lit) &&
        exif->generateApp1(thumbnail.empty() ? nullptr : thumbnail.data(), thumbnail.size())) {
        app1 = exif->getApp1Buffer();
        app1Size = exif->getApp1Length();
    } else {
        ALOGW("photo without Exif data");
    }

    e = settings.find(ANDROID_JPEG_QUALITY);
    int quality = e.count ? e.data.u8[0] : 92;
    size_t used = 0;
    for (; !used && quality > 0; quality -= 20)
        used = pictureToJpeg(p, crop, width, height, quality, app1, app1Size, out, room);
    if (!used) return false;

    camera3_jpeg_blob_t blob = {};
    blob.jpeg_blob_id = CAMERA3_JPEG_BLOB_ID;
    blob.jpeg_size = used;
    memcpy(out + room, &blob, sizeof(blob));
    return true;
}

bool fillBuffer(Device* d, const Request* r, const Picture& p, const camera3_stream_buffer_t& b,
                bool lit) {
    GraphicBufferMapper& mapper = GraphicBufferMapper::get();
    buffer_handle_t handle = *b.buffer;
    int width = b.stream->width, height = b.stream->height;
    Rect16 crop = cropOf(d, r->settings, p);
    bool ok = false;
    void* addr = nullptr;

    if (isJpeg(b)) {
        /* the stream has the picture's size, the buffer the file's */
        size_t size = gralloc_handle(handle)->width;
        if (mapper.lock(handle, kCpu, Rect((uint32_t)size, 1u), &addr) || !addr) return false;
        ok = writeJpeg(r->settings, p, crop, lit, width, height, static_cast<uint8_t*>(addr),
                       size);
    } else {
        const gralloc_handle_t* h = gralloc_handle(handle);
        android_ycbcr yuv = {};
        switch (h->format) {
            case HAL_PIXEL_FORMAT_YCbCr_420_888:
            case HAL_PIXEL_FORMAT_YCrCb_420_SP:
            case HAL_PIXEL_FORMAT_YV12:
                if (mapper.lockYCbCr(handle, kCpu, Rect(width, height), &yuv) || !yuv.y)
                    return false;
                ok = pictureToYuv(p, crop, yuv, width, height);
                break;
            case HAL_PIXEL_FORMAT_RGBA_8888:
            case HAL_PIXEL_FORMAT_RGBX_8888:
                if (mapper.lock(handle, kCpu, Rect(width, height), &addr) || !addr) return false;
                ok = pictureToRgba(p, crop, static_cast<uint8_t*>(addr), h->stride, width, height);
                break;
            default:
                ALOGE("buffer format %#x", h->format);
                return false;
        }
    }
    mapper.unlock(handle);
    return ok;
}

/* The picture for a request.  A photo waits for the light and the exposure. */
bool takePicture(Device* d, const Request* r, bool photo, bool large, Picture* p) {
    const Config& c = d->config;
    Capture& capture = d->capture;

    if (!photo) return capture.start(large ? c.still : c.preview, large) && capture.take(p, false);

    /* several in a row without the light: the first one's exposure is good */
    if (large && capture.running() && capture.mode() == c.still &&
        !d->control.wantsLight(r->settings))
        return capture.take(p, !c.focus);

    if (!capture.start(c.preview, false) || !capture.take(p, true)) return false;
    d->control.measure();
    if (d->control.wantsLight(r->settings) && !d->control.lit()) {
        d->control.light(true);
        capture.give(*p);
        if (!capture.take(p, true)) return false;
    }
    if (!large) return true;
    capture.give(*p);
    /* the back camera's large mode takes over everything as it is */
    return capture.start(c.still, true) && capture.take(p, !c.focus);
}

void process(Device* d, Request* r) {
    const Config& c = d->config;
    bool photo = false, large = false;
    Picture p;

    for (const camera3_stream_buffer_t& b : r->buffers) {
        photo |= isJpeg(b);
        large |= (int)b.stream->width > c.preview.width || (int)b.stream->height > c.preview.height;
    }

    d->control.begin(r->settings, !large && d->capture.running() &&
                                          d->capture.mode() == c.preview);
    bool ok = takePicture(d, r, photo, large, &p);
    if (!ok) {
        /* once more from the start; a photo rather small than not at all */
        ALOGW("trying again");
        d->capture.stop();
        ok = takePicture(d, r, photo, large, &p);
        if (!ok && large) {
            d->capture.stop();
            ok = d->capture.start(c.preview, false) && d->capture.take(&p, photo);
        }
    }
    if (!ok) {
        d->control.reset();
        d->capture.stop();
        failRequest(d, r);
        notifyError(d, CAMERA3_MSG_ERROR_DEVICE, 0);
        std::lock_guard<std::mutex> lock(d->mutex);
        d->broken = true;
        return;
    }

    if (!large) d->control.look(p);
    CameraMetadata states;
    d->control.report(&states);
    camera_metadata_entry flash = states.find(ANDROID_FLASH_STATE);
    bool lit = flash.count && flash.data.u8[0] == ANDROID_FLASH_STATE_FIRED;
    if (photo) d->control.light(false);     /* a torch stays on */

    camera3_notify_msg_t shutter = {};
    shutter.type = CAMERA3_MSG_SHUTTER;
    shutter.message.shutter.frame_number = r->frame;
    shutter.message.shutter.timestamp = p.time;
    d->callbacks->notify(d->callbacks, &shutter);

    /* preview first, a photo takes its time */
    for (bool jpeg : {false, true}) {
        for (camera3_stream_buffer_t& b : r->buffers) {
            if (isJpeg(b) != jpeg) continue;
            bool filled = true;
            if (b.acquire_fence >= 0) {
                filled = !sync_wait(b.acquire_fence, kFenceMs);
                close(b.acquire_fence);
                b.acquire_fence = -1;
            }
            filled = filled && fillBuffer(d, r, p, b, lit);
            b.release_fence = -1;
            b.status = filled ? CAMERA3_BUFFER_STATUS_OK : CAMERA3_BUFFER_STATUS_ERROR;
            if (!filled) {
                ALOGE("a buffer of %ux%u, format %#x, stays empty", b.stream->width,
                      b.stream->height, b.stream->format);
                notifyError(d, CAMERA3_MSG_ERROR_BUFFER, r->frame, b.stream);
            }
            sendBuffers(d, r->frame, &b, 1, nullptr);
        }
    }
    d->capture.give(p);

    fillResult(p.time, &r->settings);
    r->settings.append(states);
    const camera_metadata_t* metadata = r->settings.getAndLock();
    sendBuffers(d, r->frame, nullptr, 0, metadata);
    r->settings.unlock(metadata);
}

void work(Device* d) {
    std::unique_lock<std::mutex> lock(d->mutex);

    while (!d->quit) {
        if (d->queue.empty()) {
            /* memory and power back, when nobody wants pictures */
            if (!d->changed.wait_for(lock, kIdle, [d] { return d->quit || !d->queue.empty(); })) {
                d->control.reset();
                d->capture.stop();
            }
            d->changed.wait(lock, [d] { return d->quit || !d->queue.empty(); });
            continue;
        }
        std::unique_ptr<Request> r = std::move(d->queue.front());
        d->queue.pop_front();
        d->busy = true;
        bool broken = d->broken;
        lock.unlock();
        d->changed.notify_all();
        if (broken)
            failRequest(d, r.get());
        else
            process(d, r.get());
        lock.lock();
        d->busy = false;
        d->changed.notify_all();
    }
    d->control.reset();
    d->capture.stop();
}

/* ---- camera3_device_ops ---- */

int initialize(const camera3_device_t* dev, const camera3_callback_ops_t* callbacks) {
    toDevice(dev)->callbacks = callbacks;
    return 0;
}

int configureStreams(const camera3_device_t* dev, camera3_stream_configuration_t* list) {
    Device* d = toDevice(dev);
    int jpegs = 0, others = 0;

    if (!list || !list->num_streams || !list->streams) return -EINVAL;
    for (uint32_t i = 0; i < list->num_streams; i++) {
        camera3_stream_t* s = list->streams[i];
        const Mode& most = s->format == HAL_PIXEL_FORMAT_BLOB ? d->config.still : d->config.preview;
        if (s->stream_type != CAMERA3_STREAM_OUTPUT || s->rotation != CAMERA3_STREAM_ROTATION_0 ||
            (int)s->width > most.width || (int)s->height > most.height) {
            ALOGE("no stream of type %d, %ux%u, format %#x", s->stream_type, s->width, s->height,
                  s->format);
            return -EINVAL;
        }
        switch (s->format) {
            case HAL_PIXEL_FORMAT_BLOB:
                jpegs++;
                break;
            case HAL_PIXEL_FORMAT_RGBA_8888:    /* what Google's video encoders want */
            case HAL_PIXEL_FORMAT_RGBX_8888:
            case HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED:
            case HAL_PIXEL_FORMAT_YCbCr_420_888:
            case HAL_PIXEL_FORMAT_YV12:
                others++;
                break;
            default:
                ALOGE("no stream with format %#x", s->format);
                return -EINVAL;
        }
    }
    if (jpegs > 1 || others > 3) return -EINVAL;
    for (uint32_t i = 0; i < list->num_streams; i++) {
        list->streams[i]->usage = GRALLOC_USAGE_HW_CAMERA_WRITE | kCpu;
        list->streams[i]->max_buffers = list->streams[i]->format == HAL_PIXEL_FORMAT_BLOB
                                                ? 1 : kBuffers;
    }

    std::unique_lock<std::mutex> lock(d->mutex);
    d->changed.wait(lock, [d] { return d->queue.empty() && !d->busy; });
    d->last.clear();
    d->control.restart();
    return 0;
}

const camera_metadata_t* defaultSettings(const camera3_device_t* dev, int type) {
    Device* d = toDevice(dev);

    if (type < CAMERA3_TEMPLATE_PREVIEW || type > CAMERA3_TEMPLATE_VIDEO_SNAPSHOT) return nullptr;
    if (!d->templates[type]) {
        CameraMetadata m;
        fillTemplate(d->config, type, &m);
        d->templates[type] = m.release();
    }
    return d->templates[type];
}

int processRequest(const camera3_device_t* dev, camera3_capture_request_t* request) {
    Device* d = toDevice(dev);

    if (!request || request->input_buffer || !request->num_output_buffers) return -EINVAL;
    if (request->settings) d->last = request->settings;
    if (d->last.isEmpty()) return -EINVAL;

    std::unique_ptr<Request> r(new Request());
    r->frame = request->frame_number;
    r->settings = d->last;
    r->buffers.assign(request->output_buffers,
                      request->output_buffers + request->num_output_buffers);

    std::unique_lock<std::mutex> lock(d->mutex);
    d->changed.wait(lock, [d] { return d->queue.size() < kQueue; });
    if (d->broken) return -ENODEV;
    d->queue.push_back(std::move(r));
    d->changed.notify_all();
    return 0;
}

void dump(const camera3_device_t* dev, int fd) {
    Device* d = toDevice(dev);
    std::lock_guard<std::mutex> lock(d->mutex);

    dprintf(fd, "input %d: %zu requests wait, %s, %s\n", d->config.input, d->queue.size(),
            d->busy ? "one in work" : "idle", d->broken ? "broken" : "fine");
}

int flush(const camera3_device_t* dev) {
    Device* d = toDevice(dev);
    std::deque<std::unique_ptr<Request>> dropped;
    std::unique_lock<std::mutex> lock(d->mutex);

    dropped.swap(d->queue);
    lock.unlock();
    d->changed.notify_all();
    for (auto& r : dropped) failRequest(d, r.get());
    lock.lock();
    d->changed.wait(lock, [d] { return d->queue.empty() && !d->busy; });
    return 0;
}

camera3_device_ops_t deviceOps = {
    .initialize = initialize,
    .configure_streams = configureStreams,
    .register_stream_buffers = nullptr,
    .construct_default_request_settings = defaultSettings,
    .process_capture_request = processRequest,
    .get_metadata_vendor_tag_ops = nullptr,
    .dump = dump,
    .flush = flush,
    .reserved = {},
};

/* ---- module ---- */

const std::vector<Config>& cameras() {
    static const std::vector<Config> found = [] {
        std::vector<Config> list;
        for (int input = 0; input < 2; input++) {
            Config c;
            if (!readConfig(input, &c)) continue;
            if (!captureHasInput(input)) {
                ALOGE("no sensor on input %d", input);
                continue;
            }
            list.push_back(c);
        }
        return list;
    }();
    return found;
}

int deviceClose(hw_device_t* dev) {
    Device* d = toDevice(reinterpret_cast<camera3_device_t*>(dev));

    {
        std::lock_guard<std::mutex> lock(d->mutex);
        d->quit = true;
    }
    d->changed.notify_all();
    d->worker.join();
    for (camera_metadata_t* t : d->templates)
        if (t) free_camera_metadata(t);
    delete d;
    std::lock_guard<std::mutex> lock(gOpenMutex);
    gOpen = false;
    tellTorch(TORCH_MODE_STATUS_AVAILABLE_OFF);
    return 0;
}

int moduleOpen(const hw_module_t* module, const char* id, hw_device_t** out) {
    size_t n = atoi(id);

    if (n >= cameras().size()) return -EINVAL;
    {
        std::lock_guard<std::mutex> lock(gOpenMutex);
        if (gOpen) return -EUSERS;
        gOpen = true;
        if (gTorch) lightSet(false);
        gTorch = false;
        tellTorch(TORCH_MODE_STATUS_NOT_AVAILABLE);
    }
    Device* d = new Device(cameras()[n]);
    d->base.common.tag = HARDWARE_DEVICE_TAG;
    d->base.common.version = CAMERA_DEVICE_API_VERSION_3_3;
    d->base.common.module = const_cast<hw_module_t*>(module);
    d->base.common.close = deviceClose;
    d->base.ops = &deviceOps;
    d->base.priv = d;
    d->worker = std::thread(work, d);
    *out = &d->base.common;
    return 0;
}

int numberOfCameras() {
    return cameras().size();
}

int cameraInfo(int id, camera_info* info) {
    static camera_metadata_t* metadata[2];
    static char other[2][2] = {"1", "0"};
    static char* conflicts[2] = {other[0], other[1]};

    if (id < 0 || id >= numberOfCameras()) return -EINVAL;
    const Config& c = cameras()[id];
    if (!metadata[id]) {
        CameraMetadata m;
        fillStatic(c, &m);
        metadata[id] = m.release();
    }
    info->facing = c.front ? CAMERA_FACING_FRONT : CAMERA_FACING_BACK;
    info->orientation = c.orientation;
    info->device_version = CAMERA_DEVICE_API_VERSION_3_3;
    info->static_camera_characteristics = metadata[id];
    info->resource_cost = 100;
    info->conflicting_devices = &conflicts[id];
    info->conflicting_devices_length = numberOfCameras() - 1;
    return 0;
}

int setCallbacks(const camera_module_callbacks_t* callbacks) {
    std::lock_guard<std::mutex> lock(gOpenMutex);
    gCallbacks = callbacks;
    return 0;
}

int setTorch(const char* id, bool on) {
    size_t n = atoi(id);

    if (n >= cameras().size()) return -EINVAL;
    if (!cameras()[n].light) return -ENOSYS;
    std::lock_guard<std::mutex> lock(gOpenMutex);
    if (gOpen) return -EBUSY;
    if (!lightSet(on)) return -EINVAL;
    gTorch = on;
    tellTorch(on ? TORCH_MODE_STATUS_AVAILABLE_ON : TORCH_MODE_STATUS_AVAILABLE_OFF);
    return 0;
}

hw_module_methods_t methods = {
    .open = moduleOpen,
};

}  // namespace

__attribute__((visibility("default"))) camera_module_t HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = CAMERA_MODULE_API_VERSION_2_4,
        .hal_api_version = HARDWARE_HAL_API_VERSION,
        .id = CAMERA_HARDWARE_MODULE_ID,
        .name = "SC8830 cameras",
        .author = "The LineageOS Project",
        .methods = &methods,
        .dso = nullptr,
        .reserved = {0},
    },
    .get_number_of_cameras = numberOfCameras,
    .get_camera_info = cameraInfo,
    .set_callbacks = setCallbacks,
    .get_vendor_tag_ops = nullptr,
    .open_legacy = nullptr,
    .set_torch_mode = setTorch,
    .init = nullptr,
    .reserved = {0},
};
