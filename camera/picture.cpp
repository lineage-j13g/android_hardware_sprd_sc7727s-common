/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "picture.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#include <jpeglib.h>
#include <libyuv.h>
#include <log/log.h>

namespace {

void split(const uint8_t* in, uint8_t* u, uint8_t* v, int pairs) {
    for (int i = 0; i < pairs; i++) {
        u[i] = in[2 * i];
        v[i] = in[2 * i + 1];
    }
}

/* the largest part of the crop with the output's proportions, on even points */
Rect16 fit(const Picture& in, Rect16 c, int width, int height) {
    c.x = std::min(std::max(c.x, 0), in.width - 16);
    c.y = std::min(std::max(c.y, 0), in.height - 16);
    c.width = std::min(std::max(c.width, 16), in.width - c.x);
    c.height = std::min(std::max(c.height, 16), in.height - c.y);

    int w = std::min<int64_t>(c.width, (int64_t)c.height * width / height);
    int h = std::min<int64_t>(c.height, (int64_t)c.width * height / width);
    c.x = (c.x + (c.width - w) / 2) & ~1;
    c.y = (c.y + (c.height - h) / 2) & ~1;
    c.width = std::max(w & ~1, 2);
    c.height = std::max(h & ~1, 2);
    return c;
}

struct I420 {
    std::vector<uint8_t> data;
    uint8_t *y, *u, *v;
    int stride, half;

    I420(int width, int height) {
        stride = (width + 15) & ~15;
        half = stride / 2;
        data.resize(stride * height + 2 * half * ((height + 1) / 2));
        y = data.data();
        u = y + stride * height;
        v = u + half * ((height + 1) / 2);
    }
};

I420 scaled(const Picture& in, const Rect16& c, int width, int height) {
    /* cached memory first, half of the colour lines dropped */
    I420 part(c.width, c.height);
    for (int i = 0; i < c.height; i++)
        memcpy(part.y + i * part.stride, in.y + (c.y + i) * in.stride + c.x, c.width);
    for (int i = 0; i < c.height / 2; i++)
        split(in.uv + (c.y + 2 * i) * in.stride + c.x, part.u + i * part.half,
              part.v + i * part.half, c.width / 2);
    if (c.width == width && c.height == height) return part;

    I420 out(width, height);
    libyuv::I420Scale(part.y, part.stride, part.u, part.half, part.v, part.half, c.width, c.height,
                      out.y, out.stride, out.u, out.half, out.v, out.half, width, height,
                      libyuv::kFilterBox);
    return out;
}

struct Error {
    jpeg_error_mgr base;
    jmp_buf jump;
};

void onError(j_common_ptr info) {
    char text[JMSG_LENGTH_MAX];
    info->err->format_message(info, text);
    ALOGE("JPEG: %s", text);
    longjmp(reinterpret_cast<Error*>(info->err)->jump, 1);
}

/* repeats the last point up to the width that the coder reads */
void pad(uint8_t* row, int have, int want) {
    if (want > have) memset(row + have, row[have - 1], want - have);
}

/* Without C++ objects, because errors jump out of it.  Either c, for a part
 * of the picture as it is, or small. */
size_t encode(const Picture& in, const Rect16& c, const I420* small, int width, int height,
              int quality, const uint8_t* app1, size_t app1Size, uint8_t* out, size_t max,
              uint8_t* rows) {
    jpeg_compress_struct info;
    Error error;
    unsigned char* data = out;
    unsigned long size = max;
    const int lines = small ? 16 : 8;       /* a row of blocks, in brightness */
    const int wide = (width + 15) & ~15;

    info.err = jpeg_std_error(&error.base);
    error.base.error_exit = onError;
    if (setjmp(error.jump)) {
        jpeg_destroy_compress(&info);
        if (data != out) free(data);
        return 0;
    }
    jpeg_create_compress(&info);
    jpeg_mem_dest(&info, &data, &size);
    info.image_width = width;
    info.image_height = height;
    info.input_components = 3;
    info.in_color_space = JCS_YCbCr;
    jpeg_set_defaults(&info);
    jpeg_set_quality(&info, quality, TRUE);
    info.raw_data_in = TRUE;
    info.dct_method = JDCT_IFAST;
    info.comp_info[0].h_samp_factor = 2;
    info.comp_info[0].v_samp_factor = small ? 2 : 1;
    info.comp_info[1].h_samp_factor = info.comp_info[1].v_samp_factor = 1;
    info.comp_info[2].h_samp_factor = info.comp_info[2].v_samp_factor = 1;
    jpeg_start_compress(&info, TRUE);
    if (app1Size) jpeg_write_marker(&info, JPEG_APP0 + 1, app1, app1Size);

    JSAMPROW y[16], u[8], v[8];
    JSAMPARRAY planes[3] = {y, u, v};
    while (info.next_scanline < info.image_height) {
        int top = info.next_scanline;
        for (int i = 0; i < lines; i++) {
            int line = std::min(top + i, height - 1);
            y[i] = rows + i * wide;
            memcpy(y[i], small ? small->y + line * small->stride
                               : in.y + (c.y + line) * in.stride + c.x, width);
            pad(y[i], width, wide);
        }
        for (int i = 0; i < 8; i++) {
            u[i] = rows + lines * wide + i * wide;
            v[i] = u[i] + wide / 2;
            if (small) {
                int line = std::min(top / 2 + i, (height + 1) / 2 - 1);
                memcpy(u[i], small->u + line * small->half, (width + 1) / 2);
                memcpy(v[i], small->v + line * small->half, (width + 1) / 2);
            } else {
                int line = std::min(top + i, height - 1);
                split(in.uv + (c.y + line) * in.stride + c.x, u[i], v[i], width / 2);
            }
            pad(u[i], width / 2, wide / 2);
            pad(v[i], width / 2, wide / 2);
        }
        jpeg_write_raw_data(&info, planes, lines);
    }
    jpeg_finish_compress(&info);
    jpeg_destroy_compress(&info);
    if (data != out) {      /* it did not fit, so the coder took its own memory */
        free(data);
        return 0;
    }
    return size;
}

}  // namespace

