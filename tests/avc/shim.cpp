/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* The decoder for a PC, with C functions so that Python can be its chip */

#include <stdlib.h>
#include <string.h>

#include "../../omx/avc/Decoder.h"
#include "../../omx/avc/Encoder.h"

using namespace sprd;

struct Calls {
    int (*take)(unsigned int level);
    void (*give)();
    void (*reset)();
    uint32_t (*read)(uint32_t reg);
    void (*write)(uint32_t reg, uint32_t value);
    int (*wait)();
    uint8_t* memory;            /* what the chip sees at "base" */
    uint32_t base, size;
};

struct ShimPort : VspPort {
    Calls c;
    explicit ShimPort(const Calls& calls) : c(calls) {}
    bool take(unsigned int level) override { return c.take(level); }
    void give() override { c.give(); }
    void reset() override { c.reset(); }
    uint32_t read(uint32_t reg) override { return c.read(reg); }
    void write(uint32_t reg, uint32_t value) override { c.write(reg, value); }
    void settle() override {}
    int wait() override { return c.wait(); }
    void sleep(unsigned int) override {}
};

struct ShimMemory : Memory {
    uint8_t* at;
    uint32_t where;
    uint8_t* data() const override { return at; }
    uint32_t address() const override { return where; }
    void begin(bool) const override {}
    void end(bool) const override {}
};

struct Shim : Allocator {
    ShimPort port;
    uint32_t used = 0, allocated = 0;
    Decoder decoder;
    explicit Shim(const Calls& calls)
        : port(calls), decoder(&port, this, 8160) {}

    std::unique_ptr<Memory> allocate(size_t size, bool) override {
        std::unique_ptr<ShimMemory> m(new ShimMemory());
        size = (size + 4095) & ~4095;
        if (used + size > port.c.size) return nullptr;
        m->at = port.c.memory + used;
        m->where = port.c.base + used;
        used += size;
        allocated++;
        return std::unique_ptr<Memory>(m.release());
    }
};

struct ShimPicture {
    uint32_t address, number, damaged;
    uint32_t width, height, cropLeft, cropTop, cropWidth, cropHeight;
    uint64_t time;
};

extern "C" {

Shim* shimOpen(const Calls* calls) { return new Shim(*calls); }
void shimClose(Shim* s) { delete s; }
/* a copy of exactly this size, so that tools find reads behind the end */
int shimDecode(Shim* s, const uint8_t* unit, size_t size, uint64_t time) {
    uint8_t* copy = static_cast<uint8_t*>(malloc(size ? size : 1));
    memcpy(copy, unit, size);
    int result = s->decoder.decode(copy, size, time);
    free(copy);
    return result;
}
void shimDrain(Shim* s) { s->decoder.drain(); }
void shimRest(Shim* s) { s->decoder.rest(); }
void shimForget(Shim* s) { s->decoder.forget(); }
uint32_t shimAllocated(Shim* s) { return s->allocated; }
int shimNext(Shim* s, ShimPicture* p) {
    Decoder::Shown shown;
    if (!s->decoder.next(&shown)) return 0;
    *p = {shown.frame->pixels->address(), shown.number, shown.damaged,
          shown.sps->mbWidth * 16, shown.sps->mbHeight * 16, shown.sps->cropLeft,
          shown.sps->cropTop, shown.sps->cropWidth, shown.sps->cropHeight, shown.time};
    return 1;
}

}  /* extern "C" */

/* ---- encoder ---- */

struct EncShim : Shim {
    Encoder encoder;
    EncShim(const Calls& calls, const uint8_t* program, size_t size)
        : Shim(calls), encoder(&port, this, std::vector<uint8_t>(program, program + size)) {}
};

extern "C" {

EncShim* encOpen(const Calls* calls, const uint8_t* program, size_t size) {
    return new EncShim(*calls, program, size);
}
void encClose(EncShim* s) { delete s; }
int encStart(EncShim* s, uint32_t w, uint32_t h, uint32_t bitrate, uint32_t rate, int level) {
    return s->encoder.start(w, h, bitrate, rate, level);
}
int encPicture(EncShim* s, uint32_t luma, uint32_t chroma, uint32_t stride, int key, int qp) {
    return s->encoder.encode({luma, chroma, stride}, key, qp);
}
size_t encData(EncShim* s, int headers, const uint8_t** data) {
    if (!headers) {
        *data = s->encoder.data();
        return s->encoder.size();
    }
    *data = s->encoder.headers().data();
    return s->encoder.headers().size();
}
RateControl* rateOpen(uint32_t bitrate, uint32_t rate, uint32_t mbs) {
    RateControl* r = new RateControl();
    r->start(bitrate, rate, mbs);
    return r;
}
int rateChoose(RateControl* r, int key, uint64_t time) { return r->choose(key, time); }
void rateDone(RateControl* r, size_t bits) { r->done(bits); }
void rateSet(RateControl* r, uint32_t bitrate) { r->setBitrate(bitrate); }
void rateClose(RateControl* r) { delete r; }

}  /* extern "C" */
