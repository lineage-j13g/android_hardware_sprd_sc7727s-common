/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "video.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#include <gui/BufferQueue.h>
#include <gui/IGraphicBufferProducer.h>
#include <gui/CpuConsumer.h>
#include <gui/Surface.h>
#include <media/ICrypto.h>
#include <media/MediaCodecBuffer.h>
#include <media/stagefright/MediaCodec.h>
#include <media/stagefright/foundation/ABuffer.h>
#include <media/stagefright/foundation/ALooper.h>
#include <media/stagefright/foundation/AMessage.h>
#include <system/window.h>
#include <ui/GraphicBufferMapper.h>
#include <utils/SystemClock.h>

#include "chip.h"

using namespace android;

namespace {

struct Part {
    size_t start, size;
};

struct Decoded {
    std::vector<uint32_t> sums;
    Reference* pictures = nullptr;      /* keeps the first ones, if asked */
    int32_t width = 0, height = 0;
    double ms = 0;              /* for one picture */
};

std::vector<uint8_t> load(const char* name) {
    std::vector<uint8_t> data;
    uint8_t block[65536];
    FILE* f = fopen(name, "rb");
    if (!f) return data;
    while (size_t n = fread(block, 1, sizeof(block), f)) data.insert(data.end(), block, block + n);
    fclose(f);
    return data;
}

/* everything for one picture goes in at once, as from a video file */
std::vector<Part> split(const std::vector<uint8_t>& d) {
    std::vector<Part> parts;
    size_t start = 0;
    bool hasPicture = false;

    for (size_t i = 0; i + 4 < d.size(); i++) {
        if (d[i] || d[i + 1] || d[i + 2] != 1) continue;
        const int type = d[i + 3] & 31;
        const bool picture = type == 1 || type == 5;
        const size_t at = i && !d[i - 1] ? i - 1 : i;
        /* the first bit says whether a slice starts at the first macroblock */
        if (hasPicture && ((picture && d[i + 4] & 0x80) || (type >= 6 && type <= 9))) {
            parts.push_back({start, at - start});
            start = at;
            hasPicture = false;
        }
        hasPicture |= picture;
        i += 3;
    }
    if (hasPicture) parts.push_back({start, d.size() - start});
    return parts;
}

uint32_t add(uint32_t sum, const uint8_t* data, size_t size) {
    for (; size; size--, data++) sum = (sum ^ *data) * 16777619;
    return sum;
}

uint32_t checksum(const sp<MediaCodecBuffer>& buffer, Decoded* out) {
    int32_t width = 0, height = 0, stride = 0, rows = 0, l = 0, t = 0, r = 0, b = 0;
    const sp<AMessage> format = buffer->format();
    format->findInt32("width", &width);
    format->findInt32("height", &height);
    if (!format->findInt32("stride", &stride)) stride = width;
    if (!format->findInt32("slice-height", &rows)) rows = height;
    if (!format->findRect("crop", &l, &t, &r, &b)) r = width - 1, b = height - 1;
    out->width = r - l + 1;
    out->height = b - t + 1;

    const uint8_t* data = buffer->data();
    uint32_t sum = 2166136261u;
    std::vector<uint8_t>* keep = nullptr;
    if (out->pictures && out->pictures->pictures.size() < out->pictures->most) {
        out->pictures->pictures.emplace_back();
        keep = &out->pictures->pictures.back();
        out->pictures->width = out->width;
        out->pictures->height = out->height;
    }
    if (buffer->size() < static_cast<size_t>(stride * rows * 3 / 2)) return 0;
    for (int y = t; y <= b; y++) {
        const uint8_t* row = data + y * stride + l;
        sum = add(sum, row, out->width);
        if (keep) keep->insert(keep->end(), row, row + out->width);
    }
    for (int plane = 0; plane < 2; plane++) {
        const uint8_t* from = data + stride * rows + plane * (stride / 2) * (rows / 2);
        for (int y = t / 2; y <= b / 2; y++) {
            const uint8_t* row = from + y * (stride / 2) + l / 2;
            sum = add(sum, row, out->width / 2);
            if (keep) keep->insert(keep->end(), row, row + out->width / 2);
        }
    }
    return sum;
}

/* what Android's players do: the pictures go to a window */
class Window {
  public:
    Window() {
        sp<IGraphicBufferProducer> producer;
        sp<IGraphicBufferConsumer> consumer;
        BufferQueue::createBufferQueue(&producer, &consumer);
        mConsumer = new CpuConsumer(consumer, 1);
        surface = new Surface(producer);
    }