bool pictureToYuv(const Picture& in, const Rect16& crop, const android_ycbcr& out, int width,
                  int height) {
    Rect16 c = fit(in, crop, width, height);
    uint8_t* y = static_cast<uint8_t*>(out.y);
    uint8_t* cb = static_cast<uint8_t*>(out.cb);
    uint8_t* cr = static_cast<uint8_t*>(out.cr);

    if (c.width == width && c.height == height && out.chroma_step == 2 && cr == cb + 1) {
        for (int i = 0; i < height; i++)
            memcpy(y + i * out.ystride, in.y + (c.y + i) * in.stride + c.x, width);
        for (int i = 0; i < height / 2; i++)
            memcpy(cb + i * out.cstride, in.uv + (c.y + 2 * i) * in.stride + c.x, width);
        return true;
    }

    I420 s = scaled(in, c, width, height);
    if (out.chroma_step == 1) {
        return !libyuv::I420Copy(s.y, s.stride, s.u, s.half, s.v, s.half, y, out.ystride, cb,
                                 out.cstride, cr, out.cstride, width, height);
    }
    if (cr == cb + 1) {
        return !libyuv::I420ToNV12(s.y, s.stride, s.u, s.half, s.v, s.half, y, out.ystride, cb,
                                   out.cstride, width, height);
    }
    return !libyuv::I420ToNV21(s.y, s.stride, s.u, s.half, s.v, s.half, y, out.ystride, cr,
                               out.cstride, width, height);
}

bool pictureToRgba(const Picture& in, const Rect16& crop, uint8_t* out, int stride, int width,
                   int height) {
    I420 s = scaled(in, fit(in, crop, width, height), width, height);
    return !libyuv::I420ToABGR(s.y, s.stride, s.u, s.half, s.v, s.half, out, stride, width, height);
}

size_t pictureToJpeg(const Picture& in, const Rect16& crop, int width, int height, int quality,
                     const uint8_t* app1, size_t app1Size, uint8_t* out, size_t max) {
    Rect16 c = fit(in, crop, width, height);
    std::vector<uint8_t> rows((size_t)((width + 15) & ~15) * 24);

    if (c.width == width && c.height == height)
        return encode(in, c, nullptr, width, height, quality, app1, app1Size, out, max,
                      rows.data());
    I420 s = scaled(in, c, width, height);
    return encode(in, c, &s, width, height, quality, app1, app1Size, out, max, rows.data());
}
