/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Android's side of Broadcom's gpsd.  The daemon finds the position; this
 * passes on what Android wants to know and to tell.  See docs/gps-daemon.md.
 */

#include <errno.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>

#include <hardware/gps.h>
#include <hardware/hardware.h>
#include <log/log.h>

#include "Daemon.h"
#include "Message.h"

namespace {

using gps::Incoming;
using gps::Outgoing;

/* what the client asks for: gps::kDaemon */
enum Request : int32_t {
    kInit = 0,
    kStart = 1,
    kStop = 2,
    kCleanup = 3,
    kInjectTime = 4,
    kInjectLocation = 5,
    kSetMode = 8,
    kInjectXtra = 9,
    kDataOpen = 10,
    kDataClosed = 11,
    kDataFailed = 12,
    kSetServer = 13,
    kNiRespond = 14,
    kSetRefLocation = 15,
    kSetId = 16,
    kNiMessage = 17,
    kNetworkState = 18,
    kNetworkAvailable = 19,
};

/* gps::kClient */
enum Event : int32_t {
    kLocation = 0x100,
    kStatus = 0x101,
    kSatellites = 0x102,
    kNmea = 0x103,
    kCapabilities = 0x104,
    kNeedTime = 0x107,
    kNeedXtra = 0x108,
    kAgpsStatus = 0x109,
    kNiNotify = 0x10a,
    kNeedSetId = 0x10b,
    kNeedRefLocation = 0x10c,
};

/* Samsung's additions: gps::kDaemonExtra */
enum ExtraRequest : int32_t {
    kExtraServer = 25,
    kExtraNiMessage = 26,
    kExtraDelete = 27,
    kExtraNiRespond = 31,
    kExtraMode = 32,
    kExtraRefLocation = 43,
};

/* gps::kClientExtra; others are for Samsung's factory tests */
enum ExtraEvent : int32_t {
    kExtraNeedNetwork = 0x0f,
    kExtraSatellites = 0x10,
    kExtraNeedTime = 0x11,
    kExtraNiMessageCame = 0x12,
    kExtraNiNotify = 0x13,
    kExtraStayAwake = 0x21,
    kExtraMaySleep = 0x22,
    kExtraNeedRefLocation = 0x2a,
};

/* The structures inside the messages are those of gps.h for 32 bits */
static_assert(sizeof(GpsLocation) == 0x38, "GpsLocation");
static_assert(sizeof(GpsStatus) == 8, "GpsStatus");
static_assert(sizeof(GpsSvStatus) == 0x294, "GpsSvStatus");
static_assert(sizeof(GpsNiNotification) == 0x1120, "GpsNiNotification");

struct ServerExtra {
    uint16_t type;
    char host[256];
    int32_t port;
    int32_t secure;
};
static_assert(sizeof(ServerExtra) == 0x10c, "ServerExtra");

struct SatellitesExtra {
    uint8_t unknown[0x2c];
    int16_t count;
    uint8_t more[2];
    struct {
        uint8_t unknown[2];
        uint8_t system;
        uint8_t id;
        uint8_t more[4];
        int16_t strength;       /* 0 or less: not received */
        uint8_t rest[10];
    } satellites[138];
};

constexpr size_t kSatellitesExtraSize = 0xb08;
constexpr int64_t kSatellitesExtraMs = 900;
constexpr size_t kRefLocationExtraSize = 0x2500;

int64_t nowMs() {
    timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000ll + t.tv_nsec / 1000000;
}

class Client : public gps::Daemon::Listener {
  public:
    Client() : mDaemon("/data/system/gps/") {}

    int init(GpsCallbacks* callbacks);
    int start();
    int stop();
    void cleanup();
    int injectTime(GpsUtcTime time, int64_t reference, int uncertainty);
    int injectLocation(double latitude, double longitude, float accuracy);
    void deleteAidingData(GpsAidingData flags);
    int setMode(int32_t mode, int32_t recurrence, uint32_t interval, uint32_t accuracy,
                uint32_t time);