    /* the next picture's checksum, or 0 */
    uint32_t next(Decoded* out) {
        CpuConsumer::LockedBuffer b;
        if (mConsumer->lockNextBuffer(&b) != OK) return 0;
        const int32_t left = b.crop.isValid() ? b.crop.left : 0, top = b.crop.isValid() ? b.crop.top : 0;
        out->width = b.crop.isValid() ? b.crop.getWidth() : b.width;
        out->height = b.crop.isValid() ? b.crop.getHeight() : b.height;
        uint32_t sum = 2166136261u;
        for (int y = 0; y < out->height; y++)
            sum = add(sum, b.data + (top + y) * b.stride + left, out->width);
        for (const uint8_t* plane : {b.dataCb, b.dataCr})
            for (int y = 0; y < out->height / 2; y++)
                for (int x = 0; x < out->width / 2; x++)
                    sum = add(sum, plane + (top / 2 + y) * b.chromaStride +
                                       (left / 2 + x) * b.chromaStep, 1);
        format = b.format;
        mConsumer->unlockBuffer(b);
        return sum ? sum : 1;
    }

    sp<Surface> surface;
    int format = 0;

  private:
    sp<CpuConsumer> mConsumer;
};

/* "jump": starts over in the middle, as after a touch on the seek bar */
bool decode(const char* name, const std::vector<uint8_t>& data, const std::vector<Part>& parts,
            bool jump, Decoded* out, Window* window = nullptr) {
    sp<ALooper> looper = new ALooper;
    looper->start();
    sp<MediaCodec> codec = MediaCodec::CreateByComponentName(looper, name);
    if (codec == nullptr) {
        printf("no %s\n", name);
        return false;
    }
    sp<AMessage> format = new AMessage;
    format->setString("mime", "video/avc");
    format->setInt32("width", 320);
    format->setInt32("height", 240);
    status_t started = codec->configure(format, window ? window->surface : nullptr, nullptr, 0);
    if (started == OK) started = codec->start();
    if (started != OK) {
        printf("%s does not start%s: %d\n", name, window ? " with a window" : "", started);
        codec->release();
        looper->stop();
        return false;
    }

    size_t in = 0;
    bool ended = false, ok = true;
    int64_t quiet = 0;
    int64_t began = elapsedRealtime();
    while (ok) {
        size_t index;
        if (jump && in == parts.size() / 2) {
            jump = false;
            in = 0;
            out->sums.clear();
            ok = codec->flush() == OK;
            continue;
        }
        if (!ended && codec->dequeueInputBuffer(&index, 0) == OK) {
            sp<MediaCodecBuffer> buffer;
            codec->getInputBuffer(index, &buffer);
            if (in == parts.size()) {
                codec->queueInputBuffer(index, 0, 0, 0, MediaCodec::BUFFER_FLAG_EOS);
                ended = true;
            } else {
                const Part& p = parts[in];
                if (buffer->capacity() < p.size) {
                    printf("a picture of %zu bytes does not fit\n", p.size);
                    ok = false;
                    break;
                }
                memcpy(buffer->base(), &data[p.start], p.size);
                codec->queueInputBuffer(index, 0, p.size, in * 33333ll, 0);
                in++;
            }
        }
        size_t offset, size;
        int64_t time;
        uint32_t flags;
        status_t err = codec->dequeueOutputBuffer(&index, &offset, &size, &time, &flags, 5000);
        if (err == OK) {
            quiet = 0;
            if (size && window) {
                codec->renderOutputBufferAndRelease(index);
                uint32_t sum = 0;
                for (int i = 0; i < 200 && !(sum = window->next(out)); i++) usleep(5000);
                out->sums.push_back(sum);
                if (flags & MediaCodec::BUFFER_FLAG_EOS) break;
                continue;
            }
            if (size) {
                sp<MediaCodecBuffer> buffer;
                codec->getOutputBuffer(index, &buffer);
                out->sums.push_back(checksum(buffer, out));
            }
            codec->releaseOutputBuffer(index);
            if (flags & MediaCodec::BUFFER_FLAG_EOS) break;
        } else if (err == -EAGAIN) {
            if (++quiet > 1000) {
                printf("%s hangs after %zu pictures\n", name, out->sums.size());
                ok = false;
            }
        } else if (err != INFO_FORMAT_CHANGED && err != INFO_OUTPUT_BUFFERS_CHANGED) {
            printf("%s: error %d after %zu pictures\n", name, err, out->sums.size());
            ok = false;
        }
    }
    if (!out->sums.empty()) out->ms = double(elapsedRealtime() - began) / out->sums.size();
    codec->stop();
    codec->release();
    looper->stop();
    return ok;
}

}  // namespace

