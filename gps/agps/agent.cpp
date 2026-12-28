/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Lets gpsd talk to the modem about positions ("control plane" A-GPS, and
 * positions that the network asks for).  gpsd was linked against Spreadtrum's
 * libsprd_agps_agent.so, so this has the same name and interface.
 *
 * The modem speaks AT commands on a terminal of its own.  Where there is no
 * modem, init() fails, and gpsd goes on without.
 */

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <log/log.h>

extern "C" {

/* what gpsd gives; the results only say whether it could do it */
struct AgpsCallbacks {
    uint32_t size;
    int (*downlink)(int type, int rrcState, int priority, const uint8_t* data, int size);
    int (*sessionEnds)();
    int (*rrcState)(int state);
    int (*locateRequest)();
    int (*reset)(int16_t type);
    int (*notify)(int handle, int type, int notifyType, int requestorSize, int requestorCoding,
                  const uint8_t* requestor, int clientSize, int clientCoding,
                  const uint8_t* client);
};

/* what gpsd gets */
struct AgpsInterface {
    uint32_t size;
    int (*init)(const AgpsCallbacks* callbacks);
    int (*unused)();
    void (*uplink)(int rrcState, int priority, int type, const uint8_t* data, int size);
    void (*respond)(unsigned long response, int wanted, unsigned long handle);
};

}  // extern "C"

namespace {

constexpr char kModem[] = "/dev/stty_w21";
constexpr int kAnswerMs = 5000;
constexpr size_t kLongestLine = 32 * 1024;

/* ---- the terminal ---- */

class Modem {
  public:
    using Handler = void (*)(const std::string& line);

    bool open(const char* name, Handler handler);
    bool command(const std::string& text);

  private:
    void readLines();
    void onLine(const std::string& line);

    int mFd = -1;
    Handler mHandler = nullptr;
    std::mutex mCommand;                /* one at a time */
    std::mutex mLock;                   /* mState */
    std::condition_variable mAnswered;
    enum { kIdle, kWaiting, kGood, kBad } mState = kIdle;
};

bool Modem::open(const char* name, Handler handler) {
    int fd = TEMP_FAILURE_RETRY(::open(name, O_RDWR | O_CLOEXEC | O_NOCTTY));

    if (fd < 0) {
        ALOGI("no modem for A-GPS (%s: %s)", name, strerror(errno));
        return false;
    }
    termios t;
    if (!tcgetattr(fd, &t)) {
        cfmakeraw(&t);
        tcsetattr(fd, TCSANOW, &t);
    }
    mFd = fd;
    mHandler = handler;
    std::thread(&Modem::readLines, this).detach();
    return true;
}

void Modem::readLines() {
    std::string line;
    char data[1024];

    for (;;) {
        ssize_t n = TEMP_FAILURE_RETRY(read(mFd, data, sizeof(data)));
        if (n <= 0) break;
        for (ssize_t i = 0; i < n; i++) {
            if (data[i] != '\r' && data[i] != '\n') {
                line += data[i];
                if (line.size() > kLongestLine) line.clear();
                continue;
            }
            if (!line.empty()) onLine(line);
            line.clear();
        }
    }
    ALOGE("the modem is gone");
}

bool startsWith(const std::string& line, const char* with) {
    return !line.compare(0, strlen(with), with);
}

void Modem::onLine(const std::string& line) {
    static const char* const kErrors[] = {
        "ERROR", "+CMS ERROR:", "+CME ERROR:", "NO CARRIER", "NO ANSWER", "NO DIALTONE",
    };
    bool good = startsWith(line, "OK") || startsWith(line, "CONNECT"), bad = false;

    for (const char* e : kErrors) bad |= startsWith(line, e);
    if (!good && !bad) {
        mHandler(line);
        return;
    }
    std::lock_guard<std::mutex> lock(mLock);
    if (mState != kWaiting) return;
    mState = good ? kGood : kBad;
    mAnswered.notify_one();
}

bool Modem::command(const std::string& text) {
    std::lock_guard<std::mutex> one(mCommand);
    const std::string all = text + "\r";
    size_t done = 0;

    if (mFd < 0) return false;
    {
        std::lock_guard<std::mutex> lock(mLock);
        mState = kWaiting;
    }
    while (done < all.size()) {
        ssize_t n = TEMP_FAILURE_RETRY(write(mFd, &all[done], all.size() - done));
        if (n > 0) {
            done += n;
            continue;
        }
        pollfd p = {mFd, POLLOUT, 0};
        if (n < 0 && errno == EAGAIN && TEMP_FAILURE_RETRY(poll(&p, 1, kAnswerMs)) > 0) continue;
        ALOGE("write to the modem: %s", strerror(errno));
        return false;
    }
    std::unique_lock<std::mutex> lock(mLock);
    mAnswered.wait_for(lock, std::chrono::milliseconds(kAnswerMs),
                       [this] { return mState != kWaiting; });
    const bool good = mState == kGood;
    if (!good) ALOGW("the modem %s", mState == kBad ? "refuses" : "does not answer");
    mState = kIdle;
    return good;
}

/* ---- the values behind "+NAME:" ---- */

class Values {
  public:
    explicit Values(const std::string& line) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) mOk = false;
        else mRest = line.substr(colon + 1);
    }
    int number() {
        const std::string t = next();
        char* end;
        long value = strtol(t.c_str(), &end, 10);
        if (end == t.c_str()) mOk = false;
        return value;
    }
    std::vector<uint8_t> hex() {
        const std::string t = next();
        std::vector<uint8_t> data;
        for (size_t i = 0; i + 1 < t.size(); i += 2)
            data.push_back(digit(t[i]) << 4 | digit(t[i + 1]));
        return data;
    }
    bool ok() const { return mOk; }

  private:
    static uint8_t digit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        return isxdigit(c) ? tolower(c) - 'a' + 10 : 0;
    }
    std::string next() {
        size_t from = mRest.find_first_not_of(" \t");
        std::string value;

        if (from == std::string::npos) {
            mOk = false;
            return value;
        }
        size_t end = from;
        if (mRest[from] == '"') {
            end = mRest.find('"', ++from);
            value = mRest.substr(from, end == std::string::npos ? end : end - from);
            if (end != std::string::npos) end = mRest.find(',', end);
        } else {
            end = mRest.find(',', from);
            value = mRest.substr(from, end == std::string::npos ? end : end - from);
        }
        mRest = end == std::string::npos ? "" : mRest.substr(end + 1);
        return value;
    }

    std::string mRest;
    bool mOk = true;
};

