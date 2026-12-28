/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* A camera as an app sees it: preview on the screen, a photo, a video */

#include "camera.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <condition_variable>
#include <mutex>
#include <string>

#include <android/hardware/ICameraService.h>
#include <binder/Binder.h>
#include <binder/IMemory.h>
#include <binder/IServiceManager.h>
#include <camera/Camera.h>
#include <camera/CameraParameters.h>
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <media/mediarecorder.h>
#include <system/audio.h>
#include <system/camera.h>

using namespace android;

namespace {

int64_t now() {
    return systemTime(SYSTEM_TIME_MONOTONIC) / 1000000;
}

struct Listener : public CameraListener {
    std::mutex mutex;
    std::condition_variable changed;
    int frames = 0, errors = 0, shutters = 0;
    int focus = -1;
    int low = 255, high = 0;
    std::string photo;
    std::string path;

    void notify(int32_t type, int32_t ext1, int32_t) override {
        std::lock_guard<std::mutex> lock(mutex);
        if (type == CAMERA_MSG_ERROR) {
            printf("  camera error %d\n", ext1);
            errors++;
        }
        if (type == CAMERA_MSG_SHUTTER) shutters++;
        if (type == CAMERA_MSG_FOCUS) focus = ext1;
        changed.notify_all();
    }
    void postData(int32_t type, const sp<IMemory>& data, camera_frame_metadata_t*) override {
        std::lock_guard<std::mutex> lock(mutex);
        if (data == nullptr) return;
        const uint8_t* p = static_cast<const uint8_t*>(data->pointer());
        if ((type & CAMERA_MSG_PREVIEW_FRAME) && data->size()) {
            if (!frames && !path.empty()) {
                if (FILE* f = fopen((path + ".nv21").c_str(), "w")) {
                    fwrite(p, 1, data->size(), f);
                    fclose(f);
                }
            }
            frames++;
            for (size_t i = 0; i < data->size() / 2; i += 997) {
                low = std::min<int>(low, p[i]);
                high = std::max<int>(high, p[i]);
            }
        }
        if (type & CAMERA_MSG_COMPRESSED_IMAGE)
            photo.assign(reinterpret_cast<const char*>(p), data->size());
        changed.notify_all();
    }
    void postDataTimestamp(nsecs_t, int32_t, const sp<IMemory>&) override {}
    void postRecordingFrameHandleTimestamp(nsecs_t, native_handle_t*) override {}
    void postRecordingFrameHandleTimestampBatch(const std::vector<nsecs_t>&,
                                                const std::vector<native_handle_t*>&) override {}
};

int count;

void check(const char* what, bool ok) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    fflush(stdout);
    count += !ok;
}

}  // namespace

/* Java's camera proxy would say who the user is */
static void allowCameraUser() {
    sp<IBinder> service = defaultServiceManager()->checkService(String16("media.camera"));
    if (service != nullptr)
        interface_cast<hardware::ICameraService>(service)->notifySystemEvent(
                hardware::ICameraService::EVENT_USER_SWITCHED, {0});
}

