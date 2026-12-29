/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_OMX_AVC_ENCODER_COMPONENT_H_
#define SPRD_OMX_AVC_ENCODER_COMPONENT_H_

#include <memory>
#include <vector>

#include <media/stagefright/omx/SoftVideoEncoderOMXComponent.h>

#include "DmaBuffer.h"
#include "VspDevice.h"
#include "avc/Encoder.h"

namespace android {

/*
 * H.264 encoder on the phone's video codec.  It reads the cameras' pictures
 * where they are; everything else is copied into a buffer of its own first.
 */
class AvcEncoder : public SoftVideoEncoderOMXComponent, private sprd::Allocator {
  public:
    AvcEncoder(const char* name, const OMX_CALLBACKTYPE* callbacks, OMX_PTR appData,
               OMX_COMPONENTTYPE** component);

    OMX_ERRORTYPE initCheck() const override;

  protected:
    void onQueueFilled(OMX_U32 portIndex) override;
    void onPortFlushCompleted(OMX_U32 portIndex) override;
    void onReset() override;
    OMX_ERRORTYPE internalGetParameter(OMX_INDEXTYPE index, OMX_PTR params) override;
    OMX_ERRORTYPE internalSetParameter(OMX_INDEXTYPE index, const OMX_PTR params) override;
    OMX_ERRORTYPE setConfig(OMX_INDEXTYPE index, const OMX_PTR params) override;

  private:
    using Source = sprd::Encoder::Source;

    /* sprd::Allocator */
    std::unique_ptr<sprd::Memory> allocate(size_t size, bool cached) override;
    void startOver() override;

    void makeRoom();
    bool start();
    bool findSource(OMX_BUFFERHEADERTYPE* header, Source* source);
    bool findInWindow(const uint8_t* data, Source* source);
    void copySource(const uint8_t* y, const uint8_t* u, const uint8_t* v, size_t step);
    void fail(OMX_ERRORTYPE error);

    std::shared_ptr<DmaPool> mPool;
    VspDevice mDevice;
    std::unique_ptr<sprd::Encoder> mEncoder;
    sprd::RateControl mRate;

    std::unique_ptr<DmaBuffer> mCopy;       /* a picture for the codec */
    std::vector<uint8_t> mPlanes;           /* the same on its way there */
    uint32_t mStride = 0, mRows = 0;        /* of mCopy */

    int mLevel = 10;                        /* at least, 10 * the number */
    uint32_t mKeyInterval = 30;             /* pictures; 0: only the first */
    uint32_t mSinceKey = 0;
    int mErrors = 0;
    bool mStarted = false, mHeadersSent = false, mFailed = false, mEnded = false;
    bool mKeyWanted = false, mBitrateChanged = false;
};

}  // namespace android

#endif
