/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Uses the hardware the way Android does, without Java:
 *
 *   haltest screen           colours, one layer over another, a YUV layer
 *   haltest images           gives the GPU a buffer of each format
 *   haltest gpumemory        takes 48 MB for the GPU while files fill the rest
 *   haltest sound [out]      a tone of 440 Hz, 2 seconds
 *   haltest record [RATE [CHANNELS [FILE]]]
 *                            3 seconds from the microphone, prints the level
 *   haltest yuv              the GPU reads YUV buffers; the emulator cannot
 *   haltest sensors          both sensors for 3 seconds
 *   haltest light            brightness up and down
 *   haltest vibrator         300 ms
 *   haltest wifi NAME KEY    joins a network through wpa_supplicant's HAL
 *   haltest hotspot IF       starts the hotspot "haltest", key "haltest123"
 *   haltest clicks [FILE]    short sounds; with FILE recorded by the microphone
 *   haltest usb [own]        switches through what USB can do; "own": in the
 *                            emulator, which then is its own computer
 *   haltest codecs           starts and stops the H.264 decoder
 *   haltest video FILE...    decodes .264 files with the codec and in software
 *   haltest chip FILE        looks for the reason of wrong pictures from the codec
 *   haltest encode [NAME]    encodes a scene with the codec and in software; keeps
 *                            the codec's streams as NAME-WIDTHxHEIGHT.264
 *   haltest camera N FILE    preview, FILE.jpg, FILE-small.jpg and FILE.mp4
 *   haltest photo N FILE FOCUS FLASH [X Y]
 *                            FILE.jpg; FOCUS is off, auto or macro, FLASH off,
 *                            on, auto or torch, X and Y -1000 to 1000
 *   haltest torch N SECONDS  the flashlight
 *   haltest gps SECONDS      looks for satellites
 *   haltest permissions      stands in for Java's permission service, which
 *                            sound and cameras ask, on a system without Java
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

#define EGL_EGLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <android/hardware/light/2.0/ILight.h>
#include <android/hardware/sensors/1.0/ISensors.h>
#include <android/hardware/vibrator/1.0/IVibrator.h>
#include <android/hardware/wifi/hostapd/1.0/IHostapd.h>
#include <android/hardware/wifi/supplicant/1.1/ISupplicant.h>
#include <android/hardware/wifi/supplicant/1.0/ISupplicantStaIface.h>
#include <android/hardware/wifi/supplicant/1.0/ISupplicantStaNetwork.h>
#include <binder/IAppOpsService.h>
#include <binder/IPCThreadState.h>
#include <binder/IPermissionController.h>
#include <binder/IProcessInfoService.h>
#include <binder/IServiceManager.h>
#include <binder/MemoryBase.h>
#include <binder/MemoryHeapBase.h>
#include <binder/ProcessState.h>
#include <gui/ISurfaceComposer.h>
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <media/AudioRecord.h>
#include <media/AudioSystem.h>
#include <media/AudioTrack.h>
#include <media/ICrypto.h>
#include <media/MediaCodecBuffer.h>
#include <media/stagefright/MediaCodec.h>
#include <media/stagefright/foundation/ALooper.h>
#include <media/stagefright/foundation/AMessage.h>
#include <system/window.h>
#include <ui/DisplayInfo.h>

#include "camera.h"
#include "gps.h"
#include "planes.h"
#include "usb.h"
#include "video.h"

using namespace android;
using hardware::hidl_vec;
using hardware::Return;

namespace {

int result(const char* what, bool ok) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    fflush(stdout);
    return !ok;
}

/* ---- screen ---- */

struct Layer {
    sp<SurfaceControl> control;
    sp<Surface> surface;
};

bool create(const sp<SurfaceComposerClient>& client, const char* name, int w, int h, int format,
            int z, Layer* layer) {
    layer->control = client->createSurface(String8(name), w, h, format, 0);
    if (layer->control == nullptr || !layer->control->isValid()) return false;
    layer->surface = layer->control->getSurface();
    SurfaceComposerClient::Transaction t;
    t.setLayer(layer->control, z).show(layer->control).apply();
    return true;
}

bool fill(Layer* layer, uint32_t colour) {
    ANativeWindow_Buffer buffer;

    if (layer->surface->lock(&buffer, nullptr) != OK) return false;
    for (int y = 0; y < buffer.height; y++) {
        uint32_t* line = (uint32_t*)buffer.bits + y * buffer.stride;
        for (int x = 0; x < buffer.width; x++) line[x] = colour;
    }
    return layer->surface->unlockAndPost() == OK;
}