int testCamera(int id, const char* path) {
    allowCameraUser();
    int n = Camera::getNumberOfCameras();
    printf("%d cameras\n", n);
    if (id >= n) {
        check("camera is there", false);
        return 1;
    }
    hardware::CameraInfo info;
    Camera::getCameraInfo(id, &info);
    printf("%s, turned by %d\n", info.facing ? "front" : "back", info.orientation);

    sp<Listener> listener = new Listener();
    listener->path = path;
    sp<Camera> camera =
            Camera::connect(id, String16("haltest"), Camera::USE_CALLING_UID, Camera::USE_CALLING_PID);
    check("opens", camera != nullptr);
    if (camera == nullptr) return 1;
    camera->setListener(listener);
    CameraParameters params(camera->getParameters());
    printf("preview %s\nphoto %s\nvideo %s\nfocus %s\n",
           params.get(CameraParameters::KEY_SUPPORTED_PREVIEW_SIZES),
           params.get(CameraParameters::KEY_SUPPORTED_PICTURE_SIZES),
           params.get(CameraParameters::KEY_SUPPORTED_VIDEO_SIZES),
           params.get(CameraParameters::KEY_SUPPORTED_FOCUS_MODES));

    sp<SurfaceComposerClient> client = new SurfaceComposerClient();
    sp<SurfaceControl> control = client->createSurface(String8("camera"), 480, 360,
                                                       PIXEL_FORMAT_RGBX_8888, 0);
    SurfaceComposerClient::Transaction t;
    t.setLayer(control, 0x7fff0000).setPosition(control, 0, 100).show(control).apply();
    sp<Surface> surface = control->getSurface();
    camera->setPreviewTarget(surface->getIGraphicBufferProducer());

    params.setPreviewSize(640, 480);
    check("settings", camera->setParameters(params.flatten()) == OK);
    camera->setPreviewCallbackFlags(CAMERA_FRAME_CALLBACK_FLAG_CAMERA);
    int64_t start = now();
    check("preview starts", camera->startPreview() == OK);
    {
        std::unique_lock<std::mutex> lock(listener->mutex);
        listener->changed.wait_for(lock, std::chrono::seconds(10),
                                   [&] { return listener->frames > 0; });
        printf("first picture after %lld ms\n", (long long)(now() - start));
        start = now();
        listener->changed.wait_for(lock, std::chrono::seconds(20),
                                   [&] { return listener->frames > 30; });
        printf("%d pictures, %.1f per second, brightness %d to %d\n", listener->frames,
               (listener->frames - 1) * 1000.0 / (now() - start), listener->low, listener->high);
        check("preview", listener->frames > 30 && listener->high - listener->low > 20);
    }

    for (int round = 0; round < 2; round++) {
        params = CameraParameters(camera->getParameters());
        if (round) {
            params.setPictureSize(640, 480);
            params.set(CameraParameters::KEY_ZOOM, params.getInt(CameraParameters::KEY_MAX_ZOOM) / 2);
        }
        params.set(CameraParameters::KEY_ROTATION, 90);
        camera->setParameters(params.flatten());
        int w, h;
        params.getPictureSize(&w, &h);
        listener->photo.clear();
        start = now();
        check("photo starts", camera->takePicture(CAMERA_MSG_SHUTTER | CAMERA_MSG_COMPRESSED_IMAGE)
                              == OK);
        std::unique_lock<std::mutex> lock(listener->mutex);
        listener->changed.wait_for(lock, std::chrono::seconds(15),
                                   [&] { return !listener->photo.empty(); });
        printf("%dx%d, %zu bytes after %lld ms\n", w, h, listener->photo.size(),
               (long long)(now() - start));
        check("photo", listener->photo.size() > 5000 && !listener->photo.compare(0, 2, "\xff\xd8"));
        if (FILE* f = fopen((std::string(path) + (round ? "-small.jpg" : ".jpg")).c_str(), "w")) {
            fwrite(listener->photo.data(), 1, listener->photo.size(), f);
            fclose(f);
        }
        lock.unlock();
        camera->startPreview();
    }

    /* as MediaRecorder.java does it */
    camera->setPreviewCallbackFlags(CAMERA_FRAME_CALLBACK_FLAG_NOOP);
    params.set(CameraParameters::KEY_ZOOM, 0);
    camera->setParameters(params.flatten());
    camera->unlock();
    int fd = open((std::string(path) + ".mp4").c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
    sp<MediaRecorder> recorder = new MediaRecorder(String16("haltest"));
    status_t err = recorder->setCamera(camera->remote(), camera->getRecordingProxy());
    if (!err) err = recorder->setAudioSource(AUDIO_SOURCE_CAMCORDER);
    if (!err) err = recorder->setVideoSource(VIDEO_SOURCE_CAMERA);
    if (!err) err = recorder->setOutputFormat(OUTPUT_FORMAT_MPEG_4);
    if (!err) err = recorder->setVideoFrameRate(15);
    if (!err) err = recorder->setVideoSize(640, 480);
    if (!err) err = recorder->setParameters(String8("video-param-encoding-bitrate=1500000"));
    if (!err) err = recorder->setVideoEncoder(VIDEO_ENCODER_H264);
    if (!err) err = recorder->setAudioEncoder(AUDIO_ENCODER_AAC);
    if (!err) err = recorder->setOutputFile(fd);
    if (!err) err = recorder->setPreviewSurface(surface->getIGraphicBufferProducer());
    if (!err) err = recorder->prepare();
    printf("prepared: %d\n", err);
    if (!err) err = recorder->start();
    printf("started: %d\n", err);
    if (!err) sleep(6);
    if (!err) err = recorder->stop();
    recorder->release();
    off_t size = lseek(fd, 0, SEEK_END);
    close(fd);
    printf("video: %d, %lld bytes\n", err, (long long)size);
    check("video", !err && size > 10000);
    camera->reconnect();

    camera->stopPreview();
    camera->disconnect();
    std::lock_guard<std::mutex> lock(listener->mutex);
    check("no errors", !listener->errors);
    return count != 0;
}

int testPhoto(int id, const char* path, const char* focus, const char* flash, int x, int y) {
    allowCameraUser();
    sp<Listener> listener = new Listener();
    sp<Camera> camera =
            Camera::connect(id, String16("haltest"), Camera::USE_CALLING_UID, Camera::USE_CALLING_PID);
    check("opens", camera != nullptr);
    if (camera == nullptr) return 1;
    camera->setListener(listener);
    CameraParameters params(camera->getParameters());
    printf("focus %s, areas %s\nflash %s\n", params.get(CameraParameters::KEY_SUPPORTED_FOCUS_MODES),
           params.get(CameraParameters::KEY_MAX_NUM_FOCUS_AREAS),
           params.get(CameraParameters::KEY_SUPPORTED_FLASH_MODES));

    sp<SurfaceComposerClient> client = new SurfaceComposerClient();
    sp<SurfaceControl> control = client->createSurface(String8("camera"), 480, 360,
                                                       PIXEL_FORMAT_RGBX_8888, 0);
    SurfaceComposerClient::Transaction t;
    t.setLayer(control, 0x7fff0000).setPosition(control, 0, 100).show(control).apply();
    sp<Surface> surface = control->getSurface();
    camera->setPreviewTarget(surface->getIGraphicBufferProducer());
    params.setPreviewSize(640, 480);
    params.set(CameraParameters::KEY_FLASH_MODE, flash);
    bool search = strcmp(focus, "off");
    if (search) {
        params.set(CameraParameters::KEY_FOCUS_MODE, focus);
        if (x || y) {
            char area[64];
            snprintf(area, sizeof(area), "(%d,%d,%d,%d,1000)", x - 50, y - 50, x + 50, y + 50);
            params.set(CameraParameters::KEY_FOCUS_AREAS, area);
        }
    }
    check("settings", camera->setParameters(params.flatten()) == OK);
    check("preview starts", camera->startPreview() == OK);
    sleep(3);

    if (search) {
        int64_t start = now();
        check("focus starts", camera->autoFocus() == OK);
        std::unique_lock<std::mutex> lock(listener->mutex);
        listener->changed.wait_for(lock, std::chrono::seconds(10), [&] { return listener->focus >= 0; });
        printf("focus: %s after %lld ms\n",
               listener->focus < 0 ? "no answer" : listener->focus ? "sharp" : "failed",
               (long long)(now() - start));
        check("focus answers", listener->focus >= 0);
    }

    int64_t start = now();
    check("photo starts", camera->takePicture(CAMERA_MSG_SHUTTER | CAMERA_MSG_COMPRESSED_IMAGE) == OK);
    {
        std::unique_lock<std::mutex> lock(listener->mutex);
        listener->changed.wait_for(lock, std::chrono::seconds(20),
                                   [&] { return !listener->photo.empty(); });
        printf("%zu bytes after %lld ms\n", listener->photo.size(), (long long)(now() - start));
        check("photo", listener->photo.size() > 5000);
        if (FILE* f = fopen((std::string(path) + ".jpg").c_str(), "w")) {
            fwrite(listener->photo.data(), 1, listener->photo.size(), f);
            fclose(f);
        }
    }
    camera->startPreview();
    sleep(1);
    camera->cancelAutoFocus();
    camera->stopPreview();
    camera->disconnect();
    std::lock_guard<std::mutex> lock(listener->mutex);
    check("no errors", !listener->errors);
    return count != 0;
}

int testTorch(int id, int seconds) {
    allowCameraUser();
    sp<IBinder> binder = defaultServiceManager()->checkService(String16("media.camera"));
    if (binder == nullptr) return 1;
    sp<hardware::ICameraService> service = interface_cast<hardware::ICameraService>(binder);
    sp<IBinder> me = new BBinder();
    String16 name(std::to_string(id).c_str());
    binder::Status status = service->setTorchMode(name, true, me);
    printf("on: %s\n", status.toString8().string());
    check("flashlight on", status.isOk());
    sleep(seconds);
    check("flashlight off", service->setTorchMode(name, false, me).isOk());
    return count != 0;
}