/* what a player gets that only names the format */
static bool showChoice() {
    sp<ALooper> looper = new ALooper;
    looper->start();
    sp<MediaCodec> codec = MediaCodec::CreateByType(looper, "video/avc", false);
    AString name;
    const bool ok = codec != nullptr && codec->getName(&name) == OK;
    printf("%s for video/avc, Android takes %s\n", ok ? "PASS" : "FAIL", ok ? name.c_str() : "none");
    if (codec != nullptr) codec->release();
    looper->stop();
    return ok;
}

int testVideo(const char* file) {
    const std::vector<uint8_t> data = load(file);
    const std::vector<Part> parts = split(data);
    const char* name = strrchr(file, '/') ? strrchr(file, '/') + 1 : file;
    Decoded chip, again, software;

    if (parts.empty()) {
        printf("FAIL %s: nothing to decode\n", name);
        return 1;
    }
    bool ok = showChoice();
    ok &= decode("OMX.sprd.h264.decoder", data, parts, false, &chip);
    ok &= decode("OMX.google.h264.decoder", data, parts, false, &software);
    ok &= decode("OMX.sprd.h264.decoder", data, parts, true, &again);

    size_t same = 0, first = SIZE_MAX;
    for (size_t i = 0; i < std::min(chip.sums.size(), software.sums.size()); i++) {
        if (chip.sums[i] == software.sums[i]) same++;
        else if (first == SIZE_MAX) first = i;
    }
    ok &= same == software.sums.size() && chip.sums.size() == software.sums.size();
    const bool jumped = again.sums == chip.sums;
    printf("%s %s: %dx%d, %zu of %zu pictures the same (chip gave %zu), %.1f ms each, "
           "software %.1f ms, after a jump %s\n",
           ok && jumped ? "PASS" : "FAIL", name, chip.width, chip.height, same,
           software.sums.size(), chip.sums.size(), chip.ms, software.ms,
           jumped ? "the same" : "DIFFERENT");
    for (const char* decoder : {"OMX.sprd.h264.decoder", "OMX.google.h264.decoder"}) {
        Window window;
        Decoded shown;
        const bool fine = decode(decoder, data, parts, false, &shown, &window) &&
                          shown.sums == software.sums;
        printf("%s %s in a window: %zu pictures, format %#x, %s\n", fine ? "PASS" : "FAIL", decoder,
               shown.sums.size(), window.format, fine ? "the same" : "DIFFERENT");
        ok &= fine;
    }
    if (first != SIZE_MAX) printf("     the first difference is in picture %zu\n", first);
    return !(ok && jumped);
}

int testChipWith(const char* file) {
    const std::vector<uint8_t> data = load(file);
    Reference right;
    Decoded software;

    software.pictures = &right;
    if (!decode("OMX.google.h264.decoder", data, split(data), false, &software) ||
        right.pictures.empty()) {
        printf("FAIL %s: nothing to compare with\n", file);
        return 1;
    }
    printf("%s: %dx%d\n", file, right.width, right.height);
    return testChip(data, right);
}

/* ---- encoder ---- */

/* A scene: soft colors that drift, a fine pattern that stays, a square that
 * moves.  Y, Cb, Cr one after the other. */
static std::vector<uint8_t> scene(int width, int height, int number) {
    std::vector<uint8_t> p(width * height * 3 / 2);
    const int side = height / 4, left = (number * 6) % (width - side), top = height / 3;
    uint8_t* to = p.data();

    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++) {
            int v = 60 + (x + y + 2 * number) * 90 / (width + height);
            if (y > height * 3 / 4) v = 90 + ((x * 7 ^ y * 5) & 63);
            if (x >= left && x < left + side && y >= top && y < top + side)
                v = 150 + ((x - left) * 5 + (y - top) * 3) % 80;
            *to++ = v;
        }
    for (int plane = 0; plane < 2; plane++)
        for (int y = 0; y < height / 2; y++)
            for (int x = 0; x < width / 2; x++)
                *to++ = plane ? 90 + y * 80 / height : 170 - x * 80 / width;
    return p;
}

struct Encoded {
    std::vector<uint8_t> stream;
    std::vector<size_t> sizes;
    std::vector<bool> keys;
    double ms = 0;
};