/* ---- what the modem tells by itself ---- */

Modem* modem() {
    static Modem* it = new Modem();

    return it;
}

AgpsCallbacks gCalls = {};

/* gpsd wants a pointer even if there is nothing */
const uint8_t* pointer(const std::vector<uint8_t>& data) {
    static const uint8_t kNothing = 0;

    return data.empty() ? &kNothing : data.data();
}

void onUnasked(const std::string& line) {
    Values v(line);

    if (startsWith(line, "+SPAGPSDL:")) {
        const int type = v.number(), state = v.number(), priority = v.number();
        const int size = v.number();
        const std::vector<uint8_t> data = v.hex();
        if (v.ok() && size >= 0 && static_cast<size_t>(size) <= data.size() && gCalls.downlink)
            gCalls.downlink(type, state, priority, pointer(data), size);
    } else if (startsWith(line, "+SPAGPSEND")) {
        if (gCalls.sessionEnds) gCalls.sessionEnds();
    } else if (startsWith(line, "+SPAGPSSTATE:")) {
        const int state = v.number();
        if (v.ok() && gCalls.rrcState) gCalls.rrcState(state);
    } else if (startsWith(line, "+SPAGPSNILR")) {
        if (gCalls.locateRequest) gCalls.locateRequest();
    } else if (startsWith(line, "+SPAGPSMTLR:")) {
        const int handle = v.number(), type = v.number(), notifyType = v.number();
        const int clientSize = v.number(), clientCoding = v.number();
        const std::vector<uint8_t> client = v.hex();
        const int size = v.number(), coding = v.number();
        const std::vector<uint8_t> requestor = v.hex();
        if (v.ok() && gCalls.notify)
            gCalls.notify(handle, type, notifyType, size, coding, pointer(requestor), clientSize,
                          clientCoding, pointer(client));
    } else if (startsWith(line, "+SPAGPSRESET:")) {
        const int type = v.number();
        if (v.ok() && gCalls.reset) gCalls.reset(type);
    }
}

/* ---- the interface ---- */

int init(const AgpsCallbacks* callbacks) {
    if (!callbacks || callbacks->size != sizeof(AgpsCallbacks)) return -2;
    gCalls = *callbacks;
    return modem()->open(kModem, onUnasked) ? 0 : -1;
}

void uplink(int rrcState, int priority, int type, const uint8_t* data, int size) {
    std::string text;
    char piece[64];

    snprintf(piece, sizeof(piece), "AT+SPAGPSUL=%d,%d,%d,%d,\"", type, rrcState, priority, size);
    text = piece;
    for (int i = 0; i < size; i++) {
        snprintf(piece, sizeof(piece), "%02x", data[i]);
        text += piece;
    }
    /* the last part of an answer */
    if (type && gCalls.sessionEnds) gCalls.sessionEnds();
    modem()->command(text + "\"");
}

void respond(unsigned long response, int wanted, unsigned long handle) {
    char text[64];

    if (!wanted) return;
    snprintf(text, sizeof(text), "AT+CMTLRA=%lu, %lu", handle, response);
    modem()->command(text);
}

int unused() {
    return 0;
}

const AgpsInterface kInterface = {sizeof(AgpsInterface), init, unused, uplink, respond};

}  // namespace

extern "C" __attribute__((visibility("default"))) const AgpsInterface* get_agps_cp_interface() {
    return &kInterface;
}
