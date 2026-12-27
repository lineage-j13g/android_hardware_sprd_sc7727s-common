/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <media/hardware/OMXPluginBase.h>
#include <media/stagefright/foundation/ADebug.h>
#include <utils/String8.h>

#include "AvcDecoder.h"

namespace android {

namespace {

const char kName[] = "OMX.sprd.h264.decoder";
const char kRole[] = "video_decoder.avc";

struct Plugin : public OMXPluginBase {
    OMX_ERRORTYPE makeComponentInstance(const char* name, const OMX_CALLBACKTYPE* callbacks,
                                        OMX_PTR appData, OMX_COMPONENTTYPE** component) override {
        if (strcmp(name, kName)) return OMX_ErrorInvalidComponentName;

        sp<SoftOMXComponent> codec = new AvcDecoder(name, callbacks, appData, component);
        OMX_ERRORTYPE err = codec->initCheck();
        if (err != OMX_ErrorNone) return err;
        codec->incStrong(this);
        return OMX_ErrorNone;
    }

    OMX_ERRORTYPE destroyComponentInstance(OMX_COMPONENTTYPE* component) override {
        SoftOMXComponent* codec = static_cast<SoftOMXComponent*>(component->pComponentPrivate);

        codec->prepareForDestruction();
        CHECK_EQ(codec->getStrongCount(), 1);
        codec->decStrong(this);
        return OMX_ErrorNone;
    }

    OMX_ERRORTYPE enumerateComponents(OMX_STRING name, size_t size, OMX_U32 index) override {
        if (index) return OMX_ErrorNoMore;
        strlcpy(name, kName, size);
        return OMX_ErrorNone;
    }

    OMX_ERRORTYPE getRolesOfComponent(const char* name, Vector<String8>* roles) override {
        if (strcmp(name, kName)) return OMX_ErrorInvalidComponentName;
        roles->clear();
        roles->push(String8(kRole));
        return OMX_ErrorNone;
    }
};

}  // namespace

/* the media service looks for this one by its C++ name and the other by C */
OMXPluginBase* createOMXPlugin() {
    return new Plugin();
}

}  // namespace android

extern "C" void destroyOMXPlugin(android::OMXPluginBase* plugin) {
    delete plugin;
}
