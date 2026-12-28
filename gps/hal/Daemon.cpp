/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Daemon.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <vector>

#include <log/log.h>

namespace gps {

namespace {

constexpr int kWriteTimeoutMs = 2000;

bool makePipe(const std::string& name) {
    if (mkfifo(name.c_str(), 0660) && errno != EEXIST) {
        ALOGE("%s: %s", name.c_str(), strerror(errno));
        return false;
    }
    chmod(name.c_str(), 0660);      /* gpsd runs as another user of the same group */
    return true;
}

}  // namespace

Daemon::Daemon(const char* folder)
    : mToDaemon(std::string(folder) + ".gps.interface.pipe.to_gpsd"),
      mToClient(std::string(folder) + ".gps.interface.pipe.to_jni") {
    signal(SIGPIPE, SIG_IGN);       /* gpsd may go away at any time */
}

bool Daemon::open() {
    if (!makePipe(mToDaemon) || !makePipe(mToClient)) return false;

    /* both sides open to_gpsd first, and wait here for each other */
    int to = TEMP_FAILURE_RETRY(::open(mToDaemon.c_str(), O_WRONLY | O_CLOEXEC));
    if (to < 0) {
        ALOGE("open %s: %s", mToDaemon.c_str(), strerror(errno));
        return false;
    }
    int from = TEMP_FAILURE_RETRY(::open(mToClient.c_str(), O_RDONLY | O_CLOEXEC));
    if (from < 0) {
        ALOGE("open %s: %s", mToClient.c_str(), strerror(errno));
        ::close(to);
        return false;
    }
    fcntl(to, F_SETFL, O_NONBLOCK);

    std::lock_guard<std::mutex> lock(mLock);
    mWrite = to;
    mRead = from;
    return true;
}

void Daemon::close() {
    std::lock_guard<std::mutex> lock(mLock);

    if (mWrite >= 0) ::close(mWrite);
    if (mRead >= 0) ::close(mRead);
    mWrite = mRead = -1;
}

bool Daemon::connected() {
    std::lock_guard<std::mutex> lock(mLock);

    return mWrite >= 0;
}

bool Daemon::readAll(uint8_t* data, size_t size) {
    while (size) {
        ssize_t n = TEMP_FAILURE_RETRY(read(mRead, data, size));
        if (n <= 0) return false;
        data += n;
        size -= n;
    }
    return true;
}

void Daemon::serve(Listener* listener) {
    std::vector<uint8_t> data;

    if (!open()) return;
    ALOGI("gpsd is there");
    listener->onConnected();
    for (;;) {
        data.resize(Incoming::kHead);
        if (!readAll(data.data(), data.size())) break;
        const size_t length = Incoming::length(data.data());
        if (!length) {
            ALOGE("gpsd sends nonsense");
            break;
        }
        data.resize(length);
        if (!readAll(&data[Incoming::kHead], length - Incoming::kHead)) break;
        Incoming message(data.data(), length);
        listener->onMessage(message);
    }
    ALOGW("gpsd is gone");
    close();
    listener->onDisconnected();
}

void Daemon::run(Listener* listener) {
    for (;;) {
        serve(listener);
        sleep(1);
    }
}

bool Daemon::send(Outgoing&& message) {
    const std::vector<uint8_t>& data = message.finish();
    std::lock_guard<std::mutex> lock(mLock);
    size_t done = 0;

    if (mWrite < 0) return false;
    while (done < data.size()) {
        ssize_t n = TEMP_FAILURE_RETRY(write(mWrite, &data[done], data.size() - done));
        if (n > 0) {
            done += n;
            continue;
        }
        pollfd p = {mWrite, POLLOUT, 0};
        if (errno == EAGAIN && TEMP_FAILURE_RETRY(poll(&p, 1, kWriteTimeoutMs)) > 0 &&
            !(p.revents & POLLERR))
            continue;
        ALOGE("gpsd does not listen: %s", strerror(errno));
        /* after half a message gpsd could not follow any more; start anew */
        ::close(mWrite);
        mWrite = -1;
        return false;
    }
    return true;
}

}  // namespace gps