    int injectXtra(const char* data, int size);
    int setServer(AGpsType type, const char* host, int port);
    void niRespond(int id, GpsUserResponseType response);
    void setRefLocation(const AGpsRefLocation* location);
    void niMessage(const uint8_t* data, uint32_t size);
    void networkState(int connected, int type, int roaming, const char* extra);
    bool request(Outgoing&& message) { return mDaemon.send(std::move(message)); }

    GpsXtraCallbacks* xtra = nullptr;
    AGpsCallbacks* agps = nullptr;
    GpsNiCallbacks* ni = nullptr;
    AGpsRilCallbacks* ril = nullptr;

  private:
    void onConnected() override;
    void onDisconnected() override;
    void onMessage(Incoming& message) override;
    void onExtra(Incoming& message);
    void showSatellites(const uint8_t* data);
    void tellStatus(GpsStatusValue status);
    void stayAwake(bool on);
    void sendMode();
    void sendServer();
    void sendNetwork();

    static Outgoing extra(ExtraRequest number, const void* data, uint32_t size);
    static void run(void* self);

    gps::Daemon mDaemon;
    GpsCallbacks* mCallbacks = nullptr;

    /* gpsd forgets it when it starts again */
    std::mutex mLock;
    bool mRunning = false;
    bool mHasMode = false;
    struct {
        int32_t mode, recurrence;
        uint32_t interval, accuracy, time;
    } mMode = {};
    bool mHasServer = false;
    ServerExtra mServer = {};
    bool mHasNetwork = false;
    struct {
        int connected, type, roaming;
        bool hasExtra;
        std::string extra;
    } mNetwork = {};
    bool mAwake = false;

    /* only on the thread of the daemon */
    SatellitesExtra mSatellites = {};
    int64_t mSatellitesTime = 0;