enum Input { kPlanar = 19, kSemiPlanar = 21, kSurface = 0x7f000789 };

static bool putInWindow(const sp<Surface>& window, const std::vector<uint8_t>& p, int width,
                        int height, int64_t time) {
    ANativeWindow* w = window.get();
    ANativeWindowBuffer* buffer;
    int fence = -1;

    if (w->dequeueBuffer(w, &buffer, &fence)) return false;
    sp<Fence> wait = new Fence(fence);
    wait->waitForever("haltest");
    android_ycbcr to = {};
    GraphicBufferMapper& mapper = GraphicBufferMapper::get();
    if (mapper.lockYCbCr(buffer->handle, GRALLOC_USAGE_SW_WRITE_OFTEN, Rect(width, height), &to))
        return false;
    const uint8_t* from = p.data();
    for (int y = 0; y < height; y++, from += width)
        memcpy(static_cast<uint8_t*>(to.y) + y * to.ystride, from, width);
    for (void* plane : {to.cb, to.cr})
        for (int y = 0; y < height / 2; y++)
            for (int x = 0; x < width / 2; x++)
                static_cast<uint8_t*>(plane)[y * to.cstride + x * to.chroma_step] = *from++;
    mapper.unlock(buffer->handle);
    native_window_set_buffers_timestamp(w, time * 1000);
    return !w->queueBuffer(w, buffer, -1);
}

static bool encode(const char* name, int width, int height, int count, int bitrate, Input input,
                   Encoded* out) {
    sp<ALooper> looper = new ALooper;
    looper->start();
    sp<MediaCodec> codec = MediaCodec::CreateByComponentName(looper, name);
    if (codec == nullptr) {
        printf("no %s\n", name);
        return false;
    }
    sp<AMessage> format = new AMessage;
    format->setString("mime", "video/avc");
    format->setInt32("width", width);
    format->setInt32("height", height);
    format->setInt32("bitrate", bitrate);
    format->setInt32("frame-rate", 30);
    format->setInt32("color-format", input);
    format->setInt32("i-frame-interval", 1);
    status_t err = codec->configure(format, nullptr, nullptr, MediaCodec::CONFIGURE_FLAG_ENCODE);
    sp<Surface> window;
    if (err == OK && input == kSurface) {
        sp<IGraphicBufferProducer> producer;
        err = codec->createInputSurface(&producer);
        if (err == OK) {
            window = new Surface(producer);
            native_window_api_connect(window.get(), NATIVE_WINDOW_API_CPU);
            native_window_set_buffers_dimensions(window.get(), width, height);
            native_window_set_buffers_format(window.get(), HAL_PIXEL_FORMAT_YCbCr_420_888);
            native_window_set_usage(window.get(), GRALLOC_USAGE_SW_WRITE_OFTEN);
        }
    }
    if (err == OK) err = codec->start();
    bool ok = err == OK;
    if (!ok) printf("%s does not start: %d\n", name, err);

    int in = 0, quiet = 0;
    int64_t busy = 0;
    while (ok) {
        const int64_t time = in * 33333ll;
        size_t index;
        if (input == kSurface) {
            if (in < count && in < static_cast<int>(out->sizes.size()) + 2) {
                ok = putInWindow(window, scene(width, height, in), width, height, time);
                if (++in == count) codec->signalEndOfInputStream();
            }
        } else if (in <= count && codec->dequeueInputBuffer(&index, 0) == OK) {
            sp<MediaCodecBuffer> buffer;
            codec->getInputBuffer(index, &buffer);
            if (in == count) {
                codec->queueInputBuffer(index, 0, 0, time, MediaCodec::BUFFER_FLAG_EOS);
            } else {
                std::vector<uint8_t> p = scene(width, height, in);
                uint8_t* to = buffer->base();
                const size_t area = width * height;
                memcpy(to, p.data(), p.size());
                if (input == kSemiPlanar)
                    for (size_t i = 0; i < area / 4; i++) {
                        to[area + 2 * i] = p[area + i];
                        to[area + 2 * i + 1] = p[area + area / 4 + i];
                    }
                codec->queueInputBuffer(index, 0, p.size(), time, 0);
            }
            in++;
        }
        size_t offset, size;
        int64_t shown;
        uint32_t flags;
        const int64_t start = elapsedRealtimeNano();
        err = codec->dequeueOutputBuffer(&index, &offset, &size, &shown, &flags, 5000);
        busy += elapsedRealtimeNano() - start;
        if (err == OK) {
            quiet = 0;
            sp<MediaCodecBuffer> buffer;
            codec->getOutputBuffer(index, &buffer);
            out->stream.insert(out->stream.end(), buffer->data(), buffer->data() + size);
            if (size && !(flags & MediaCodec::BUFFER_FLAG_CODECCONFIG)) {
                out->sizes.push_back(size);
                out->keys.push_back(flags & MediaCodec::BUFFER_FLAG_SYNCFRAME);
            }
            codec->releaseOutputBuffer(index);
            if (flags & MediaCodec::BUFFER_FLAG_EOS) break;
        } else if (err == -EAGAIN) {
            if (++quiet > 1000) {
                printf("%s hangs after %zu pictures\n", name, out->sizes.size());
                ok = false;
            }
        } else if (err != INFO_FORMAT_CHANGED && err != INFO_OUTPUT_BUFFERS_CHANGED) {
            printf("%s: error %d after %zu pictures\n", name, err, out->sizes.size());
            ok = false;
        }
    }
    if (count) out->ms = busy / 1e6 / count;
    if (window != nullptr) native_window_api_disconnect(window.get(), NATIVE_WINDOW_API_CPU);
    codec->stop();
    codec->release();
    looper->stop();
    return ok;
}

