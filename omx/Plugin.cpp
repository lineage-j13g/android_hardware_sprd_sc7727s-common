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
#include "AvcEncoder.h"

namespace android {

namespace {

template <class T>
sp<SoftOMXComponent> make(const char* name, const OMX_CALLBACKTYPE* callbacks, OMX_PTR appData,
                          OMX_COMPONENTTYPE** component, OMX_ERRORTYPE* err) {
    T* codec = new T(name, callbacks, appData, component);
    *err = codec->initCheck();
    return codec;
}

const struct Codec {
    const char* name;
    const char* role;
    sp<SoftOMXComponent> (*make)(const char*, const OMX_CALLBACKTYPE*, OMX_PTR,
                                 OMX_COMPONENTTYPE**, OMX_ERRORTYPE*);
} kCodecs[] = {
        {"OMX.sprd.h264.decoder", "video_decoder.avc", make<AvcDecoder>},
        {"OMX.sprd.h264.encoder", "video_encoder.avc", make<AvcEncoder>},
};
constexpr size_t kCount = sizeof(kCodecs) / sizeof(kCodecs[0]);

const Codec* find(const char* name) {
    for (const Codec& c : kCodecs)
        if (!strcmp(name, c.name)) return &c;
    return nullptr;
}

struct Plugin : public OMXPluginBase {
    OMX_ERRORTYPE makeComponentInstance(const char* name, const OMX_CALLBACKTYPE* callbacks,
                                        OMX_PTR appData, OMX_COMPONENTTYPE** component) override {
        const Codec* c = find(name);
        if (!c) return OMX_ErrorInvalidComponentName;

        OMX_ERRORTYPE err;
        sp<SoftOMXComponent> codec = c->make(name, callbacks, appData, component, &err);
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
        if (index >= kCount) return OMX_ErrorNoMore;
        strlcpy(name, kCodecs[index].name, size);
        return OMX_ErrorNone;
    }

    OMX_ERRORTYPE getRolesOfComponent(const char* name, Vector<String8>* roles) override {
        const Codec* c = find(name);
        if (!c) return OMX_ErrorInvalidComponentName;
        roles->clear();
        roles->push(String8(c->role));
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
