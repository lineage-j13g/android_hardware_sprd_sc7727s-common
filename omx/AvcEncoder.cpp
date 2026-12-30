/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "AvcEncoder.h"

#include <arm_neon.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>

#include <cutils/properties.h>
#include <gralloc_handle.h>
#include <log/log.h>
#include <media/hardware/HardwareAPI.h>
#include <media/hardware/MetadataBufferType.h>
#include <media/stagefright/MediaDefs.h>
#include <nativebase/nativebase.h>
#include <ui/Fence.h>

namespace android {

namespace {

const char kProgram[] = "/vendor/firmware/sc8830-avcenc.bin";
constexpr int kMostErrors = 3;          /* in a row */

const CodecProfileLevel kProfileLevels[] = {
    {OMX_VIDEO_AVCProfileConstrainedBaseline, OMX_VIDEO_AVCLevel31},
    {OMX_VIDEO_AVCProfileBaseline, OMX_VIDEO_AVCLevel31},
};

const struct {
    OMX_VIDEO_AVCLEVELTYPE omx;
    int level;
} kLevels[] = {
        {OMX_VIDEO_AVCLevel1, 10},  {OMX_VIDEO_AVCLevel1b, 11}, {OMX_VIDEO_AVCLevel11, 11},
        {OMX_VIDEO_AVCLevel12, 12}, {OMX_VIDEO_AVCLevel13, 13}, {OMX_VIDEO_AVCLevel2, 20},
        {OMX_VIDEO_AVCLevel21, 21}, {OMX_VIDEO_AVCLevel22, 22}, {OMX_VIDEO_AVCLevel3, 30},
        {OMX_VIDEO_AVCLevel31, 31}, {OMX_VIDEO_AVCLevel32, 32}, {OMX_VIDEO_AVCLevel4, 40},
        {OMX_VIDEO_AVCLevel41, 41},
};

std::vector<uint8_t> readFile(const char* name) {
    std::vector<uint8_t> data(sprd::kEncoderProgramSize + 1);
    const int fd = open(name, O_RDONLY | O_CLOEXEC);
    const ssize_t size = fd < 0 ? 0 : TEMP_FAILURE_RETRY(read(fd, data.data(), data.size()));

    if (fd >= 0) close(fd);
    data.resize(std::max<ssize_t>(size, 0));
    return data;
}

/* one row of Cb and Cr in turn */
void joinChroma(uint8_t* to, const uint8_t* u, const uint8_t* v, size_t width) {
    size_t x = 0;

    for (; x + 16 <= width; x += 16) {
        const uint8x16x2_t both = {{vld1q_u8(u + x), vld1q_u8(v + x)}};
        vst2q_u8(to + 2 * x, both);
    }
    for (; x < width; x++) {
        to[2 * x] = u[x];
        to[2 * x + 1] = v[x];
    }
}

}  // namespace

AvcEncoder::AvcEncoder(const char* name, const OMX_CALLBACKTYPE* callbacks, OMX_PTR appData,
                       OMX_COMPONENTTYPE** component)
    : SoftVideoEncoderOMXComponent(name, "video_encoder.avc", OMX_VIDEO_CodingAVC, kProfileLevels,
                                   sizeof(kProfileLevels) / sizeof(kProfileLevels[0]), 176, 144,
                                   callbacks, appData, component),
      mPool(std::make_shared<DmaPool>()) {
    initPorts(4, 4, 1, MEDIA_MIMETYPE_VIDEO_AVC);
    makeRoom();
    /* false leaves the work to the software encoder */
    if (!property_get_bool("persist.vendor.media.h264_chip_enc", true)) return;
    if (!mDevice.ready() || !mPool->ready()) {
        ALOGE("no codec or no memory for it");
        return;
    }
    std::vector<uint8_t> program = readFile(kProgram);
    if (program.size() != sprd::kEncoderProgramSize) {
        ALOGE("%s is missing or not the right one", kProgram);
        return;
    }
    mEncoder.reset(new sprd::Encoder(&mDevice, this, std::move(program)));
}

OMX_ERRORTYPE AvcEncoder::initCheck() const {
    /* on an error, Android goes on to the next encoder in its list */
    return mEncoder ? OMX_ErrorNone : OMX_ErrorInsufficientResources;
}

std::unique_ptr<sprd::Memory> AvcEncoder::allocate(size_t size, bool cached) {
    return DmaBuffer::make(mPool, size, cached);
}

void AvcEncoder::startOver() {
    mPool = std::make_shared<DmaPool>();
}

void AvcEncoder::fail(OMX_ERRORTYPE error) {
    mFailed = true;
    notify(OMX_EventError, error, 0, nullptr);
}

/* ---- settings ---- */

OMX_ERRORTYPE AvcEncoder::internalGetParameter(OMX_INDEXTYPE index, OMX_PTR params) {
    switch (static_cast<int>(index)) {
        case OMX_IndexParamVideoBitrate: {
            auto* p = static_cast<OMX_VIDEO_PARAM_BITRATETYPE*>(params);

            if (!isValidOMXParam(p)) return OMX_ErrorBadParameter;
            if (p->nPortIndex != kOutputPortIndex) return OMX_ErrorBadPortIndex;
            p->eControlRate = OMX_Video_ControlRateVariable;
            p->nTargetBitrate = mBitrate;
            return OMX_ErrorNone;
        }
        case OMX_IndexParamVideoAvc: {
            auto* p = static_cast<OMX_VIDEO_PARAM_AVCTYPE*>(params);

            if (!isValidOMXParam(p)) return OMX_ErrorBadParameter;
            if (p->nPortIndex != kOutputPortIndex) return OMX_ErrorBadPortIndex;
            p->eProfile = static_cast<OMX_VIDEO_AVCPROFILETYPE>(
                    OMX_VIDEO_AVCProfileConstrainedBaseline);
            p->eLevel = OMX_VIDEO_AVCLevel1;
            for (const auto& l : kLevels)
                if (l.level <= mLevel) p->eLevel = l.omx;
            p->nRefFrames = 1;
            p->nPFrames = mKeyInterval - 1;
            p->nBFrames = 0;
            p->bUseHadamard = OMX_TRUE;
            p->nAllowedPictureTypes = OMX_VIDEO_PictureTypeI | OMX_VIDEO_PictureTypeP;
            p->nRefIdx10ActiveMinus1 = p->nRefIdx11ActiveMinus1 = 0;
            p->bEntropyCodingCABAC = OMX_FALSE;
            p->bWeightedPPrediction = p->bconstIpred = OMX_FALSE;
            p->bDirect8x8Inference = p->bDirectSpatialTemporal = OMX_FALSE;
            p->nCabacInitIdc = 0;
            p->eLoopFilterMode = OMX_VIDEO_AVCLoopFilterEnable;
            return OMX_ErrorNone;
        }
        default:
            return SoftVideoEncoderOMXComponent::internalGetParameter(index, params);
    }
}

OMX_ERRORTYPE AvcEncoder::internalSetParameter(OMX_INDEXTYPE index, const OMX_PTR params) {
    switch (static_cast<int>(index)) {
        case OMX_IndexParamVideoBitrate: {
            const auto* p = static_cast<const OMX_VIDEO_PARAM_BITRATETYPE*>(params);

            if (!isValidOMXParam(p)) return OMX_ErrorBadParameter;
            if (p->nPortIndex != kOutputPortIndex) return OMX_ErrorBadPortIndex;
            mBitrate = p->nTargetBitrate;
            mBitrateChanged = true;
            return OMX_ErrorNone;
        }
        case OMX_IndexParamVideoAvc: {
            const auto* p = static_cast<const OMX_VIDEO_PARAM_AVCTYPE*>(params);

            if (!isValidOMXParam(p)) return OMX_ErrorBadParameter;
            if (p->nPortIndex != kOutputPortIndex) return OMX_ErrorBadPortIndex;
            /* what else is asked for can only be taken as a wish */
            for (const auto& l : kLevels)
                if (l.omx == p->eLevel) mLevel = l.level;
            mKeyInterval = p->nPFrames == 0xffffffff
                                   ? 0
                                   : (p->nPFrames + 1) * (std::min<OMX_U32>(p->nBFrames, 16) + 1);
            return OMX_ErrorNone;
        }
        default: {
            const OMX_ERRORTYPE err =
                    SoftVideoEncoderOMXComponent::internalSetParameter(index, params);
            makeRoom();
            return err;
        }
    }
}

/* A macroblock can be sent as its samples.  Then the picture does not get
 * smaller, and there is a little on top. */
void AvcEncoder::makeRoom() {
    const uint32_t mbs = ((mWidth + 15) / 16) * ((mHeight + 15) / 16);
    editPortInfo(kOutputPortIndex)->mDef.nBufferSize = mbs * 390 + 4096;
}

OMX_ERRORTYPE AvcEncoder::setConfig(OMX_INDEXTYPE index, const OMX_PTR params) {
    switch (static_cast<int>(index)) {
        case OMX_IndexConfigVideoIntraVOPRefresh: {
            const auto* p = static_cast<const OMX_CONFIG_INTRAREFRESHVOPTYPE*>(params);

            if (!isValidOMXParam(p)) return OMX_ErrorBadParameter;
            if (p->nPortIndex != kOutputPortIndex) return OMX_ErrorBadPortIndex;
            if (p->IntraRefreshVOP) mKeyWanted = true;
            return OMX_ErrorNone;
        }
        case OMX_IndexConfigVideoBitrate: {
            const auto* p = static_cast<const OMX_VIDEO_CONFIG_BITRATETYPE*>(params);

            if (!isValidOMXParam(p)) return OMX_ErrorBadParameter;
            if (p->nPortIndex != kOutputPortIndex) return OMX_ErrorBadPortIndex;
            mBitrate = p->nEncodeBitrate;
            mBitrateChanged = true;
            return OMX_ErrorNone;
        }
        default:
            return SimpleSoftOMXComponent::setConfig(index, params);
    }
}

/* ---- pictures ---- */

bool AvcEncoder::start() {
    const uint32_t mbWidth = (mWidth + 15) / 16, mbHeight = (mHeight + 15) / 16;

    /* The encoder lets go of all memory first, so this comes behind it */
    mCopy.reset();
    if (mWidth <= 0 || mHeight <= 0 ||
        mEncoder->start(mWidth, mHeight, mBitrate, mFramerate, mLevel) != sprd::kOk)
        return false;
    mStride = mbWidth * 16;
    mRows = mbHeight * 16;
    mCopy = DmaBuffer::make(mPool, mStride * mRows * 3 / 2, true);
    if (!mCopy) return false;
    if (mInputDataIsMeta) mPlanes.resize(mWidth * mHeight * 3 / 2);
    mRate.start(mBitrate, mFramerate, mbWidth * mbHeight);
    mBitrateChanged = false;
    mSinceKey = 0;
    mStarted = true;
    return true;
}

/* A picture of a window that the codec can read in place: NV12 from our gralloc */
bool AvcEncoder::findInWindow(const uint8_t* data, Source* source) {
    const auto* meta = reinterpret_cast<const VideoNativeMetadata*>(data);
    if (meta->eType != kMetadataBufferTypeANWBuffer || !meta->pBuffer) return false;

    const ANativeWindowBuffer* buffer = meta->pBuffer;
    const buffer_handle_t handle = buffer->handle;
    if (buffer->format != HAL_PIXEL_FORMAT_YCbCr_420_888 || buffer->width != mWidth ||
        buffer->height != mHeight || !handle || handle->numFds != GRALLOC_HANDLE_NUM_FDS ||
        handle->numInts != GRALLOC_HANDLE_NUM_INTS)
        return false;
    const gralloc_handle_t* h = gralloc_handle(handle);
    /* the codec always reads whole macroblocks */
    if (h->magic != GRALLOC_HANDLE_MAGIC || h->stride < mStride || h->stride & 7) return false;

    uint32_t address, size;
    if (!mPool->address(h->prime_fd, &address, &size) || size < h->stride * mRows * 3 / 2)
        return false;
    *source = {address, address + h->stride * h->height, h->stride};
    return true;
}

/* "step": from one Cb to the next */
void AvcEncoder::copySource(const uint8_t* y, const uint8_t* u, const uint8_t* v, size_t step) {
    const size_t width = mWidth, height = mHeight, halfWidth = width / 2;
    uint8_t* to = mCopy->data();

    mCopy->begin(true);
    /* the edges go on to the end of the last macroblocks: that costs least */
    for (size_t row = 0; row < mRows; row++, to += mStride) {
        const uint8_t* from = y + std::min(row, height - 1) * width;
        memcpy(to, from, width);
        memset(to + width, from[width - 1], mStride - width);
    }
    for (size_t row = 0; row < mRows / 2; row++, to += mStride) {
        const size_t at = std::min(row, height / 2 - 1) * halfWidth * step;
        if (step == 2) memcpy(to, u + at, width);
        else joinChroma(to, u + at, v + at, halfWidth);
        for (size_t x = width; x < mStride; x++) to[x] = to[x - 2];
    }
    mCopy->end(true);
}

bool AvcEncoder::findSource(OMX_BUFFERHEADERTYPE* header, Source* source) {
    const uint8_t* data = header->pBuffer + header->nOffset;
    const size_t area = mWidth * mHeight;

    if (validateInputBuffer(header) != OMX_ErrorNone) return false;
    if (mInputDataIsMeta) {
        auto* meta = reinterpret_cast<VideoNativeMetadata*>(const_cast<uint8_t*>(data));
        if (meta->eType == kMetadataBufferTypeANWBuffer && meta->nFenceFd >= 0) {
            sp<Fence> fence = new Fence(meta->nFenceFd);
            meta->nFenceFd = -1;
            if (fence->wait(1000) != OK) ALOGW("the picture is late");
        }
        if (findInWindow(data, source)) return true;
        data = extractGraphicBuffer(mPlanes.data(), mPlanes.size(), data, header->nFilledLen,
                                    mWidth, mHeight);
        if (!data) return false;
    }
    const uint8_t* chroma = data + area;
    if (!mInputDataIsMeta && mColorFormat == OMX_COLOR_FormatYUV420SemiPlanar)
        copySource(data, chroma, nullptr, 2);
    else
        copySource(data, chroma, chroma + area / 4, 1);
    *source = {mCopy->address(), mCopy->address() + mStride * mRows, mStride};
    return true;
}

void AvcEncoder::onQueueFilled(OMX_U32) {
    List<BufferInfo*>& inputs = getPortQueue(kInputPortIndex);
    List<BufferInfo*>& outputs = getPortQueue(kOutputPortIndex);

    if (mFailed || mEnded) return;
    if (!mStarted && !start()) {
        ALOGE("cannot encode %dx%d", mWidth, mHeight);
        fail(OMX_ErrorUnsupportedSetting);
        return;
    }
    while (!mFailed && !mEnded && !inputs.empty() && !outputs.empty()) {
        BufferInfo* info = *outputs.begin();
        OMX_BUFFERHEADERTYPE* out = info->mHeader;
        auto send = [&]() {
            outputs.erase(outputs.begin());
            info->mOwnedByUs = false;
            notifyFillBufferDone(out);
        };

        out->nOffset = 0;
        out->nFilledLen = 0;
        out->nFlags = 0;
        if (!mHeadersSent) {
            const std::vector<uint8_t>& headers = mEncoder->headers();
            if (out->nAllocLen < headers.size()) return fail(OMX_ErrorInsufficientResources);
            memcpy(out->pBuffer, headers.data(), headers.size());
            out->nFilledLen = headers.size();
            out->nFlags = OMX_BUFFERFLAG_CODECCONFIG;
            out->nTimeStamp = 0;
            mHeadersSent = true;
            send();
            continue;
        }

        BufferInfo* inInfo = *inputs.begin();
        OMX_BUFFERHEADERTYPE* in = inInfo->mHeader;
        bool encoded = false;

        if (in->nFilledLen) {
            Source source;
            if (!findSource(in, &source)) {
                ALOGE("a picture that nobody can read");
                return fail(OMX_ErrorUndefined);
            }
            if (mBitrateChanged) mRate.setBitrate(mBitrate);
            mBitrateChanged = false;
            const bool key = mKeyWanted || (mKeyInterval && mSinceKey >= mKeyInterval);
            const int qp = mRate.choose(key || !mSinceKey, in->nTimeStamp);
            sprd::Result result = mEncoder->encode(source, key || !mSinceKey, qp);
            /* the codec was reset, and starts again from here */
            if (result == sprd::kNoHardware) result = mEncoder->encode(source, true, qp);
            if (result == sprd::kUnsupported) return fail(OMX_ErrorUnsupportedSetting);
            if (result != sprd::kOk) {
                ALOGE("the codec does not encode");
                if (++mErrors >= kMostErrors) return fail(OMX_ErrorHardware);
            } else {
                mErrors = 0;
                mRate.done(mEncoder->size() * 8);
                if (mEncoder->isKey()) {
                    mSinceKey = 0;
                    mKeyWanted = false;
                }
                mSinceKey++;
                if (mEncoder->size() > out->nAllocLen) {
                    ALOGE("a picture of %zu bytes does not fit", mEncoder->size());
                    mKeyWanted = true;      /* the next one cannot lean on it */
                } else {
                    memcpy(out->pBuffer, mEncoder->data(), mEncoder->size());
                    out->nFilledLen = mEncoder->size();
                    out->nFlags = OMX_BUFFERFLAG_ENDOFFRAME |
                                  (mEncoder->isKey() ? OMX_BUFFERFLAG_SYNCFRAME : 0);
                    encoded = true;
                }
            }
        }
        out->nTimeStamp = in->nTimeStamp;
        if (in->nFlags & OMX_BUFFERFLAG_EOS) {
            out->nFlags |= OMX_BUFFERFLAG_EOS;
            mEnded = true;
        }
        inputs.erase(inputs.begin());
        inInfo->mOwnedByUs = false;
        notifyEmptyBufferDone(in);
        if (encoded || mEnded) send();
    }
}

void AvcEncoder::onPortFlushCompleted(OMX_U32 portIndex) {
    if (portIndex == kInputPortIndex) {
        mKeyWanted = true;
        mEnded = false;
    }
}

void AvcEncoder::onReset() {
    mStarted = mHeadersSent = mFailed = mEnded = mKeyWanted = false;
    mErrors = 0;
}

}  // namespace android
