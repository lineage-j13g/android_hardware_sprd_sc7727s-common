/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Message.h"

#include <string.h>

namespace gps {

namespace {

/* stands before each piece but the plain bytes */
enum Type : uint32_t {
    kInteger = 0x5245ff02,          /* 64 bits */
    kInteger32 = 0x5245ff03,
    kPointer = 0x5245ff06,
    kDouble = 0x5245ff07,
    kFloat = 0x5245ff08,
    kText = 0x5245ff09,             /* its size with the closing zero, then the text */
};

constexpr size_t kMost = 1024 * 1024;

size_t padded(size_t size) {
    return (size + 7) & ~size_t(7);
}

}  // namespace

Outgoing::Outgoing(For whom, int32_t number) {
    const uint32_t length = 0;
    const int32_t to = whom;

    put(&length, sizeof(length));
    typed(kInteger32, &to, sizeof(to));
    typed(kInteger32, &number, sizeof(number));
}

void Outgoing::put(const void* data, size_t size) {
    const uint8_t* from = static_cast<const uint8_t*>(data);

    if (size) mData.insert(mData.end(), from, from + size);
    mData.resize(padded(mData.size()));
}

void Outgoing::typed(uint32_t type, const void* data, size_t size) {
    put(&type, sizeof(type));
    put(data, size);
}

Outgoing& Outgoing::integer(int64_t value) {
    typed(kInteger, &value, sizeof(value));
    return *this;
}

Outgoing& Outgoing::real(double value) {
    typed(kDouble, &value, sizeof(value));
    return *this;
}

Outgoing& Outgoing::real(float value) {
    typed(kFloat, &value, sizeof(value));
    return *this;
}

Outgoing& Outgoing::pointer(uint32_t value) {
    typed(kPointer, &value, sizeof(value));
    return *this;
}

Outgoing& Outgoing::text(const char* value) {
    const uint32_t size = value ? strlen(value) + 1 : 0;

    typed(kText, &size, sizeof(size));
    put(value, size);
    return *this;
}

Outgoing& Outgoing::bytes(const void* data, uint32_t size) {
    if (!data) size = 0;
    put(&size, sizeof(size));
    put(data, size);
    return *this;
}

const std::vector<uint8_t>& Outgoing::finish() {
    const uint32_t length = mData.size();

    memcpy(mData.data(), &length, sizeof(length));
    return mData;
}

size_t Incoming::length(const uint8_t* head) {
    uint32_t length;

    memcpy(&length, head, sizeof(length));
    return length > kHead && length <= kMost && length == padded(length) ? length : 0;
}

Incoming::Incoming(const uint8_t* data, size_t size) : mData(data), mSize(size) {
    take(sizeof(uint32_t));
    const uint8_t* whom = typed(kInteger32, sizeof(mWhom));
    if (whom) memcpy(&mWhom, whom, sizeof(mWhom));
    const uint8_t* number = typed(kInteger32, sizeof(mNumber));
    if (number) memcpy(&mNumber, number, sizeof(mNumber));
}

const uint8_t* Incoming::take(size_t size) {
    const uint8_t* at = mData + mAt;

    if (!mOk || size > mSize || padded(size) > mSize - mAt) {
        mOk = false;
        return nullptr;
    }
    mAt += padded(size);
    return at;
}

const uint8_t* Incoming::typed(uint32_t type, size_t size) {
    const uint8_t* at = take(sizeof(type));

    if (at && memcmp(at, &type, sizeof(type))) mOk = false;
    return take(size);
}

int64_t Incoming::integer() {
    int64_t value = 0;
    const uint8_t* at = typed(kInteger, sizeof(value));

    if (at) memcpy(&value, at, sizeof(value));
    return value;
}

uint32_t Incoming::pointer() {
    uint32_t value = 0;
    const uint8_t* at = typed(kPointer, sizeof(value));

    if (at) memcpy(&value, at, sizeof(value));
    return value;
}

const uint8_t* Incoming::bytes(uint32_t size) {
    uint32_t there = 0;
    const uint8_t* at = take(sizeof(there));

    if (at) memcpy(&there, at, sizeof(there));
    if (there != size) mOk = false;
    return size ? take(size) : nullptr;
}

}  // namespace gps
