/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * What browsers do with the pictures of their own video decoders: Y, U and V
 * become three textures of one byte per pixel, written by one context and
 * drawn by another.  This tries the ways to make, write and share them, and
 * looks at every pixel.
 */

#include "planes.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <stdio.h>
#include <string.h>

#include <vector>

namespace {

enum Make { IMAGE, STORAGE };
enum Write { UPLOAD, DRAW, COPY };
enum Share { SAME, GROUP, EGLIMAGE };

const char* const kMakes[] = {"TexImage", "TexStorage"};
const char* const kWrites[] = {"uploaded", "drawn", "copied"};
const char* const kShares[] = {"one context", "shared context", "EGLImage"};

const struct {
    const char* name;
    GLenum format, sized;
    int bytes;
    bool target;
} kFormats[] = {
    {"LUMINANCE", GL_LUMINANCE, GL_LUMINANCE8_EXT, 1, false},
    {"RED", GL_RED_EXT, GL_R8_EXT, 1, true},
    {"RG", GL_RG_EXT, GL_RG8_EXT, 2, true},
};

/* the last one is an upright video, scaled down */
const int kSizes[][2] = {{320, 180}, {640, 360}, {203, 360}, {406, 720}};

const char* const kVertex =
        "attribute vec2 p; varying vec2 t;\n"
        "void main() { t = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
const char* const kFragment =
        "precision highp float; varying vec2 t; uniform sampler2D s;\n"
        "void main() { gl_FragColor = texture2D(s, t); }\n";
const float kCorners[] = {-1, -1, 1, -1, -1, 1, 1, 1};

EGLDisplay display;

uint8_t wanted(int plane, int x, int y, int part) {
    return x * 3 + y * 7 + (x / 16) * 11 + (y / 16) * 29 + plane * 85 + part * 40;
}

GLuint program() {
    GLuint p = glCreateProgram();
    for (GLenum type : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        GLuint shader = glCreateShader(type);
        const char* text = type == GL_VERTEX_SHADER ? kVertex : kFragment;
        glShaderSource(shader, 1, &text, nullptr);
        glCompileShader(shader);
        glAttachShader(p, shader);
    }
    glBindAttribLocation(p, 0, "p");
    glLinkProgram(p);
    return p;
}

GLuint newTexture() {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

void draw(int w, int h) {
    glViewport(0, 0, w, h);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kCorners);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

/* a frame buffer around a texture */
struct Target {
    explicit Target(GLuint texture) {
        glGenFramebuffers(1, &name);
        glBindFramebuffer(GL_FRAMEBUFFER, name);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        good = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    ~Target() {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &name);
    }
    GLuint name;
    bool good;
};

struct Context {
    EGLContext context;
    EGLSurface surface;
    GLuint shader = 0;

    bool use() {
        if (!eglMakeCurrent(display, surface, surface, context)) return false;
        if (!shader) shader = program();
        glUseProgram(shader);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        return true;
    }
};

bool open(Context* c, EGLContext share) {
    const EGLint want[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE,
                           EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;

    if (!eglChooseConfig(display, want, &config, 1, &count) || !count) return false;
    c->context = eglCreateContext(display, config, share, version);
    c->surface = eglCreatePbufferSurface(display, config, size);
    return c->context != EGL_NO_CONTEXT && c->surface != EGL_NO_SURFACE;
}

/* -1: cannot be done here, or the number of wrong pixels of all three planes */
int once(Context* writer, Context* reader, int format, int w, int h, Make make, Write write,
         Share share, int round, int* first) {
    static auto storage = reinterpret_cast<PFNGLTEXSTORAGE2DEXTPROC>(
            eglGetProcAddress("glTexStorage2DEXT"));
    static auto createImage = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
            eglGetProcAddress("eglCreateImageKHR"));
    static auto destroyImage = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
            eglGetProcAddress("eglDestroyImageKHR"));
    static auto useImage = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
            eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    const auto& f = kFormats[format];
    GLuint textures[3], siblings[3];
    EGLImageKHR images[3] = {};
    bool possible = true;
    int wrong = 0;

    writer->use();
    while (glGetError() != GL_NO_ERROR) {}
    for (int i = 0; i < 3; i++) {
        siblings[i] = textures[i] = newTexture();
        if (make == STORAGE)
            storage(GL_TEXTURE_2D, 1, f.sized, w, h);
        else
            glTexImage2D(GL_TEXTURE_2D, 0, f.format, w, h, 0, f.format, GL_UNSIGNED_BYTE, nullptr);
    }
    possible = glGetError() == GL_NO_ERROR;
    if (share == EGLIMAGE && possible) {
        for (int i = 0; i < 3; i++) {
            const EGLint keep[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
            images[i] = createImage(display, writer->context, EGL_GL_TEXTURE_2D_KHR,
                                    (EGLClientBuffer)(uintptr_t)textures[i], keep);
            possible &= images[i] != EGL_NO_IMAGE_KHR;
        }
        glFlush();
        reader->use();
        for (int i = 0; i < 3 && possible; i++) {
            siblings[i] = newTexture();
            useImage(GL_TEXTURE_2D, images[i]);
        }
        possible &= glGetError() == GL_NO_ERROR;
        writer->use();
    }
    /* the second time over the same textures, as for the next picture */
    for (int again = 0; again < 2 && possible; again++) {
        for (int i = 0; i < 3; i++) {
            const int plane = i + again + round;
            std::vector<uint8_t> data(w * h * (write == UPLOAD ? f.bytes : 4));
            const int step = write == UPLOAD ? f.bytes : 4;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                    for (int part = 0; part < step; part++)
                        data[(y * w + x) * step + part] = wanted(plane, x, y, part);
            if (write == UPLOAD) {
                glBindTexture(GL_TEXTURE_2D, textures[i]);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, f.format, GL_UNSIGNED_BYTE,
                                data.data());
                continue;
            }
            GLuint source = newTexture();
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         data.data());
            if (write == DRAW) {
                Target target(textures[i]);
                possible &= target.good;
                if (target.good) draw(w, h);
            } else {
                Target target(source);
                glBindTexture(GL_TEXTURE_2D, textures[i]);
                glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
            }
            glDeleteTextures(1, &source);
        }
        glFlush();
        possible &= glGetError() == GL_NO_ERROR;
        if (share != SAME) reader->use();
        GLuint seen = newTexture();
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        for (int i = 0; i < 3 && possible; i++) {
            const int plane = i + again + round;
            std::vector<uint8_t> data(w * h * 4);
            Target target(seen);
            glBindTexture(GL_TEXTURE_2D, siblings[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            draw(w, h);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, data.data());
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const uint8_t* p = &data[(y * w + x) * 4];
                    bool good = p[0] == wanted(plane, x, y, 0) &&
                                (f.bytes < 2 || p[1] == wanted(plane, x, y, 1));
                    if (good) continue;
                    if (!wrong++) {
                        first[0] = i; first[1] = x; first[2] = y;
                        first[3] = p[0]; first[4] = wanted(plane, x, y, 0);
                    }
                }
        }
        glDeleteTextures(1, &seen);
        writer->use();
    }
    for (EGLImageKHR image : images)
        if (image) destroyImage(display, image);
    if (share == EGLIMAGE) {
        reader->use();
        glDeleteTextures(3, siblings);
        writer->use();
    }
    glDeleteTextures(3, textures);
    return possible ? wrong : -1;
}

}  // namespace