/* video layers are filled through the buffer itself */
bool fillYuv(Layer* layer, int w, int h, uint8_t y, uint8_t u, uint8_t v) {
    ANativeWindow* window = layer->surface.get();
    ANativeWindowBuffer* raw;
    int fence;

    if (native_window_api_connect(window, NATIVE_WINDOW_API_CPU) ||
        native_window_set_buffers_dimensions(window, w, h) ||
        native_window_set_buffers_format(window, HAL_PIXEL_FORMAT_YCrCb_420_SP) ||
        native_window_set_scaling_mode(window, NATIVE_WINDOW_SCALING_MODE_SCALE_TO_WINDOW) ||
        native_window_set_usage(window, GRALLOC_USAGE_SW_WRITE_OFTEN | GRALLOC_USAGE_HW_COMPOSER))
        return false;
    if (window->dequeueBuffer(window, &raw, &fence)) return false;
    if (fence >= 0) close(fence);
    sp<GraphicBuffer> buffer = GraphicBuffer::from(raw);
    android_ycbcr planes;
    if (buffer->lockYCbCr(GRALLOC_USAGE_SW_WRITE_OFTEN, &planes) != OK) return false;
    for (int i = 0; i < h; i++) memset((uint8_t*)planes.y + i * planes.ystride, y, w);
    for (int i = 0; i < h / 2; i++)
        for (int j = 0; j < w / 2; j++) {
            size_t at = i * planes.cstride + j * planes.chroma_step;
            ((uint8_t*)planes.cb)[at] = u;
            ((uint8_t*)planes.cr)[at] = v;
        }
    buffer->unlock();
    return window->queueBuffer(window, raw, -1) == 0;
}

int testScreen() {
    sp<SurfaceComposerClient> client = new SurfaceComposerClient;
    sp<IBinder> display(SurfaceComposerClient::getBuiltInDisplay(
            ISurfaceComposer::eDisplayIdMain));
    DisplayInfo info;
    Layer back, front, video;
    int bad = 0;

    if (client->initCheck() != OK || SurfaceComposerClient::getDisplayInfo(display, &info) != OK)
        return result("connect to SurfaceFlinger", false);
    printf("screen %ux%u %.1f Hz\n", info.w, info.h, info.fps);
    /* Android puts a video below the app, whose window has a hole there */
    bad += result("video layer",
                  create(client, "video", info.w, info.h, PIXEL_FORMAT_RGBX_8888, 0x7ffffff0,
                         &video) &&
                          fillYuv(&video, info.w, info.h, 41, 240, 110));
    printf("blue, a video of the size of the screen\n");
    sleep(3);
    bad += result("window with holes over it",
                  create(client, "front", info.w, info.h, PIXEL_FORMAT_RGBA_8888, 0x7ffffff1,
                         &front) &&
                          fill(&front, 0x80008000));
    printf("a darker blue with green\n");
    sleep(3);
    bad += result("one full screen layer over all",
                  create(client, "back", info.w, info.h, PIXEL_FORMAT_RGBX_8888, 0x7ffffff2,
                         &back) &&
                          fill(&back, 0xff0000ff));
    SurfaceComposerClient::Transaction().hide(front.control).hide(video.control).apply();
    printf("red\n");
    sleep(3);
    return bad;
}

/* What the GPU can use as a texture: windows, and videos it has to scale.
 * Mesa 21.1 has no YCrCb_420_SP, which only the display takes. */
