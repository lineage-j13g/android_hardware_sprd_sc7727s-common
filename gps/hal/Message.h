/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SC8830_GPS_MESSAGE_H_
#define SC8830_GPS_MESSAGE_H_

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace gps {

/*
 * Messages between gpsd and its clients; docs/gps-daemon.md describes them.
 * All pieces take up a multiple of 8 bytes.  Three open each message: its
 * length, for whom it is, and its number.
 */
enum For : int32_t {
    kDaemon = 0,
    kClient = 1,
    kDaemonExtra = 2,
    kClientExtra = 3,
};

class Outgoing {
  public:
    Outgoing(For whom, int32_t number);
    Outgoing& integer(int64_t value);
    Outgoing& real(double value);
    Outgoing& real(float value);
    Outgoing& pointer(uint32_t value);
    Outgoing& text(const char* value);              /* may be null */
    Outgoing& bytes(const void* data, uint32_t size);
    const std::vector<uint8_t>& finish();

  private:
    void put(const void* data, size_t size);
    void typed(uint32_t type, const void* data, size_t size);

    std::vector<uint8_t> mData;
};

class Incoming {
  public:
    static constexpr size_t kHead = 8;              /* enough to know the length */
    /* the length of the message that starts with these bytes, 0 if there is none */
    static size_t length(const uint8_t* head);

    Incoming(const uint8_t* data, size_t size);
    int32_t whom() const { return mWhom; }
    int32_t number() const { return mNumber; }

    int64_t integer();
    uint32_t pointer();
    /* exactly this many; null if there are not */
    const uint8_t* bytes(uint32_t size);
    /* everything was there, and nothing more */
    bool complete() const { return mOk && mAt == mSize; }

  private:
    const uint8_t* take(size_t size);
    const uint8_t* typed(uint32_t type, size_t size);

    const uint8_t* mData;
    size_t mSize;
    size_t mAt = 0;
    bool mOk = true;
    int32_t mWhom = -1, mNumber = -1;
};

}  // namespace gps

#endif