int testPlanes() {
    Context writer, group, other;
    int bad = 0;

    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(display, nullptr, nullptr) || !open(&writer, EGL_NO_CONTEXT) ||
        !open(&group, writer.context) || !open(&other, EGL_NO_CONTEXT) || !writer.use()) {
        printf("FAIL start EGL\n");
        return 1;
    }
    const char* has = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    printf("%s\nEXT_texture_rg %s\n", glGetString(GL_RENDERER),
           strstr(has, "GL_EXT_texture_rg") ? "yes" : "no");
    for (int format = 0; format < 3; format++)
        for (Make make : {IMAGE, STORAGE})
            for (Write write : {UPLOAD, DRAW, COPY})
                for (Share share : {SAME, GROUP, EGLIMAGE}) {
                    if (write != UPLOAD && !kFormats[format].target) continue;
                    int wrong = 0, first[5] = {}, round = 0;
                    const int* where = nullptr;
                    for (const auto& s : kSizes) {
                        int n = once(&writer, share == EGLIMAGE ? &other : &group, format, s[0],
                                     s[1], make, write, share, round++, first);
                        if (n < 0) wrong = -1;
                        if (n <= 0) continue;
                        wrong = n;
                        where = s;
                        break;
                    }
                    printf("%s %s, %s, %s, %s", wrong < 0 ? "----" : wrong ? "FAIL" : "PASS",
                           kFormats[format].name, kMakes[make], kWrites[write], kShares[share]);
                    if (wrong > 0)
                        printf(": %d pixels of %dx%d, first in %d at %d,%d: %d instead of %d",
                               wrong, where[0], where[1], first[0], first[1], first[2], first[3],
                               first[4]);
                    printf("\n");
                    bad += wrong > 0;
                }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    return bad;
}
