/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "video.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

#include <gui/BufferQueue.h>
#include <gui/CpuConsumer.h>
#include <gui/Surface.h>
#include <media/ICrypto.h>
#include <media/MediaCodecBuffer.h>
#include <media/stagefright/MediaCodec.h>
#include <media/stagefright/foundation/ABuffer.h>
#include <media/stagefright/foundation/ALooper.h>
#include <media/stagefright/foundation/AMessage.h>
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
    if (out->pictures && out->pictures->pictures.size() < 12) {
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