int testImages() {
    static const struct {
        const char* name;
        int format;
        int usage;
    } kFormats[] = {
            {"RGBA_8888", HAL_PIXEL_FORMAT_RGBA_8888, GRALLOC_USAGE_HW_RENDER},
            {"RGBX_8888", HAL_PIXEL_FORMAT_RGBX_8888, GRALLOC_USAGE_HW_RENDER},
            {"RGB_565", HAL_PIXEL_FORMAT_RGB_565, GRALLOC_USAGE_HW_RENDER},
            {"YV12", HAL_PIXEL_FORMAT_YV12, 0},
            {"YCbCr_420_888", HAL_PIXEL_FORMAT_YCbCr_420_888, 0},
            {"camera", HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED, GRALLOC_USAGE_HW_CAMERA_WRITE},
    };
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    int bad = 0;

    if (!eglInitialize(display, nullptr, nullptr)) return result("start EGL", false);
    for (const auto& f : kFormats) {
        sp<GraphicBuffer> buffer = new GraphicBuffer(
                640, 360, f.format, 1,
                f.usage | GRALLOC_USAGE_HW_TEXTURE | GRALLOC_USAGE_SW_WRITE_OFTEN);
        EGLint keep[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
        EGLImageKHR image = EGL_NO_IMAGE_KHR;
        if (buffer->initCheck() == OK)
            image = eglCreateImageKHR(display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                                      (EGLClientBuffer)buffer->getNativeBuffer(), keep);
        bad += result(f.name, image != EGL_NO_IMAGE_KHR);
        if (image != EGL_NO_IMAGE_KHR) eglDestroyImageKHR(display, image);
    }
    return bad;
}

int testGpuMemory() {
    static const EGLint kConfig[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                                     EGL_OPENGL_ES2_BIT, EGL_NONE};
    static const EGLint kContext[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    static const EGLint kSurface[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig config;
    EGLint found = 0;
    std::vector<uint32_t> pixels(512 * 512, 0xff00ff00);

    if (!eglInitialize(display, nullptr, nullptr) ||
        !eglChooseConfig(display, kConfig, &config, 1, &found) || !found)
        return result("start EGL", false);
    EGLSurface surface = eglCreatePbufferSurface(display, config, kSurface);
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, kContext);
    if (!eglMakeCurrent(display, surface, surface, context)) return result("use EGL", false);
    if (system("dd if=/dev/block/mmcblk0 of=/dev/null bs=1048576 count=600 2>/dev/null"))
        printf("the internal storage could not be read\n");
    system("grep -E 'MemFree|^Cached' /proc/meminfo");
    for (int i = 0; i < 48; i++) {
        GLuint texture;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 512, 512, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     pixels.data());
        GLenum error = glGetError();
        if (error) {
            printf("texture %d: error %#x\n", i, error);
            return result("48 textures of 1 MB", false);
        }
    }
    return result("48 textures of 1 MB", true);
}

/* ---- sound ---- */

constexpr int kRate = 48000;

int testSound(int device) {
    std::vector<int16_t> tone(kRate * 2 * 2);
    for (size_t i = 0; i < tone.size() / 2; i++)
        tone[i * 2] = tone[i * 2 + 1] = (int16_t)(12000 * sin(2 * M_PI * 440 * i / kRate));

    sp<AudioTrack> track = new AudioTrack(AUDIO_STREAM_MUSIC, kRate, AUDIO_FORMAT_PCM_16_BIT,
                                          AUDIO_CHANNEL_OUT_STEREO, 0);
    if (track->initCheck() != OK) return result("open an output", false);
    AudioSystem::initStreamVolume(AUDIO_STREAM_MUSIC, 0, 15);
    AudioSystem::setStreamVolumeIndex(AUDIO_STREAM_MUSIC, 15, AUDIO_DEVICE_OUT_DEFAULT);
    if (device)
        AudioSystem::setDeviceConnectionState((audio_devices_t)device,
                                              AUDIO_POLICY_DEVICE_STATE_AVAILABLE, "", "test");
    track->start();
    ssize_t size = tone.size() * sizeof(tone[0]);
    ssize_t done = track->write(tone.data(), size);
    track->stop();
    sleep(1);
    printf("underruns %u, routed to %#x\n", track->getUnderrunFrames(),
           AudioSystem::getDevicesForStream(AUDIO_STREAM_MUSIC));
    if (device)
        AudioSystem::setDeviceConnectionState((audio_devices_t)device,
                                              AUDIO_POLICY_DEVICE_STATE_UNAVAILABLE, "", "test");
    return result("play a tone", done == size);
}

int testRecord(uint32_t rate, int channels, const char* file) {
    const uint32_t seconds = 3;
    std::vector<int16_t> samples(rate * channels * seconds);
    /* apps ask this first */
    size_t least = 0;
    status_t asked = AudioRecord::getMinFrameCount(&least, rate, AUDIO_FORMAT_PCM_16_BIT,
                                                   audio_channel_in_mask_from_count(channels));
    if (asked != OK || least < rate / 100 || least > rate) return result("buffer size", false);
    sp<AudioRecord> record = new AudioRecord(
            AUDIO_SOURCE_MIC, rate, AUDIO_FORMAT_PCM_16_BIT,
            audio_channel_in_mask_from_count(channels), String16("haltest"));
    if (record->initCheck() != OK || record->start() != OK) return result("open an input", false);
    ssize_t size = samples.size() * sizeof(samples[0]);
    ssize_t done = record->read(samples.data(), size);
    record->stop();
    double sum = 0, mean = 0;
    int peak = 0;
    /* the first half second holds the click of switching it on */
    const size_t skip = samples.size() / 6;
    for (size_t i = skip; i < samples.size(); i++) {
        sum += (double)samples[i] * samples[i];
        mean += samples[i];
        peak = std::max(peak, abs(samples[i]));
    }
    printf("%u Hz, %d channels: level %.0f, peak %d of 32767, offset %.0f\n", rate, channels,
           sqrt(sum / (samples.size() - skip)), peak, mean / (samples.size() - skip));
    if (file) {
        FILE* f = fopen(file, "wb");
        if (f) {
            fwrite(samples.data(), 1, size, f);
            fclose(f);
        }
    }
    return result("record", done == size);
}

/* short sounds as from the keyboard */
class Player {
  public:
    explicit Player(const std::vector<int16_t>& sound) {
        sp<MemoryHeapBase> heap = new MemoryHeapBase(sound.size() * 2);
        mMemory = new MemoryBase(heap, 0, sound.size() * 2);
        memcpy(mMemory->pointer(), sound.data(), sound.size() * 2);
        mLength = sound.size() * 1000 / kRate;
        AudioSystem::initStreamVolume(AUDIO_STREAM_MUSIC, 0, 15);
        AudioSystem::setStreamVolumeIndex(AUDIO_STREAM_MUSIC, 15, AUDIO_DEVICE_OUT_DEFAULT);
    }
    /* the next one can start "every" ms later */
    bool play(int count, int every) {
        std::vector<sp<AudioTrack>> tracks;
        for (int i = 0; i < count; i++) {
            sp<AudioTrack> track = new AudioTrack(AUDIO_STREAM_MUSIC, kRate,
                                                  AUDIO_FORMAT_PCM_16_BIT,
                                                  AUDIO_CHANNEL_OUT_MONO, mMemory);
            if (track->initCheck() != OK) return false;
            track->start();
            tracks.push_back(track);
            if (tracks.size() > 4) tracks.erase(tracks.begin());
            usleep(every * 1000);
        }
        usleep((mLength + 300) * 1000);
        return true;
    }

  private:
    sp<IMemory> mMemory;
    int mLength;
};

std::vector<int16_t> tone(int ms, int hz) {
    std::vector<int16_t> sound(kRate / 1000 * ms);
    const size_t edge = kRate / 1000;
    for (size_t i = 0; i < sound.size(); i++) {
        const float loud = std::min(1.0f, std::min(i, sound.size() - i) / float(edge));
        sound[i] = (int16_t)(12000 * loud * sin(2 * M_PI * hz * i / kRate));
    }
    return sound;
}

int testClicks() {
    Player player(tone(20, 1000));
    for (int wait : {0, 100, 200, 500, 1000, 2000, 4000, 5000, 100, 100, 100}) {
        usleep(wait * 1000);
        if (!player.play(1, 0)) return result("open an output", false);
    }
    return result("clicks", true);
}

/* keeps the memory and both processors busy */
class Load {
  public:
    Load() {
        for (std::thread& t : mThreads)
            t = std::thread([this]() {
                std::vector<char> from(4 << 20, 1), to(4 << 20);
                while (!mStop) memcpy(to.data(), from.data(), from.size());
            });
    }
    ~Load() {
        mStop = true;
        for (std::thread& t : mThreads) t.join();
    }

  private:
    std::atomic<bool> mStop{false};
    std::thread mThreads[2];
};

/*
 * Plays clicks and tones in several situations and records them with the
 * microphone: what the loudspeaker really does with them.  The order is in
 * tests/clicks.py, which looks at the file.
 */
int testClicksHeard(const char* file) {
    constexpr int kSeconds = 60;
    std::vector<int16_t> heard(kRate * kSeconds);
    std::atomic<size_t> count{0};
    std::atomic<bool> stop{false};
    sp<AudioRecord> record = new AudioRecord(AUDIO_SOURCE_MIC, kRate, AUDIO_FORMAT_PCM_16_BIT,
                                             AUDIO_CHANNEL_IN_MONO, String16("haltest"));
    if (record->initCheck() != OK || record->start() != OK) return result("open an input", false);
    std::thread recorder([&]() {
        while (!stop && count + kRate / 10 <= heard.size()) {
            const ssize_t done = record->read(&heard[count], kRate / 10 * 2);
            if (done <= 0) break;
            count += done / 2;
        }
    });
    auto mark = [&](const char* what) {
        printf("%.2f %s\n", count / float(kRate), what);
        fflush(stdout);
    };
    bool ok = true;
    usleep(1000000);
    {
        Player click(tone(20, 1000)), high(tone(4, 3000)), steady(tone(1500, 1000));
        mark("clicks");
        ok &= click.play(5, 700);
        mark("short");
        ok &= high.play(5, 700);
        mark("fast");
        ok &= click.play(12, 120);
        mark("tone");
        ok &= steady.play(1, 1500);
        {
            Load load;
            usleep(300000);
            mark("clicks-load");
            ok &= click.play(5, 700);
            mark("tone-load");
            ok &= steady.play(1, 1500);
        }
        usleep(18000000);               /* longer than the output stays on */
        mark("clicks-standby");
        ok &= click.play(4, 700);
    }
    mark("end");
    stop = true;
    recorder.join();
    record->stop();
    FILE* f = fopen(file, "wb");
    ok &= f && fwrite(heard.data(), 2, count, f) == count;
    if (f) fclose(f);
    return result("clicks played and recorded", ok);
}

/* Planes given to the GPU byte by byte, as browsers do with their own decoders */
int testUploads() {
    static const char kVertex[] =
            "attribute vec2 p; varying vec2 t;\n"
            "void main() { t = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
    static const char kFragment[] =
            "precision mediump float; uniform sampler2D s; varying vec2 t;\n"
            "void main() { gl_FragColor = vec4(texture2D(s, t).r, 0.0, 0.0, 1.0); }\n";
    int bad = 0;
    GLuint program = glCreateProgram();
    for (GLenum type : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        GLuint shader = glCreateShader(type);
        const char* text = type == GL_VERTEX_SHADER ? kVertex : kFragment;
        glShaderSource(shader, 1, &text, nullptr);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "p");
    glLinkProgram(program);
    glUseProgram(program);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (GLenum format : {GL_LUMINANCE, GL_RED_EXT}) {
        for (auto size : {std::make_pair(101, 180), {202, 360}, {203, 360}, {360, 640}, {406, 720},
                          {608, 1080}, {1080, 1920}}) {
            const int w = size.first, h = size.second;
            std::vector<uint8_t> plane(w * h);
            GLuint texture;
            uint8_t seen[4][4] = {};
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            for (GLenum side : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T})
                glTexParameteri(GL_TEXTURE_2D, side, GL_CLAMP_TO_EDGE);
            for (GLenum filter : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER})
                glTexParameteri(GL_TEXTURE_2D, filter, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, format, GL_UNSIGNED_BYTE, nullptr);
            bool good = true;
            for (int round = 0; round < 3; round++) {
                /* four quarters, each time other ones */
                static const uint8_t kGrey[] = {40, 100, 160, 220};
                auto grey = [round](int right, int up) { return kGrey[(right + 2 * up + round) & 3]; };
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) plane[y * w + x] = grey(x >= w / 2, y >= h / 2);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, format, GL_UNSIGNED_BYTE, plane.data());
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                for (int i = 0; i < 4; i++) {
                    glReadPixels(i & 1 ? 48 : 16, i & 2 ? 48 : 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                                 seen[i]);
                    good &= abs(seen[i][0] - grey(i & 1, i >> 1)) < 8;
                }
            }
            good &= glGetError() == GL_NO_ERROR;
            printf("%s upload %s %dx%d: %d %d %d %d\n", good ? "PASS" : "FAIL",
                   format == GL_LUMINANCE ? "luminance" : "red", w, h, seen[0][0], seen[1][0],
                   seen[2][0], seen[3][0]);
            bad += !good;
            glDeleteTextures(1, &texture);
        }
    }
    return bad;
}

