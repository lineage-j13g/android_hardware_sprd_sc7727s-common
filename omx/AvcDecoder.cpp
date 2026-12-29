/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "AvcDecoder.h"

#include <arm_neon.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>

#include <cutils/properties.h>
#include <log/log.h>
#include <media/hardware/HardwareAPI.h>
#include <media/stagefright/MediaDefs.h>
#include <nativebase/nativebase.h>
#include <ui/GraphicBufferMapper.h>
#include <ui/Rect.h>

namespace android {

namespace {

constexpr size_t kInputSize = 512 * 1024;
constexpr uint32_t kMaxMbs = 1280 / 16 * 720 / 16;

const CodecProfileLevel kProfileLevels[] = {
    {OMX_VIDEO_AVCProfileBaseline, OMX_VIDEO_AVCLevel31},
    {OMX_VIDEO_AVCProfileMain, OMX_VIDEO_AVCLevel31},
    {OMX_VIDEO_AVCProfileHigh, OMX_VIDEO_AVCLevel31},
};

/* the same layout as the cameras' pictures, which the display can show itself */
constexpr OMX_COLOR_FORMATTYPE kWindowFormat =
        static_cast<OMX_COLOR_FORMATTYPE>(HAL_PIXEL_FORMAT_YCbCr_420_888);
constexpr uint32_t kWindowUsage = GRALLOC_USAGE_SW_WRITE_OFTEN;

/* Android's additions to OpenMAX that a window needs */
enum : int32_t {
    kIndexNativeBuffers = 0x7f7f0001,
    kIndexBufferUsage,
    kIndexMetadata,
};

/* start of the next "00 00 01", or end */
const uint8_t* findStart(const uint8_t* p, const uint8_t* end) {
    for (; p + 3 <= end; p++)
        if (!p[0] && !p[1] && p[2] == 1) return p;
    return end;
}

void copyPlane(uint8_t* to, size_t toStride, const uint8_t* from, size_t fromStride, size_t width,
               size_t height) {
    for (; height; height--, to += toStride, from += fromStride) memcpy(to, from, width);
}

void splitChroma(uint8_t* u, uint8_t* v, size_t toStride, const uint8_t* uv, size_t fromStride,
                 size_t width, size_t height) {
    for (; height; height--, u += toStride, v += toStride, uv += fromStride) {
        size_t x = 0;

        for (; x + 16 <= width; x += 16) {
            uint8x16x2_t both = vld2q_u8(uv + 2 * x);
            vst1q_u8(u + x, both.val[0]);
            vst1q_u8(v + x, both.val[1]);
        }
        for (; x < width; x++) {
            u[x] = uv[2 * x];
            v[x] = uv[2 * x + 1];
        }
    }
}

}  // namespace

AvcDecoder::AvcDecoder(const char* name, const OMX_CALLBACKTYPE* callbacks, OMX_PTR appData,
                       OMX_COMPONENTTYPE** component)
    : SoftVideoDecoderOMXComponent(name, "video_decoder.avc", OMX_VIDEO_CodingAVC, kProfileLevels,
                                   sizeof(kProfileLevels) / sizeof(kProfileLevels[0]), 320, 240,
                                   callbacks, appData, component),
      mPool(std::make_shared<DmaPool>()) {
    initPorts(4, kInputSize, 4, MEDIA_MIMETYPE_VIDEO_AVC);
    /* on the phone, some pictures larger than 320x240 are still wrong */
    if (!property_get_bool("persist.vendor.media.h264_chip", false)) return;
    if (!mDevice.ready() || !mPool->ready()) {
        ALOGE("no codec or no contiguous memory");
        return;
    }
    mDecoder.reset(new sprd::Decoder(&mDevice, this, kMaxMbs));
}

OMX_ERRORTYPE AvcDecoder::initCheck() const {
    /* on an error, Android goes on to the next decoder in its list */
    return mDecoder ? OMX_ErrorNone : OMX_ErrorInsufficientResources;
}

std::unique_ptr<sprd::Memory> AvcDecoder::allocate(size_t size, bool cached) {
    return DmaBuffer::make(mPool, size, cached);
}

void AvcDecoder::startOver() {
    mPool = std::make_shared<DmaPool>();
}

void AvcDecoder::fail(OMX_ERRORTYPE error) {
    mFailed = true;
    notify(OMX_EventError, error, 0, nullptr);
}

/* One unit with its start code */
void AvcDecoder::decodeUnit(const uint8_t* data, size_t size, OMX_TICKS time) {
    const sprd::Result result = mDecoder->decode(data + 3, size - 3, time);

    switch (result) {
        case sprd::kOk:
            return;
        case sprd::kBroken:
            ALOGV("damaged unit of type %d", data[3] & 31);
            return;
        case sprd::kUnsupported:
            ALOGE("the codec cannot decode this stream");
            fail(OMX_ErrorFormatNotDetected);
            return;
        case sprd::kNoMemory:
            fail(OMX_ErrorInsufficientResources);
            return;
        case sprd::kNoHardware:
            ALOGE("the codec does not answer");
            fail(OMX_ErrorHardware);
            return;
    }
}

/* false if the output port has to change first */
bool AvcDecoder::matchPort(const sprd::Sps& sps) {
    CropSettingsMode mode = kCropSet;
    bool portChanges = false;

    if (sps.cropLeft != mCropLeft || sps.cropTop != mCropTop || sps.cropWidth != mCropWidth ||
        sps.cropHeight != mCropHeight) {
        mCropLeft = sps.cropLeft;
        mCropTop = sps.cropTop;
        mCropWidth = sps.cropWidth;
        mCropHeight = sps.cropHeight;
        mode = kCropChanged;
    }
    handlePortSettingsChange(&portChanges, sps.mbWidth * 16, sps.mbHeight * 16,
                             OMX_COLOR_FormatYUV420Planar, mode);
    return !portChanges;
}

bool AvcDecoder::copyToMemory(OMX_BUFFERHEADERTYPE* header) {
    const size_t fromStride = mPicture.sps->mbWidth * 16, fromRows = mPicture.sps->mbHeight * 16;
    const size_t stride = outputBufferWidth(), rows = outputBufferHeight();
    const size_t size = stride * rows * 3 / 2;
    const size_t width = std::min(stride, fromStride), height = std::min(rows, fromRows);

    if (header->nAllocLen < size) {
        ALOGE("output buffer too small");
        fail(OMX_ErrorInsufficientResources);
        return false;
    }
    const sprd::Memory& pixels = *mPicture.frame->pixels;
    const uint8_t* from = pixels.data();
    uint8_t* to = header->pBuffer;
    uint8_t* u = to + stride * rows;

    pixels.begin(false);
    copyPlane(to, stride, from, fromStride, width, height);
    splitChroma(u, u + stride / 2 * (rows / 2), stride / 2, from + fromStride * fromRows,
                fromStride, width / 2, height / 2);
    pixels.end(false);
    header->nFilledLen = size;
    return true;
}

bool AvcDecoder::copyToWindow(OMX_BUFFERHEADERTYPE* header) {
    VideoNativeMetadata* meta = reinterpret_cast<VideoNativeMetadata*>(header->pBuffer);

    if (header->nAllocLen < sizeof(*meta) || meta->eType != kMetadataBufferTypeANWBuffer ||
        !meta->pBuffer) {
        ALOGE("no buffer of a window");
        fail(OMX_ErrorBadParameter);
        return false;
    }
    const ANativeWindowBuffer& window = *meta->pBuffer;
    android_ycbcr to = {};
    /* this waits until the screen is done with the buffer, and closes the fence */
    const int fence = meta->nFenceFd;
    meta->nFenceFd = -1;
    status_t err = GraphicBufferMapper::get().lockAsyncYCbCr(
            window.handle, kWindowUsage, Rect(window.width, window.height), &to, fence);
    if (err != OK) {
        ALOGE("cannot write to a window: %d", err);
        fail(OMX_ErrorInsufficientResources);
        return false;
    }

    const size_t fromStride = mPicture.sps->mbWidth * 16, fromRows = mPicture.sps->mbHeight * 16;
    const size_t width = std::min<size_t>(window.width, fromStride);
    const size_t height = std::min<size_t>(window.height, fromRows);
    const sprd::Memory& pixels = *mPicture.frame->pixels;
    const uint8_t* from = pixels.data();
    const uint8_t* chroma = from + fromStride * fromRows;
    uint8_t* cb = static_cast<uint8_t*>(to.cb);
    uint8_t* cr = static_cast<uint8_t*>(to.cr);

    pixels.begin(false);
    copyPlane(static_cast<uint8_t*>(to.y), to.ystride, from, fromStride, width, height);
    if (to.chroma_step == 2 && cr == cb + 1) {
        copyPlane(cb, to.cstride, chroma, fromStride, width & ~1, height / 2);
    } else if (to.chroma_step == 1) {
        splitChroma(cb, cr, to.cstride, chroma, fromStride, width / 2, height / 2);
    } else {
        for (size_t y = 0; y < height / 2; y++) {
            for (size_t x = 0; x < width / 2; x++) {
                cb[y * to.cstride + x * to.chroma_step] = chroma[y * fromStride + 2 * x];
                cr[y * to.cstride + x * to.chroma_step] = chroma[y * fromStride + 2 * x + 1];
            }
        }
    }
    pixels.end(false);
    GraphicBufferMapper::get().unlock(window.handle);
    header->nFilledLen = sizeof(*meta);
    return true;
}

/* false if a picture has to wait */
bool AvcDecoder::sendPictures() {
    List<BufferInfo*>& queue = getPortQueue(kOutputPortIndex);

    for (;;) {
        if (!mPending) mPending = mDecoder->next(&mPicture);
        if (!mPending) return true;
        if (mOutputPortSettingsChange != NONE || !matchPort(*mPicture.sps)) return false;
        if (queue.empty()) return false;

        BufferInfo* info = *queue.begin();
        OMX_BUFFERHEADERTYPE* header = info->mHeader;
        if (!(mWindow ? copyToWindow(header) : copyToMemory(header))) return false;

        header->nOffset = 0;
        header->nTimeStamp = mPicture.time;
        header->nFlags = 0;
        mPending = false;
        mPicture = {};
        queue.erase(queue.begin());
        info->mOwnedByUs = false;
        notifyFillBufferDone(header);
    }
}

void AvcDecoder::sendEnd() {
    List<BufferInfo*>& queue = getPortQueue(kOutputPortIndex);

    if (mAllSent || queue.empty()) return;
    BufferInfo* info = *queue.begin();
    OMX_BUFFERHEADERTYPE* header = info->mHeader;
    header->nOffset = 0;
    header->nFilledLen = 0;
    header->nTimeStamp = 0;
    header->nFlags = OMX_BUFFERFLAG_EOS;
    queue.erase(queue.begin());
    info->mOwnedByUs = false;
    mAllSent = true;
    notifyFillBufferDone(header);
}

void AvcDecoder::onQueueFilled(OMX_U32) {
    if (mFailed || mOutputPortSettingsChange != NONE) return;
    work();
    /* nobody knows when it goes on */
    mDecoder->rest();
}

void AvcDecoder::work() {
    List<BufferInfo*>& queue = getPortQueue(kInputPortIndex);

    while (!mFailed) {
        if (!sendPictures()) return;
        if (mInputEnded) {
            sendEnd();
            return;
        }
        if (queue.empty()) return;

        BufferInfo* info = *queue.begin();
        OMX_BUFFERHEADERTYPE* header = info->mHeader;
        const uint8_t* data = header->pBuffer + header->nOffset;
        const uint8_t* end = data + header->nFilledLen;

        /* one unit at a time: each can finish pictures */
        const uint8_t* start = findStart(data, end);
        if (start < end) {
            const uint8_t* next = findStart(start + 3, end);
            decodeUnit(start, next - start, header->nTimeStamp);
            header->nFilledLen -= next - data;
            header->nOffset += next - data;
            if (header->nFilledLen) continue;
        }

        if (header->nFlags & OMX_BUFFERFLAG_EOS) {
            mInputEnded = true;
            mDecoder->drain();
        }
        header->nFilledLen = 0;
        header->nOffset = 0;
        queue.erase(queue.begin());
        info->mOwnedByUs = false;
        notifyEmptyBufferDone(header);
    }
}

/* What comes next does not follow what came before.  The headers stay: Android
 * does not send them again. */
void AvcDecoder::forget() {
    mDecoder->forget();
    mPending = false;
    mPicture = {};
    mInputEnded = false;
    mAllSent = false;
}

/* ---- windows ---- */

OMX_ERRORTYPE AvcDecoder::getExtensionIndex(const char* name, OMX_INDEXTYPE* index) {
    static const struct {
        const char* name;
        int32_t index;
    } kOurs[] = {
            {"OMX.google.android.index.enableAndroidNativeBuffers", kIndexNativeBuffers},
            {"OMX.google.android.index.getAndroidNativeBufferUsage", kIndexBufferUsage},
            {"OMX.google.android.index.storeANWBufferInMetadata", kIndexMetadata},
    };

    for (const auto& ours : kOurs) {
        if (strcmp(name, ours.name)) continue;
        *index = static_cast<OMX_INDEXTYPE>(ours.index);
        return OMX_ErrorNone;
    }
    return SoftVideoDecoderOMXComponent::getExtensionIndex(name, index);
}

OMX_ERRORTYPE AvcDecoder::internalGetParameter(OMX_INDEXTYPE index, OMX_PTR params) {
    if (static_cast<int32_t>(index) != kIndexBufferUsage)
        return SoftVideoDecoderOMXComponent::internalGetParameter(index, params);

    auto* usage = static_cast<GetAndroidNativeBufferUsageParams*>(params);
    if (usage->nSize != sizeof(*usage)) return OMX_ErrorBadParameter;
    if (usage->nPortIndex != kOutputPortIndex) return OMX_ErrorBadPortIndex;
    usage->nUsage = kWindowUsage;
    return OMX_ErrorNone;
}

OMX_ERRORTYPE AvcDecoder::internalSetParameter(OMX_INDEXTYPE index, const OMX_PTR params) {
    switch (static_cast<int32_t>(index)) {
        case kIndexNativeBuffers: {
            /* only together with the next one: the buffers then come one by one
             * with each request, and none is tied to a header */
            const auto* p = static_cast<const EnableAndroidNativeBuffersParams*>(params);
            if (p->nSize != sizeof(*p)) return OMX_ErrorBadParameter;
            return p->nPortIndex == kOutputPortIndex || !p->enable ? OMX_ErrorNone
                                                                   : OMX_ErrorBadPortIndex;
        }
        case kIndexMetadata: {
            const auto* p = static_cast<const StoreMetaDataInBuffersParams*>(params);
            if (p->nSize != sizeof(*p)) return OMX_ErrorBadParameter;
            if (p->nPortIndex != kOutputPortIndex)
                return p->bStoreMetaData ? OMX_ErrorBadPortIndex : OMX_ErrorNone;
            mWindow = p->bStoreMetaData;
            updatePortDefinitions(false);
            return OMX_ErrorNone;
        }
        default:
            return SoftVideoDecoderOMXComponent::internalSetParameter(index, params);
    }
}

void AvcDecoder::updatePortDefinitions(bool updateCrop, bool updateInputSize) {
    SoftVideoDecoderOMXComponent::updatePortDefinitions(updateCrop, updateInputSize);
    if (!mWindow) return;
    OMX_PARAM_PORTDEFINITIONTYPE& port = editPortInfo(kOutputPortIndex)->mDef;
    port.nBufferSize = sizeof(VideoNativeMetadata);
    port.format.video.eColorFormat = kWindowFormat;
}

void AvcDecoder::onPortFlushCompleted(OMX_U32 portIndex) {
    if (portIndex == kInputPortIndex) {
        forget();
    } else {
        mPending = false;
        mPicture = {};
    }
}

void AvcDecoder::onReset() {
    SoftVideoDecoderOMXComponent::onReset();
    forget();
    mFailed = false;
}

}  // namespace android