/* how near two pictures are, in dB; the same: 99 */
static double nearness(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, size_t size) {
    double sum = 0;
    for (size_t i = 0; i < size; i++) sum += (a[i] - b[i]) * (a[i] - b[i]);
    return sum ? 10 * log10(255.0 * 255 * size / sum) : 99;
}

int testEncoder(const char* save) {
    static const struct {
        const char* name;
        int width, height, bitrate;
        Input input;
    } kWays[] = {
            {"planes", 320, 240, 500000, kPlanar},
            {"planes, NV12", 320, 240, 500000, kSemiPlanar},
            {"window", 320, 240, 500000, kSurface},
            {"window, uneven size", 354, 202, 500000, kSurface},
            {"window", 640, 368, 1500000, kSurface},
            {"window", 1280, 720, 6000000, kSurface},
            {"window, upright", 720, 1280, 6000000, kSurface},
    };
    constexpr int kCount = 45;
    int bad = 0;

    for (const auto& w : kWays) {
        for (const char* encoder : {"OMX.sprd.h264.encoder", "OMX.google.h264.encoder"}) {
            const bool ours = strstr(encoder, "sprd");
            Encoded e;
            Reference seen;
            Decoded d;
            seen.most = kCount;
            d.pictures = &seen;
            /* memory for pictures of 720p would be too much: only every few */
            const int count = w.width * w.height > 400000 ? 12 : kCount;
            bool ok = encode(encoder, w.width, w.height, count, w.bitrate, w.input, &e);
            if (ok) ok = decode("OMX.google.h264.decoder", e.stream, split(e.stream), false, &d);
            double least = 99, sum = 0;
            size_t bytes = 0, keys = 0;
            for (size_t s : e.sizes) bytes += s;
            for (bool k : e.keys) keys += k;
            for (size_t i = 0; i < seen.pictures.size(); i++) {
                const double n = nearness(seen.pictures[i], scene(w.width, w.height, i),
                                          w.width * w.height * 3 / 2);
                least = std::min(least, n);
                sum += n;
            }
            ok = ok && seen.pictures.size() == static_cast<size_t>(count) &&
                 seen.width == w.width && seen.height == w.height && least > 28 && !e.keys.empty() &&
                 e.keys[0];
            printf("%s %s, %s %dx%d: %zu of %d pictures, %zu key, %.1f to %.1f dB on average, "
                   "%.0f kbit/s of %d, %.1f ms each\n",
                   ok ? "PASS" : "FAIL", ours ? "chip" : "software", w.name, w.width, w.height,
                   seen.pictures.size(), count, keys, least,
                   seen.pictures.empty() ? 0 : sum / seen.pictures.size(), bytes * 8 * 30 / 1e3 / count,
                   w.bitrate / 1000, e.ms);
            fflush(stdout);
            if (ours) bad += !ok;
            if (ours && save) {
                const std::string file = std::string(save) + "-" + std::to_string(w.width) + "x" +
                                         std::to_string(w.height) + ".264";
                if (FILE* f = fopen(file.c_str(), "wb")) {
                    fwrite(e.stream.data(), 1, e.stream.size(), f);
                    fclose(f);
                }
            }
        }
    }
    return bad;
}