    /* who asked for the cell: 1 the standard, 2 the extra message */
    int mCellWanted = 0;
};

Client& client() {
    static Client* it = new Client();

    return *it;
}

/* ---- to gpsd ---- */

Outgoing Client::extra(ExtraRequest number, const void* data, uint32_t size) {
    Outgoing message(gps::kDaemonExtra, number);

    /* a number to match an answer, and a place for it: not used */
    message.integer(-1).integer(-1).pointer(0).bytes(&size, sizeof(size));
    if (size) message.bytes(data, size);
    return message;
}

void Client::run(void* self) {
    Client* me = static_cast<Client*>(self);

    me->mDaemon.run(me);
}

int Client::init(GpsCallbacks* callbacks) {
    const bool first = !mCallbacks;

    if (!callbacks) return -EINVAL;
    mCallbacks = callbacks;
    if (first) return mCallbacks->create_thread_cb("gpsd", run, this) ? 0 : -1;
    request(Outgoing(gps::kDaemon, kInit));
    return 0;
}

int Client::start() {
    {
        std::lock_guard<std::mutex> lock(mLock);
        mRunning = true;
    }
    tellStatus(GPS_STATUS_ENGINE_ON);
    tellStatus(GPS_STATUS_SESSION_BEGIN);
    request(Outgoing(gps::kDaemon, kStart));
    return 0;
}

int Client::stop() {
    {
        std::lock_guard<std::mutex> lock(mLock);
        mRunning = false;
    }
    tellStatus(GPS_STATUS_SESSION_END);
    tellStatus(GPS_STATUS_ENGINE_OFF);
    request(Outgoing(gps::kDaemon, kStop));
    return 0;
}

void Client::cleanup() {
    request(Outgoing(gps::kDaemon, kCleanup));
}

int Client::injectTime(GpsUtcTime time, int64_t reference, int uncertainty) {
    /* Samsung holds back what is off by two seconds and more */
    if (uncertainty >= 2000) return 0;
    Outgoing message(gps::kDaemon, kInjectTime);
    message.bytes(&time, sizeof(time)).bytes(&reference, sizeof(reference)).integer(uncertainty);
    return request(std::move(message)) ? 0 : -1;
}

int Client::injectLocation(double latitude, double longitude, float accuracy) {
    Outgoing message(gps::kDaemon, kInjectLocation);

    message.real(latitude).real(longitude).real(accuracy);
    return request(std::move(message)) ? 0 : -1;
}

void Client::deleteAidingData(GpsAidingData flags) {
    const uint16_t what = flags;

    request(extra(kExtraDelete, &what, sizeof(what)));
}

int Client::setMode(int32_t mode, int32_t recurrence, uint32_t interval, uint32_t accuracy,
                    uint32_t time) {
    std::lock_guard<std::mutex> lock(mLock);

    /* periodic fixes: gpsd wants a preferred time, and 0 is none */
    mMode = {mode, recurrence, interval, accuracy,
             recurrence == GPS_POSITION_RECURRENCE_PERIODIC ? 1 : time};
    mHasMode = true;
    sendMode();
    return 0;
}

void Client::sendMode() {
    Outgoing message(gps::kDaemon, kSetMode);

    request(extra(kExtraMode, &mMode.mode, sizeof(mMode.mode)));
    message.bytes(&mMode.mode, 4).bytes(&mMode.recurrence, 4).bytes(&mMode.interval, 4)
            .bytes(&mMode.accuracy, 4).bytes(&mMode.time, 4);
    request(std::move(message));
}

int Client::injectXtra(const char* data, int size) {
    Outgoing message(gps::kDaemon, kInjectXtra);

    if (!data || size <= 0) return -EINVAL;
    message.integer(size).bytes(data, size);
    return request(std::move(message)) ? 0 : -1;
}

int Client::setServer(AGpsType type, const char* host, int port) {
    std::lock_guard<std::mutex> lock(mLock);

    mServer = {};
    mServer.type = type;
    if (host) strlcpy(mServer.host, host, sizeof(mServer.host));
    mServer.port = port;
    mHasServer = true;
    sendServer();
    return 0;
}

void Client::sendServer() {
    Outgoing message(gps::kDaemon, kSetServer);

    request(extra(kExtraServer, &mServer, sizeof(mServer)));
    message.bytes(&mServer.type, sizeof(mServer.type)).text(mServer.host).integer(mServer.port);
    request(std::move(message));
}

void Client::niRespond(int id, GpsUserResponseType response) {
    const int32_t value = response;
    Outgoing message(gps::kDaemon, kNiRespond);

    message.integer(id).integer(response);
    request(std::move(message));
    request(extra(kExtraNiRespond, &value, sizeof(value)));
}

void Client::niMessage(const uint8_t* data, uint32_t size) {
    Outgoing message(gps::kDaemon, kNiMessage);

    if (!data || !size) return;
    request(extra(kExtraNiMessage, data, size));
    message.bytes(&size, sizeof(size)).bytes(data, size);
    request(std::move(message));
}

void Client::networkState(int connected, int type, int roaming, const char* extra) {
    std::lock_guard<std::mutex> lock(mLock);

    mNetwork = {connected, type, roaming, extra != nullptr, extra ? extra : ""};
    mHasNetwork = true;
    sendNetwork();
}

void Client::sendNetwork() {
    Outgoing message(gps::kDaemon, kNetworkState);

    message.integer(mNetwork.connected).integer(mNetwork.type).integer(mNetwork.roaming)
            .text(mNetwork.hasExtra ? mNetwork.extra.c_str() : nullptr);
    request(std::move(message));
}

/* Only a phone with a modem ever gets here */
void Client::setRefLocation(const AGpsRefLocation* location) {
    std::unique_lock<std::mutex> lock(mLock);
    const int wanted = mCellWanted;
    const AGpsRefLocationCellID& cell = location->u.cellID;

    mCellWanted = 0;
    lock.unlock();

    if (wanted & 1) {
        struct {
            uint16_t type, unused, cellType, mcc, mnc, lac;
            uint32_t cid;
        } data = {location->type, 0, cell.type, cell.mcc, cell.mnc, cell.lac, cell.cid};
        const int32_t size = sizeof(data);
        Outgoing message(gps::kDaemon, kSetRefLocation);

        message.bytes(&data, sizeof(data)).bytes(&size, sizeof(size));
        request(std::move(message));
    }
    if (wanted & 2) {
        std::unique_ptr<uint8_t[]> data(new uint8_t[kRefLocationExtraSize]());
        auto put16 = [&](size_t at, uint16_t v) { memcpy(&data[at], &v, sizeof(v)); };
        auto put32 = [&](size_t at, uint32_t v) { memcpy(&data[at], &v, sizeof(v)); };
        bool known = true;

        put32(0x24fc, 1);
        switch (location->type) {
            case AGPS_REF_LOCATION_TYPE_GSM_CELLID:
                put32(0, 1);
                put16(8, cell.mcc);
                put16(10, cell.mnc);
                put16(12, cell.lac);
                put16(14, cell.cid);
                break;
            case AGPS_REF_LOCATION_TYPE_UMTS_CELLID:
                put32(0, 2);
                put32(4, 0x20);
                put16(8, cell.mcc);
                put16(10, cell.mnc);
                put32(12, cell.cid);
                put16(0x24f8, cell.lac);
                break;
            case AGPS_REF_LOCATION_TYPE_LTE_CELLID:
                put32(0, 6);
                put32(8, 1);
                put16(12, cell.mcc);
                put16(14, cell.mnc);
                put32(16, cell.cid);
                put16(20, cell.pcid);
                put16(22, cell.tac);
                break;
            default:
                known = false;
        }
        if (known) request(extra(kExtraRefLocation, data.get(), kRefLocationExtraSize));
        request(extra(kExtraRefLocation, nullptr, 0));      /* the end of the list */
    }
}

/* ---- from gpsd ---- */

void Client::onConnected() {
    std::lock_guard<std::mutex> lock(mLock);

    request(Outgoing(gps::kDaemon, kInit));
    if (mHasServer) sendServer();
    if (mHasMode) sendMode();
    if (mRunning) request(Outgoing(gps::kDaemon, kStart));
}

void Client::onDisconnected() {
    stayAwake(false);
}

void Client::tellStatus(GpsStatusValue status) {
    GpsStatus s = {sizeof(GpsStatus), status};

    if (mCallbacks && mCallbacks->status_cb) mCallbacks->status_cb(&s);
}

void Client::stayAwake(bool on) {
    if (on == mAwake) return;
    mAwake = on;
    if (on) mCallbacks->acquire_wakelock_cb();
    else mCallbacks->release_wakelock_cb();
}

void Client::onMessage(Incoming& m) {
    if (m.whom() == gps::kClientExtra) {
        onExtra(m);
        return;
    }

    const GpsCallbacks& cb = *mCallbacks;
    const uint8_t* data;
    uint32_t flags = 0;

    if (m.whom() != gps::kClient) {
        ALOGE("a message for %d", m.whom());
        return;
    }
    switch (m.number()) {
        case kLocation: {
            GpsLocation location;
            data = m.bytes(sizeof(location));
            if (!data || !m.complete()) break;
            memcpy(&location, data, sizeof(location));
            location.size = sizeof(location);
            cb.location_cb(&location);
            return;
        }
        case kStatus: {
            GpsStatus status;
            data = m.bytes(sizeof(status));
            if (!data || !m.complete()) break;
            memcpy(&status, data, sizeof(status));
            tellStatus(status.status);
            return;
        }
        case kSatellites:
            data = m.bytes(sizeof(GpsSvStatus));
            if (!data || !m.complete()) break;
            showSatellites(data);
            return;
        case kNmea: {
            GpsUtcTime time;
            data = m.bytes(sizeof(time));
            if (!data) break;
            memcpy(&time, data, sizeof(time));
            const int64_t length = m.integer();
            if (length <= 0 || length > 1024) break;
            data = m.bytes(length);
            if (!data || !m.complete()) break;
            /* Android takes it for text that ends with a zero */
            std::string text(reinterpret_cast<const char*>(data), length);
            cb.nmea_cb(time, text.c_str(), length);
            return;
        }
        case kCapabilities:
            data = m.bytes(sizeof(flags));
            if (!data || !m.complete()) break;
            memcpy(&flags, data, sizeof(flags));
            cb.set_capabilities_cb(flags);
            return;
        case kNeedTime:
            if (!m.complete()) break;
            cb.request_utc_time_cb();
            return;
        case kNeedXtra:
            if (!m.complete()) break;
            if (xtra) xtra->download_request_cb();
            return;
        case kAgpsStatus: {
            struct {
                uint32_t size;
                uint16_t type, status;
                uint32_t ip;
            } in;
            data = m.bytes(sizeof(in));
            if (!data || !m.complete()) break;
            memcpy(&in, data, sizeof(in));
            AGpsStatus status = {};
            status.size = sizeof(status);
            status.type = in.type;
            status.status = in.status;
            status.ipaddr = in.ip;
            sockaddr_in* address = reinterpret_cast<sockaddr_in*>(&status.addr);
            address->sin_family = AF_INET;
            address->sin_addr.s_addr = in.ip;
            if (agps) agps->status_cb(&status);
            return;
        }
        case kNiNotify: {
            std::unique_ptr<GpsNiNotification> note(new GpsNiNotification);
            data = m.bytes(sizeof(*note));
            if (!data || !m.complete()) break;
            memcpy(note.get(), data, sizeof(*note));
            if (ni) ni->notify_cb(note.get());
            return;
        }
        case kNeedSetId:
        case kNeedRefLocation:
            data = m.bytes(sizeof(flags));
            if (!data || !m.complete()) break;
            memcpy(&flags, data, sizeof(flags));
            if (!ril) return;
            if (m.number() == kNeedSetId) {
                ril->request_setid(flags);
            } else {
                mLock.lock();
                mCellWanted |= 1;
                mLock.unlock();
                ril->request_refloc(flags);
            }
            return;
        default:
            ALOGV("message 0x%x", m.number());
            return;
    }
    ALOGE("message 0x%x is damaged", m.number());
}

void Client::onExtra(Incoming& m) {
    uint32_t size = 0;
    const uint8_t* data;

    m.integer();
    m.integer();
    m.pointer();
    data = m.bytes(sizeof(size));
    if (data) memcpy(&size, data, sizeof(size));
    data = size ? m.bytes(size) : nullptr;
    if (!m.complete()) {
        ALOGE("extra message 0x%x is damaged", m.number());
        return;
    }

    switch (m.number()) {
        case kExtraNeedNetwork: {
            std::lock_guard<std::mutex> lock(mLock);
            if (mHasNetwork) sendNetwork();
            break;
        }
        case kExtraSatellites:
            if (size != kSatellitesExtraSize) break;
            memcpy(&mSatellites, data, std::min(sizeof(mSatellites), kSatellitesExtraSize));
            mSatellitesTime = nowMs();
            break;
        case kExtraNeedTime:
            mCallbacks->request_utc_time_cb();
            break;
        case kExtraNiMessageCame:
            niMessage(data, size);
            break;
        case kExtraNiNotify:
            if (size == sizeof(GpsNiNotification) && ni) {
                std::unique_ptr<GpsNiNotification> note(new GpsNiNotification);
                memcpy(note.get(), data, size);
                ni->notify_cb(note.get());
            }
            break;
        case kExtraStayAwake:
            stayAwake(true);
            break;
        case kExtraMaySleep:
            stayAwake(false);
            break;
        case kExtraNeedRefLocation:
            if (!ril) break;
            mLock.lock();
            mCellWanted |= 2;
            mLock.unlock();
            ril->request_refloc(AGPS_RIL_REQUEST_REFLOC_CELLID);
            break;
        default:
            ALOGV("extra message 0x%x", m.number());
    }
}

/* Of satellites that are not GPS, only the extra message has the right number */
void Client::showSatellites(const uint8_t* data) {
    /* what to add for GPS, SBAS, GLONASS, QZSS, Galileo, BeiDou */
    static const int kAdd[] = {0, 32, 64, 192, 0, 200, 0};
    GpsSvStatus status;

    memcpy(&status, data, sizeof(status));
    status.size = sizeof(status);
    status.num_svs = std::min(std::max(status.num_svs, 0), GPS_MAX_SVS);
    if (mSatellitesTime && nowMs() - mSatellitesTime <= kSatellitesExtraMs) {
        const int count = std::min<int>(mSatellites.count, 138);
        int at = 0;

        for (int i = 0; i < count && at < status.num_svs; i++) {
            const auto& s = mSatellites.satellites[i];
            if (s.strength <= 0 || s.system > 6) continue;
            status.sv_list[at++].prn = uint8_t(s.id + kAdd[s.system]);
        }
    }
    mCallbacks->sv_status_cb(&status);
}

/* ---- the tables that Android calls ---- */

const GpsXtraInterface kXtra = {
    sizeof(GpsXtraInterface),
    [](GpsXtraCallbacks* cb) { client().xtra = cb; return 0; },
    [](char* data, int size) { return client().injectXtra(data, size); },
};

const AGpsInterface kAgps = {
    sizeof(AGpsInterface),
    [](AGpsCallbacks* cb) { client().agps = cb; },
    [](const char* apn) {
        return client().request(std::move(Outgoing(gps::kDaemon, kDataOpen).text(apn))) ? 0 : -1;
    },
    []() { return client().request(Outgoing(gps::kDaemon, kDataClosed)) ? 0 : -1; },
    []() { return client().request(Outgoing(gps::kDaemon, kDataFailed)) ? 0 : -1; },
    [](AGpsType type, const char* host, int port) { return client().setServer(type, host, port); },
    /* gpsd does not care for the kind of address */
    [](const char* apn, ApnIpType) {
        return client().request(std::move(Outgoing(gps::kDaemon, kDataOpen).text(apn))) ? 0 : -1;
    },
};

const GpsNiInterface kNi = {
    sizeof(GpsNiInterface),
    [](GpsNiCallbacks* cb) { client().ni = cb; },
    [](int id, GpsUserResponseType response) { client().niRespond(id, response); },
};

const AGpsRilInterface kRil = {
    sizeof(AGpsRilInterface),
    [](AGpsRilCallbacks* cb) { client().ril = cb; },
    [](const AGpsRefLocation* location, size_t) { client().setRefLocation(location); },
    [](AGpsSetIDType type, const char* id) {
        client().request(std::move(
                Outgoing(gps::kDaemon, kSetId).bytes(&type, sizeof(type)).text(id)));
    },
    [](uint8_t* data, size_t size) { client().niMessage(data, size); },
    [](int connected, int type, int roaming, const char* extra) {
        client().networkState(connected, type, roaming, extra);
    },
    [](int available, const char* apn) {
        client().request(std::move(
                Outgoing(gps::kDaemon, kNetworkAvailable).integer(available).text(apn)));
    },
};

const void* getExtension(const char* name) {
    if (!strcmp(name, GPS_XTRA_INTERFACE)) return &kXtra;
    if (!strcmp(name, AGPS_INTERFACE)) return &kAgps;
    if (!strcmp(name, GPS_NI_INTERFACE)) return &kNi;
    if (!strcmp(name, AGPS_RIL_INTERFACE)) return &kRil;
    return nullptr;
}

const GpsInterface kGps = {
    sizeof(GpsInterface),
    [](GpsCallbacks* cb) { return client().init(cb); },
    []() { return client().start(); },
    []() { return client().stop(); },
    []() { client().cleanup(); },
    [](GpsUtcTime time, int64_t reference, int uncertainty) {
        return client().injectTime(time, reference, uncertainty);
    },
    [](double latitude, double longitude, float accuracy) {
        return client().injectLocation(latitude, longitude, accuracy);
    },
    [](GpsAidingData flags) { client().deleteAidingData(flags); },
    [](GpsPositionMode mode, GpsPositionRecurrence recurrence, uint32_t interval,
       uint32_t accuracy, uint32_t time) {
        return client().setMode(mode, recurrence, interval, accuracy, time);
    },
    getExtension,
};

int openDevice(const hw_module_t* module, const char*, hw_device_t** device) {
    static gps_device_t it = {};

    it.common.tag = HARDWARE_DEVICE_TAG;
    it.common.module = const_cast<hw_module_t*>(module);
    it.common.close = [](hw_device_t*) { return 0; };
    it.get_gps_interface = [](gps_device_t*) { return &kGps; };
    *device = &it.common;
    return 0;
}

hw_module_methods_t kMethods = {openDevice};

}  // namespace

__attribute__((visibility("default"))) hw_module_t HAL_MODULE_INFO_SYM = {
    .tag = HARDWARE_MODULE_TAG,
    .module_api_version = 1,
    .hal_api_version = 0,
    .id = GPS_HARDWARE_MODULE_ID,
    .name = "GPS through Broadcom's gpsd",
    .author = "The LineageOS Project",
    .methods = &kMethods,
};
