/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPRD_OMX_AVC_DECODER_H_
#define SPRD_OMX_AVC_DECODER_H_

#include <memory>

#include <log/log.h>
#include <media/stagefright/omx/SoftVideoDecoderOMXComponent.h>

#include "DmaBuffer.h"
#include "VspDevice.h"
#include "avc/Decoder.h"

namespace android {

/*
 * H.264 on the phone's video codec.  It decodes into its own contiguous
 * buffers, and finished pictures are copied out.  That costs a little time
 * and spares the codec from holding on to buffers that the screen needs.
 *
 * An app gets them as planes in memory, or in the buffers of a window.  A
 * player always has a window, and Android does not start a decoder that
 * cannot serve one.
 */
class AvcDecoder : public SoftVideoDecoderOMXComponent, private sprd::Allocator {
  public:
    AvcDecoder(const char* name, const OMX_CALLBACKTYPE* callbacks, OMX_PTR appData,
               OMX_COMPONENTTYPE** component);

    OMX_ERRORTYPE initCheck() const override;

  protected:
    void onQueueFilled(OMX_U32 portIndex) override;
    void onPortFlushCompleted(OMX_U32 portIndex) override;
    void onReset() override;
    OMX_ERRORTYPE getExtensionIndex(const char* name, OMX_INDEXTYPE* index) override;
    OMX_ERRORTYPE internalGetParameter(OMX_INDEXTYPE index, OMX_PTR params) override;
    OMX_ERRORTYPE internalSetParameter(OMX_INDEXTYPE index, const OMX_PTR params) override;
    void updatePortDefinitions(bool updateCrop = true, bool updateInputSize = false) override;

  private:
    /* sprd::Allocator */
    std::unique_ptr<sprd::Memory> allocate(size_t size, bool cached) override;
    void startOver() override;

    void work();
    void decodeUnit(const uint8_t* data, size_t size, OMX_TICKS time);
    bool sendPictures();
    bool copyToMemory(OMX_BUFFERHEADERTYPE* header);
    bool copyToWindow(OMX_BUFFERHEADERTYPE* header);
    bool matchPort(const sprd::Sps& sps);
    void sendEnd();
    void forget();
    void fail(OMX_ERRORTYPE error);

    std::shared_ptr<DmaPool> mPool;
    VspDevice mDevice;
    std::unique_ptr<sprd::Decoder> mDecoder;

    /* finished, waiting for a buffer of the output port */
    bool mPending = false;
    sprd::Decoder::Shown mPicture;

    bool mWindow = false;       /* output buffers name the buffers of a window */
    bool mFailed = false;
    bool mInputEnded = false;
    bool mAllSent = false;
};

}  // namespace android

#endif