/* What the GPU sees in a YUV buffer that the CPU has written */
int testYuv() {
    static const struct {
        const char* name;
        int format, width, height, count;
    } kBuffers[] = {
            {"YV12", HAL_PIXEL_FORMAT_YV12, 640, 360, 0},
            {"YV12", HAL_PIXEL_FORMAT_YV12, 480, 270, 0},
            {"YV12", HAL_PIXEL_FORMAT_YV12, 1280, 720, 0},
            {"NV12", HAL_PIXEL_FORMAT_YCbCr_420_888, 640, 360, 0},
            {"NV12", HAL_PIXEL_FORMAT_YCbCr_420_888, 1280, 720, 0},
            /* upright, as phones film */
            {"YV12", HAL_PIXEL_FORMAT_YV12, 202, 360, 0},
            {"YV12", HAL_PIXEL_FORMAT_YV12, 270, 480, 0},
            {"YV12", HAL_PIXEL_FORMAT_YV12, 360, 640, 0},
            {"YV12", HAL_PIXEL_FORMAT_YV12, 406, 720, 0},
            {"YV12", HAL_PIXEL_FORMAT_YV12, 480, 854, 0},
            {"YV12", HAL_PIXEL_FORMAT_YV12, 720, 1280, 0},
            {"NV12", HAL_PIXEL_FORMAT_YCbCr_420_888, 202, 360, 0},
            {"NV12", HAL_PIXEL_FORMAT_YCbCr_420_888, 406, 720, 0},
            /* these take all contiguous memory, so that some get another kind */
            {"YV12", HAL_PIXEL_FORMAT_YV12, 1080, 1920, 20},
    };
    static const char kVertex[] =
            "attribute vec2 p; varying vec2 t;\n"
            "void main() { t = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
    static const char kFragment[] =
            "#extension GL_OES_EGL_image_external : require\n"
            "precision mediump float; uniform samplerExternalOES s; varying vec2 t;\n"
            "void main() { gl_FragColor = texture2D(s, t); }\n";
    /* Y, Cb, Cr of the left and the right half, and their red, green, blue */
    static const uint8_t kYuv[2][3] = {{81, 90, 240}, {41, 240, 110}};
    static const int kRgb[2][3] = {{255, 0, 0}, {0, 0, 255}};
    static const GLfloat kCorners[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                             EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                             EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    const EGLint size[] = {EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig config;
    EGLint count = 0;
    int bad = 0;

    if (!eglInitialize(display, nullptr, nullptr) ||
        !eglChooseConfig(display, wanted, &config, 1, &count) || !count)
        return result("start EGL", false);
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    if (!eglMakeCurrent(display, surface, surface, context)) return result("start EGL", false);

    GLuint program = glCreateProgram();
    for (GLenum type : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        GLuint shader = glCreateShader(type);
        const char* text = type == GL_VERTEX_SHADER ? kVertex : kFragment;
        glShaderSource(shader, 1, &text, nullptr);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "p");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) return result("compile the shader", false);
    glUseProgram(program);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kCorners);
    glViewport(0, 0, 64, 64);

    std::vector<sp<GraphicBuffer>> all;
    for (const auto& b : kBuffers) {
        for (int i = 0; i < b.count; i++) {
            all.push_back(new GraphicBuffer(b.width, b.height, b.format, 1,
                                            GRALLOC_USAGE_HW_TEXTURE | GRALLOC_USAGE_SW_WRITE_RARELY));
            if (all.back()->initCheck() == OK) continue;
            printf("memory for %d buffers of %dx%d\n", i, b.width, b.height);
            all.pop_back();
            break;
        }
        sp<GraphicBuffer> buffer = b.count && !all.empty() ? all.back() : new GraphicBuffer(
                b.width, b.height, b.format, 1,
                GRALLOC_USAGE_HW_TEXTURE | GRALLOC_USAGE_SW_WRITE_RARELY);
        android_ycbcr planes = {};
        /* once before the GPU knows the buffer, and once after */
        for (int round = 0; round < 2; round++) {
            const int swap = round;
            if (buffer->initCheck() != OK ||
                buffer->lockYCbCr(GRALLOC_USAGE_SW_WRITE_RARELY, &planes) != OK) {
                bad += result("write a buffer", false);
                break;
            }
            for (int y = 0; y < b.height; y++)
                for (int x = 0; x < b.width; x++) {
                    const uint8_t* c = kYuv[(x >= b.width / 2) ^ swap];
                    static_cast<uint8_t*>(planes.y)[y * planes.ystride + x] = c[0];
                    if ((x | y) & 1) continue;
                    const size_t at = y / 2 * planes.cstride + x / 2 * planes.chroma_step;
                    static_cast<uint8_t*>(planes.cb)[at] = c[1];
                    static_cast<uint8_t*>(planes.cr)[at] = c[2];
                }
            buffer->unlock();

            const EGLint keep[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
            EGLImageKHR image = eglCreateImageKHR(display, EGL_NO_CONTEXT,
                                                  EGL_NATIVE_BUFFER_ANDROID,
                                                  (EGLClientBuffer)buffer->getNativeBuffer(), keep);
            GLuint texture;
            uint8_t seen[2][4] = {};
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture);
            glEGLImageTargetTexture2DOES(GL_TEXTURE_EXTERNAL_OES, image);
            glClearColor(0.5, 0.5, 0.5, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glReadPixels(16, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, seen[0]);
            glReadPixels(48, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, seen[1]);
            bool good = image != EGL_NO_IMAGE_KHR && glGetError() == GL_NO_ERROR;
            for (int half = 0; half < 2; half++)
                for (int i = 0; i < 3; i++)
                    good &= abs(seen[half][i] - kRgb[half ^ swap][i]) < 40;
            printf("%s %s %dx%d, writing %d: %d,%d,%d and %d,%d,%d%s\n", good ? "PASS" : "FAIL",
                   b.name, b.width, b.height, round + 1, seen[0][0], seen[0][1], seen[0][2],
                   seen[1][0], seen[1][1], seen[1][2],
                   image == EGL_NO_IMAGE_KHR ? ", the GPU does not take it" : "");
            bad += !good;
            glDeleteTextures(1, &texture);
            if (image != EGL_NO_IMAGE_KHR) eglDestroyImageKHR(display, image);
        }
    }
    all.clear();
    bad += testUploads();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    return bad;
}

/* ---- the small ones ---- */

int testSensors() {
    using namespace hardware::sensors::V1_0;
    sp<ISensors> hal = ISensors::getService();
    std::vector<int32_t> handles;
    int bad = 0;

    if (hal == nullptr) return result("find the sensors' HAL", false);
    hal->getSensorsList([&](const auto& list) {
        for (const auto& s : list) {
            printf("%d: %s, %s\n", s.sensorHandle, s.name.c_str(), s.vendor.c_str());
            handles.push_back(s.sensorHandle);
        }
    });
    bad += result("list", !handles.empty());
    for (int32_t h : handles) {
        bad += result("switch on", hal->batch(h, 50000000, 0) == Result::OK &&
                                           hal->activate(h, true) == Result::OK);
    }
    std::vector<int> count(16);
    int64_t start = systemTime();
    while (systemTime() - start < 3000000000LL)
        hal->poll(16, [&](Result, const auto& events, const auto&) {
            for (const auto& e : events) {
                if (e.sensorType == SensorType::META_DATA) continue;
                if (count[e.sensorHandle & 15]++ % 20 == 0)
                    printf("%d: %.2f %.2f %.2f\n", e.sensorHandle, e.u.vec3.x, e.u.vec3.y,
                           e.u.vec3.z);
            }
        });
    for (int32_t h : handles) {
        hal->activate(h, false);
        printf("%d: %d values in 3 s\n", h, count[h & 15]);
        bad += result("values", count[h & 15] > 0);
    }
    return bad;
}

int testLight() {
    using namespace hardware::light::V2_0;
    sp<ILight> hal = ILight::getService();
    int bad = 0;

    if (hal == nullptr) return result("find the light's HAL", false);
    for (uint32_t level : {255, 10, 0, 160}) {
        LightState state = {};
        state.color = 0xff000000 | level * 0x010101;
        bool ok = hal->setLight(Type::BACKLIGHT, state) == Status::SUCCESS;
        int shown = -1;
        FILE* f = fopen("/sys/class/backlight/panel/brightness", "r");
        if (f) {
            if (fscanf(f, "%d", &shown) != 1) shown = -1;
            fclose(f);
        }
        printf("asked for %u, kernel has %d\n", level, shown);
        bad += result("brightness", ok);
        usleep(700000);
    }
    return bad;
}

int testVibrator() {
    using namespace hardware::vibrator::V1_0;
    sp<IVibrator> hal = IVibrator::getService();
    if (hal == nullptr) return result("find the vibrator's HAL", false);
    bool ok = hal->on(300) == Status::OK;
    sleep(1);
    return result("vibrate", ok);
}

int testWifi(const char* name, const char* key) {
    using namespace hardware::wifi::supplicant::V1_0;
    using ISupplicant11 = hardware::wifi::supplicant::V1_1::ISupplicant;
    sp<ISupplicant11> hal = ISupplicant11::getService();
    sp<ISupplicantStaIface> iface;
    sp<ISupplicantStaNetwork> network;
    int bad = 0;

    if (hal == nullptr) return result("find wpa_supplicant's HAL", false);
    hal->addInterface({IfaceType::STA, "wlan0"}, [&](const auto& status, const auto& i) {
        printf("status %d %s\n", (int)status.code, status.debugMessage.c_str());
        if (status.code == SupplicantStatusCode::SUCCESS) iface = ISupplicantStaIface::castFrom(i);
    });
    if (iface == nullptr) return result("add wlan0", false);
    iface->addNetwork([&](const auto&, const auto& n) {
        if (n != nullptr) network = ISupplicantStaNetwork::castFrom(n);
    });
    if (network == nullptr) return result("add a network", false);
    auto ok = [&](const char* what, const hardware::Return<void>&, SupplicantStatusCode code) {
        bad += result(what, code == SupplicantStatusCode::SUCCESS);
    };
    SupplicantStatusCode code = SupplicantStatusCode::FAILURE_UNKNOWN;
    auto keep = [&](const auto& status) { code = status.code; };
    hidl_vec<uint8_t> ssid(std::vector<uint8_t>(name, name + strlen(name)));
    ok("name", network->setSsid(ssid, keep), code);
    ok("key", network->setPskPassphrase(key, keep), code);
    ok("select", network->select(keep), code);
    char state[32] = "";
    for (int i = 0; i < 30 && strncmp(state, "up", 2); i++) {
        sleep(1);
        FILE* f = fopen("/sys/class/net/wlan0/operstate", "r");
        if (!f) break;
        if (!fgets(state, sizeof(state), f)) state[0] = 0;
        fclose(f);
    }
    return bad + result("joined", !strncmp(state, "up", 2));
}

int testHotspot(const char* interface) {
    using namespace hardware::wifi::hostapd::V1_0;
    static const char kName[] = "haltest";
    sp<IHostapd> hal = IHostapd::getService();
    if (hal == nullptr) return result("find hostapd's HAL", false);
    IHostapd::IfaceParams params = {};
    params.ifaceName = interface;
    params.hwModeParams.enable80211N = true;
    params.channelParams.band = IHostapd::Band::BAND_2_4_GHZ;
    params.channelParams.channel = 6;
    IHostapd::NetworkParams net = {};
    net.ssid = std::vector<uint8_t>(kName, kName + strlen(kName));
    net.encryptionType = IHostapd::EncryptionType::WPA2;
    net.pskPassphrase = "haltest123";
    bool ok = false;
    hal->addAccessPoint(params, net, [&](const auto& status) {
        ok = status.code == HostapdStatusCode::SUCCESS;
        printf("status %d %s\n", (int)status.code, status.debugMessage.c_str());
    });
    return result("start the hotspot", ok);
}

int testCodecs() {
    sp<ALooper> looper = new ALooper;
    looper->start();
    sp<MediaCodec> codec = MediaCodec::CreateByComponentName(looper, "OMX.sprd.h264.decoder");
    if (codec == nullptr) return result("open the decoder", false);
    int bad = result("open the decoder", true);
    sp<AMessage> format = new AMessage;
    format->setString("mime", "video/avc");
    format->setInt32("width", 1280);
    format->setInt32("height", 720);
    bad += result("set 1280x720", codec->configure(format, nullptr, nullptr, 0) == OK);
    bad += result("start", codec->start() == OK);
    Vector<sp<MediaCodecBuffer>> buffers;
    codec->getInputBuffers(&buffers);
    printf("%zu input buffers\n", buffers.size());
    bad += result("stop", codec->stop() == OK);
    codec->release();
    return bad;
}

struct AllowAll : public BnPermissionController {
    bool checkPermission(const String16&, int32_t, int32_t) override { return true; }
    int32_t noteOp(const String16&, int32_t, const String16&) override { return 0; }
    void getPackagesForUid(const uid_t, Vector<String16>& packages) override {
        packages.push(String16("haltest"));
    }
    bool isRuntimePermission(const String16&) override { return false; }
    int getPackageUid(const String16&, int) override { return 0; }
};

struct AllowOps : public BnAppOpsService {
    int32_t checkOperation(int32_t, int32_t, const String16&) override { return 0; }
    int32_t noteOperation(int32_t, int32_t, const String16&) override { return 0; }
    int32_t startOperation(const sp<IBinder>&, int32_t, int32_t, const String16&, bool) override {
        return 0;
    }
    void finishOperation(const sp<IBinder>&, int32_t, int32_t, const String16&) override {}
    void startWatchingMode(int32_t, const String16&, const sp<IAppOpsCallback>&) override {}
    void stopWatchingMode(const sp<IAppOpsCallback>&) override {}
    sp<IBinder> getToken(const sp<IBinder>&) override { return new BBinder; }
    int32_t permissionToOpCode(const String16&) override { return -1; }
};

/* every process is in the foreground */
struct Processes : public BBinder {
    status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply, uint32_t) override {
        if (!data.enforceInterface(IProcessInfoService::descriptor))
            return PERMISSION_DENIED;
        std::vector<int32_t> zeros(data.readInt32());
        reply->writeNoException();
        reply->writeInt32Array(zeros.size(), zeros.data());
        if (code == IProcessInfoService::GET_PROCESS_STATES_AND_OOM_SCORES_FROM_PIDS)
            reply->writeInt32Array(zeros.size(), zeros.data());
        reply->writeInt32(0);
        return OK;
    }
};

