/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "AvcDecoder.h"

#include <arm_neon.h>
#include <dlfcn.h>
#include <string.h>

#include <algorithm>

#include <log/log.h>
#include <media/stagefright/MediaDefs.h>

namespace android {

namespace {

constexpr size_t kStreamSize = 1024 * 1024;
constexpr size_t kInternalSize = 1024 * 1024;
constexpr size_t kMaxPictures = 20;     /* 16 references and what is on the way */
constexpr uint32_t kMaxWidth = 1280;
constexpr uint32_t kMaxHeight = 720;

const CodecProfileLevel kProfileLevels[] = {
    {OMX_VIDEO_AVCProfileBaseline, OMX_VIDEO_AVCLevel31},
    {OMX_VIDEO_AVCProfileMain, OMX_VIDEO_AVCLevel31},
    {OMX_VIDEO_AVCProfileHigh, OMX_VIDEO_AVCLevel31},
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
                                   callbacks, appData, component) {
    initPorts(4, kStreamSize / 2, 4, MEDIA_MIMETYPE_VIDEO_AVC);
    if (!openLibrary()) return;
    mPool.reset(new DmaPool());
    if (!mPool->ready()) {
        ALOGE("no codec or no contiguous memory");
        return;
    }
    if (!mStream.allocate(*mPool, kStreamSize, false)) return;
    startDecoder();
}

AvcDecoder::~AvcDecoder() {
    stopDecoder();
    if (mLibrary) dlclose(mLibrary);
}

OMX_ERRORTYPE AvcDecoder::initCheck() const {
    /* on an error, Android goes on to the next decoder in its list */
    return mStarted ? OMX_ErrorNone : OMX_ErrorInsufficientResources;
}

bool AvcDecoder::openLibrary() {
    mLibrary = dlopen("libomx_avcdec_hw_sprd.so", RTLD_NOW);
    if (!mLibrary) {
        ALOGE("%s", dlerror());
        return false;
    }

    const struct {
        const char* name;
        void** to;
    } symbols[] = {
        {"H264DecInit", (void**)&mCalls.init},
        {"H264DecMemInit", (void**)&mCalls.memInit},
        {"H264DecDecode", (void**)&mCalls.decode},
        {"H264DecGetInfo", (void**)&mCalls.getInfo},
        {"H264DecRelease", (void**)&mCalls.release},
        {"H264Dec_GetLastDspFrm", (void**)&mCalls.getLast},
        {"H264Dec_SetCurRecPic", (void**)&mCalls.setPicture},
        {"H264Dec_ReleaseRefBuffers", (void**)&mCalls.releaseReferences},
    };
    for (const auto& s : symbols) {
        *s.to = dlsym(mLibrary, s.name);
        if (!*s.to) {
            ALOGE("the library has no %s", s.name);
            return false;
        }
    }
    return true;
}

bool AvcDecoder::startDecoder() {
    sprd::CodecBuffer buffer = {};
    sprd::VideoFormat format = {};

    memset(&mHandle, 0, sizeof(mHandle));
    mHandle.user = this;
    mHandle.hold = hold;
    mHandle.drop = drop;
    mHandle.needMemory = needMemory;
    mHandle.needBlockInfo = needBlockInfo;
    mInternal.assign(kInternalSize, 0);
    buffer.data = mInternal.data();
    buffer.size = mInternal.size();
    format.standard = sprd::kStandardH264;
    format.format = sprd::kFormatNv12;

    int err = mCalls.init(&mHandle, &buffer, &format);
    if (err) {
        ALOGE("the codec does not start: %d", err);
        return false;
    }
    mStarted = true;
    mNeedKeyFrame = true;
    mPictureSize = 0;
    mCodedWidth = mCodedHeight = 0;
    return true;
}

void AvcDecoder::stopDecoder() {
    if (mStarted) mCalls.release(&mHandle);
    mStarted = false;
    mPending = nullptr;
    mPictures.clear();
    mOldPictures.clear();
    mBlockInfo.clear();
    mExtra.reset();
}

/* ---- the library calls these while it decodes ---- */

int AvcDecoder::hold(void*, void* picture) {
    if (picture) static_cast<Picture*>(picture)->holds++;
    return 0;
}

int AvcDecoder::drop(void*, void* picture) {
    Picture* p = static_cast<Picture*>(picture);

    if (p && p->holds > 0) p->holds--;
    return 0;
}

int AvcDecoder::needMemory(void* user, unsigned int size) {
    AvcDecoder* me = static_cast<AvcDecoder*>(user);
    sprd::CodecBuffer buffers[5] = {};      /* the second is the contiguous one */

    /* a new picture size: the old block information is of no use any more */
    me->mBlockInfo.clear();
    me->mExtra.reset(new DmaBuffer());
    if (!me->mExtra->allocate(*me->mPool, size, false)) return -1;
    buffers[1].data = me->mExtra->data();
    buffers[1].address = me->mExtra->address();
    buffers[1].size = size;
    return me->mCalls.memInit(&me->mHandle, buffers) ? -1 : 0;
}

int AvcDecoder::needBlockInfo(void* user, unsigned int size, unsigned long* address) {
    AvcDecoder* me = static_cast<AvcDecoder*>(user);

    if (me->mBlockInfo.size() >= 2 * kMaxPictures) return -1;
    std::unique_ptr<DmaBuffer> buffer(new DmaBuffer());
    if (!buffer->allocate(*me->mPool, size, false)) return -1;
    *address = buffer->address();
    me->mBlockInfo.push_back(std::move(buffer));
    return 0;
}

/* ---- decoding ---- */

void AvcDecoder::fail(OMX_ERRORTYPE error) {
    mFailed = true;
    notify(OMX_EventError, error, 0, nullptr);
}

AvcDecoder::Picture* AvcDecoder::freePicture() {
    for (auto& p : mPictures)
        if (!p->holds && p.get() != mPending) return p.get();
    if (mPictures.size() >= kMaxPictures) return nullptr;

    std::unique_ptr<Picture> p(new Picture());
    /* before the size is known, only parameter sets are decoded */
    if (!p->buffer.allocate(*mPool, mPictureSize ? mPictureSize : 4096, true)) return nullptr;
    mPictures.push_back(std::move(p));
    return mPictures.back().get();
}

AvcDecoder::Result AvcDecoder::checkFormat() {
    sprd::StreamInfo info = {};

    if (mCalls.getInfo(&mHandle, &info) || !info.width || !info.height) return kDone;
    if (info.width > kMaxWidth || info.height > kMaxWidth ||
        info.width * info.height > kMaxWidth * kMaxHeight) {
        ALOGE("%ux%u is too large", info.width, info.height);
        fail(OMX_ErrorFormatNotDetected);
        return kFailed;
    }

    uint32_t width = (info.width + 15) & ~15;
    uint32_t height = (info.height + 15) & ~15;
    if (width != mCodedWidth || height != mCodedHeight) {
        mCodedWidth = width;
        mCodedHeight = height;
        mPictureSize = width * height * 3 / 2;
        /* The library may still give back pictures of the old size */
        mPending = nullptr;
        mCalls.releaseReferences(&mHandle);
        for (auto& p : mPictures) mOldPictures.push_back(std::move(p));
        mPictures.clear();
    }

    uint32_t left = 0, top = 0, cropWidth = info.width, cropHeight = info.height;
    if (info.cropped && info.cropWidth && info.cropHeight &&
        info.cropLeft + info.cropWidth <= width && info.cropTop + info.cropHeight <= height) {
        left = info.cropLeft;
        top = info.cropTop;
        cropWidth = info.cropWidth;
        cropHeight = info.cropHeight;
    }
    CropSettingsMode mode = kCropSet;
    if (left != mCropLeft || top != mCropTop || cropWidth != mCropWidth ||
        cropHeight != mCropHeight) {
        mCropLeft = left;
        mCropTop = top;
        mCropWidth = cropWidth;
        mCropHeight = cropHeight;
        mode = kCropChanged;
    }
    bool portChanges = false;
    handlePortSettingsChange(&portChanges, width, height, OMX_COLOR_FormatYUV420Planar, mode);
    return portChanges ? kPortChanges : kDone;
}

/* One unit with its start code.  kDone means that the unit is used up. */
AvcDecoder::Result AvcDecoder::decodeUnit(const uint8_t* data, size_t size, OMX_TICKS time) {
    const uint8_t* start = findStart(data, data + size);
    if (start + 3 >= data + size || size > mStream.size()) return kDone;
    int type = start[3] & 31;

    if (type == 6 || type == 9) return kDone;       /* nothing for the codec */
    if (type == 7) mSps.assign(data, data + size);
    if (type == 8) mPps.assign(data, data + size);
    bool isPicture = type >= 1 && type <= 5;
    if (isPicture && !mPictureSize) return kDone;   /* no parameters yet */

    Picture* picture = freePicture();
    if (!picture) {
        ALOGE("no free picture");
        fail(OMX_ErrorInsufficientResources);
        return kFailed;
    }

    sprd::Input in = {};
    sprd::Output out = {};
    memcpy(mStream.data(), data, size);
    in.data = mStream.data();
    in.address = mStream.address();
    in.size = size;
    in.needKeyFrame = mNeedKeyFrame;
    in.time = time;
    in.show = 1;
    mCalls.setPicture(&mHandle, picture->buffer.data(),
                      reinterpret_cast<uint8_t*>(picture->buffer.address()), picture, mNextId++);
    int err = mCalls.decode(&mHandle, &in, &out);

    if (err == sprd::kErrorMemory || err == sprd::kErrorUnsupported) {
        ALOGE("the codec gives up: %d", err);
        fail(err == sprd::kErrorMemory ? OMX_ErrorInsufficientResources
                                       : OMX_ErrorFormatNotDetected);
        return kFailed;
    }
    mOldPictures.erase(std::remove_if(mOldPictures.begin(), mOldPictures.end(),
                                      [](const auto& p) { return !p->holds; }),
                       mOldPictures.end());
    if (isPicture) mNeedKeyFrame = err != sprd::kOk;
    if (err) ALOGV("unit of type %d: %d", type, err);

    if (out.valid && out.picture) showPicture(static_cast<Picture*>(out.picture), out.time);
    return type == 7 && !err ? checkFormat() : kDone;
}

void AvcDecoder::showPicture(const Picture* picture, uint64_t time) {
    mPending = picture;
    mPendingTime = time;
    sendPending();
}

/* false if the picture has to wait */
bool AvcDecoder::sendPending() {
    if (!mPending) return true;
    List<BufferInfo*>& queue = getPortQueue(kOutputPortIndex);
    if (queue.empty() || mOutputPortSettingsChange != NONE) return false;

    BufferInfo* info = *queue.begin();
    OMX_BUFFERHEADERTYPE* header = info->mHeader;
    size_t stride = outputBufferWidth();
    size_t rows = outputBufferHeight();
    size_t size = stride * rows * 3 / 2;
    size_t width = std::min<size_t>(stride, mCodedWidth);
    size_t height = std::min<size_t>(rows, mCodedHeight);

    if (header->nAllocLen < size) {
        ALOGE("output buffer too small");
        fail(OMX_ErrorInsufficientResources);
        return false;
    }
    const uint8_t* from = mPending->buffer.data();
    uint8_t* to = header->pBuffer;
    uint8_t* u = to + stride * rows;

    mPending->buffer.begin(false);
    copyPlane(to, stride, from, mCodedWidth, width, height);
    splitChroma(u, u + stride / 2 * (rows / 2), stride / 2, from + mCodedWidth * mCodedHeight,
                mCodedWidth, width / 2, height / 2);
    mPending->buffer.end(false);
    mPending = nullptr;

    header->nOffset = 0;
    header->nFilledLen = size;
    header->nTimeStamp = mPendingTime;
    header->nFlags = 0;
    queue.erase(queue.begin());
    info->mOwnedByUs = false;
    notifyFillBufferDone(header);
    return true;
}

void AvcDecoder::sendEnd() {
    List<BufferInfo*>& queue = getPortQueue(kOutputPortIndex);

    while (!mAllSent) {
        void* picture = nullptr;
        int32_t id;
        uint64_t time = 0;

        if (!sendPending()) return;
        if (mPictureSize && !mCalls.getLast(&mHandle, &picture, &id, &time) && picture) {
            mPending = static_cast<Picture*>(picture);
            mPendingTime = time;
            continue;
        }
        if (queue.empty()) return;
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
}

void AvcDecoder::onQueueFilled(OMX_U32) {
    if (mFailed || mOutputPortSettingsChange != NONE) return;
    if (mRestart && !restart()) return;

    List<BufferInfo*>& queue = getPortQueue(kInputPortIndex);

    while (!mFailed) {
        if (!sendPending()) return;
        if (mInputEnded) {
            sendEnd();
            return;
        }
        if (queue.empty()) return;

        BufferInfo* info = *queue.begin();
        OMX_BUFFERHEADERTYPE* header = info->mHeader;
        const uint8_t* data = header->pBuffer + header->nOffset;
        const uint8_t* end = data + header->nFilledLen;

        /* one unit at a time: each can finish a picture */
        const uint8_t* start = findStart(data, end);
        if (start < end) {
            const uint8_t* next = findStart(start + 3, end);
            /* a fourth zero belongs to the next start code */
            if (next < end && next[-1] == 0) next--;
            Result result = decodeUnit(start, next - start, header->nTimeStamp);
            if (result == kFailed) return;
            header->nFilledLen -= next - data;
            header->nOffset += next - data;
            if (result == kPortChanges) return;
            if (header->nFilledLen) continue;
        }

        if (header->nFlags & OMX_BUFFERFLAG_EOS) mInputEnded = true;
        header->nFilledLen = 0;
        header->nOffset = 0;
        queue.erase(queue.begin());
        info->mOwnedByUs = false;
        notifyEmptyBufferDone(header);
    }
}

void AvcDecoder::onPortFlushCompleted(OMX_U32 portIndex) {
    if (portIndex == kOutputPortIndex) mPending = nullptr;
    if (portIndex != kInputPortIndex) return;
    /* seeking: what comes next does not follow what came before */
    mInputEnded = false;
    mAllSent = false;
    mNeedKeyFrame = true;
    mPending = nullptr;
    if (mStarted && mPictureSize) mCalls.releaseReferences(&mHandle);
}

void AvcDecoder::onReset() {
    SoftVideoDecoderOMXComponent::onReset();
    mFailed = false;
    mInputEnded = false;
    mAllSent = false;
    mRestart = true;
}

/* After a reset.  Android does not send the parameters again. */
bool AvcDecoder::restart() {
    std::vector<uint8_t> sps = mSps, pps = mPps;

    mRestart = false;
    stopDecoder();
    if (!startDecoder()) {
        fail(OMX_ErrorInsufficientResources);
        return false;
    }
    if (!sps.empty() && decodeUnit(sps.data(), sps.size(), 0) != kDone) return false;
    if (!pps.empty()) decodeUnit(pps.data(), pps.size(), 0);
    return !mFailed;
}

}  // namespace android
