/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The interface of Spreadtrum's closed libomx_avcdec_hw_sprd.so, as far as it
 * is used here.  It programs the codec itself through /dev/sprd_vsp.
 */

#ifndef SPRD_OMX_AVC_LIBRARY_H_
#define SPRD_OMX_AVC_LIBRARY_H_

#include <stdint.h>

namespace sprd {

enum {
    kOk = 0,
    kErrorMemory = -3,
    kErrorStream = -5,
    kErrorHardware = -7,
    kErrorUnsupported = -8,
};

enum { kStandardH264 = 4 };
enum { kFormatNv12 = 2 };

struct VideoFormat {
    int32_t standard;
    int32_t width;
    int32_t height;
    int32_t extraSize;
    void* extra;
    unsigned long extraAddress;
    int32_t format;
};

struct CodecBuffer {
    uint8_t* data;
    unsigned long address;
    uint32_t size;
    int32_t frames;
    uint8_t* internal;
    int32_t internalSize;
};

struct Input {
    uint8_t* data;
    unsigned long address;
    uint32_t size;          /* on return: bytes used */
    int32_t last;
    int32_t needKeyFrame;
    uint64_t time;
    int32_t show;
    int32_t errors;
    struct {
        uint16_t start, end;
    } error[30];
};

struct Output {
    uint8_t *y, *u, *v;
    uint32_t width, height;
    int32_t transposed;
    uint64_t time;
    int32_t valid;
    int32_t badBlocks;
    void* picture;          /* the pointer given to setPicture() */
    int needBuffer;
    int32_t id;
    uint8_t sawSps, sawPps;
};

struct StreamInfo {
    uint32_t profile;
    uint32_t width, height;
    uint32_t fullRange;
    uint32_t matrix;
    uint32_t pixelWidth, pixelHeight;
    uint32_t cropped;
    uint32_t cropLeft, cropWidth, cropTop, cropHeight;
    uint32_t references;
    uint32_t hasB;
};

struct Handle {
    void* priv;
    void* user;
    int (*hold)(void* user, void* picture);
    int (*drop)(void* user, void* picture);
    int (*needMemory)(void* user, unsigned int size);
    int (*needBlockInfo)(void* user, unsigned int size, unsigned long* address);
};

struct Library {
    int (*init)(Handle*, CodecBuffer*, VideoFormat*);
    int (*memInit)(Handle*, CodecBuffer*);
    int (*decode)(Handle*, Input*, Output*);
    int (*getInfo)(Handle*, StreamInfo*);
    int (*release)(Handle*);
    int (*getLast)(Handle*, void** picture, int32_t* id, uint64_t* time);
    void (*setPicture)(Handle*, uint8_t* data, uint8_t* address, void* picture, int32_t id);
    void (*releaseReferences)(Handle*);
};

}  // namespace sprd

#endif