struct Priorities : public BBinder {
    status_t onTransact(uint32_t, const Parcel&, Parcel* reply, uint32_t) override {
        reply->writeNoException();
        reply->writeInt32(0);
        return OK;
    }
};

int standIn() {
    if (defaultServiceManager()->checkService(String16("permission")) != nullptr)
        return result("Java is there already", false);
    defaultServiceManager()->addService(String16("permission"), new AllowAll);
    if (defaultServiceManager()->checkService(String16("activity")) == nullptr)
        defaultServiceManager()->addService(String16("activity"), new BBinder);
    defaultServiceManager()->addService(String16("appops"), new AllowOps);
    defaultServiceManager()->addService(String16("processinfo"), new Processes);
    defaultServiceManager()->addService(String16("scheduling_policy"), new Priorities);
    IPCThreadState::self()->joinThreadPool();
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string what = argc > 1 ? argv[1] : "";

    ProcessState::self()->startThreadPool();
    if (what == "screen") return testScreen();
    if (what == "images") return testImages();
    if (what == "gpumemory") return testGpuMemory();
    if (what == "sound") return testSound(argc > 2 ? strtol(argv[2], nullptr, 0) : 0);
    if (what == "record")
        return testRecord(argc > 2 ? atoi(argv[2]) : kRate, argc > 3 ? atoi(argv[3]) : 1,
                          argc > 4 ? argv[4] : nullptr);
    if (what == "clicks") return argc > 2 ? testClicksHeard(argv[2]) : testClicks();
    if (what == "yuv") return testYuv();
    if (what == "planes") return testPlanes();
    if (what == "sensors") return testSensors();
    if (what == "light") return testLight();
    if (what == "vibrator") return testVibrator();
    if (what == "wifi" && argc > 3) return testWifi(argv[2], argv[3]);
    if (what == "hotspot" && argc > 2) return testHotspot(argv[2]);
    if (what == "codecs") return testCodecs();
    if (what == "chip" && argc > 2) return testChipWith(argv[2]);
    if (what == "encode") return testEncoder(argc > 2 ? argv[2] : nullptr);
    if (what == "video" && argc > 2) {
        int bad = 0;
        for (int i = 2; i < argc; i++) bad += testVideo(argv[i]);
        return bad;
    }
    if (what == "camera" && argc > 3) return testCamera(atoi(argv[2]), argv[3]);
    if (what == "photo" && argc > 5)
        return testPhoto(atoi(argv[2]), argv[3], argv[4], argv[5], argc > 7 ? atoi(argv[6]) : 0,
                         argc > 7 ? atoi(argv[7]) : 0);
    if (what == "torch" && argc > 3) return testTorch(atoi(argv[2]), atoi(argv[3]));
    if (what == "gps" && argc > 2) return testGps(atoi(argv[2]));
    if (what == "usb") return testUsb(argc > 2);
    if (what == "permissions") return standIn();
    fprintf(stderr, "see haltest.cpp for what to test\n");
    return 2;
}
