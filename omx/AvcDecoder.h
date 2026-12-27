/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_OMX_AVC_DECODER_H_
#define SPRD_OMX_AVC_DECODER_H_

#include <memory>
#include <vector>

#include <log/log.h>
#include <media/stagefright/omx/SoftVideoDecoderOMXComponent.h>

#include "AvcLibrary.h"
#include "DmaBuffer.h"

namespace android {

/*
 * H.264 on the phone's video codec.  It decodes into its own contiguous
 * buffers, and finished pictures are copied out.  That costs a little time
 * and spares the codec from holding on to buffers that the screen needs.
 */
class AvcDecoder : public SoftVideoDecoderOMXComponent {
  public:
    AvcDecoder(const char* name, const OMX_CALLBACKTYPE* callbacks, OMX_PTR appData,
               OMX_COMPONENTTYPE** component);

    OMX_ERRORTYPE initCheck() const override;

  protected:
    ~AvcDecoder() override;
    void onQueueFilled(OMX_U32 portIndex) override;
    void onPortFlushCompleted(OMX_U32 portIndex) override;
    void onReset() override;

  private:
    struct Picture {
        DmaBuffer buffer;
        int holds = 0;
    };

    enum Result { kDone, kPortChanges, kFailed };

    static int hold(void* user, void* picture);
    static int drop(void* user, void* picture);
    static int needMemory(void* user, unsigned int size);
    static int needBlockInfo(void* user, unsigned int size, unsigned long* address);

    bool openLibrary();
    bool startDecoder();
    bool restart();
    void stopDecoder();
    Picture* freePicture();
    Result decodeUnit(const uint8_t* data, size_t size, OMX_TICKS time);
    Result checkFormat();
    void showPicture(const Picture* picture, uint64_t time);
    bool sendPending();
    void sendEnd();
    void fail(OMX_ERRORTYPE error);

    void* mLibrary = nullptr;
    sprd::Library mCalls = {};
    sprd::Handle mHandle = {};
    bool mStarted = false;
    bool mRestart = false;
    bool mFailed = false;
    bool mInputEnded = false;
    bool mAllSent = false;
    bool mNeedKeyFrame = true;
    int32_t mNextId = 0;

    std::unique_ptr<DmaPool> mPool;
    DmaBuffer mStream;
    std::unique_ptr<DmaBuffer> mExtra;
    std::vector<std::unique_ptr<DmaBuffer>> mBlockInfo;
    std::vector<std::unique_ptr<Picture>> mPictures;
    std::vector<std::unique_ptr<Picture>> mOldPictures;
    std::vector<uint8_t> mInternal;
    size_t mPictureSize = 0;
    uint32_t mCodedWidth = 0;
    uint32_t mCodedHeight = 0;

    /* finished, waiting for a buffer of the output port */
    const Picture* mPending = nullptr;
    uint64_t mPendingTime = 0;

    /* parameter sets, to start again after the decoder was reset */
    std::vector<uint8_t> mSps, mPps;
};

}  // namespace android

#endif
