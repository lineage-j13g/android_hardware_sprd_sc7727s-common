/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * USB as Android's UsbDeviceManager and MediaProvider use it, without Java:
 * watches the kernel's messages, switches the functions and offers a folder
 * over MTP.  With a kernel that has dummy_hcd the phone is its own computer.
 */

#include "usb.h"

#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/usbdevice_fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <cutils/properties.h>
#include <cutils/uevent.h>
#include <utils/SystemClock.h>

#include <IMtpDatabase.h>
#include <MtpDataPacket.h>
#include <MtpDescriptors.h>
#include <MtpDevice.h>
#include <MtpDeviceInfo.h>
#include <MtpObjectInfo.h>
#include <MtpProperty.h>
#include <MtpServer.h>
#include <MtpStorage.h>
#include <MtpStringBuffer.h>

using namespace android;

namespace {

constexpr char kFolder[] = "/data/local/tmp/mtp";
constexpr MtpStorageID kStorage = 0x10001;

/* the files directly in the folder; the handle is the place in the list */
class Folder : public IMtpDatabase {
  public:
    std::vector<std::string> names{"first.bin"};

    MtpObjectHandle beginSendObject(const char* path, MtpObjectFormat, MtpObjectHandle,
                                    MtpStorageID) override {
        names.push_back(strrchr(path, '/') + 1);
        return names.size();
    }
    void endSendObject(MtpObjectHandle, bool) override {}
    void rescanFile(const char*, MtpObjectHandle, MtpObjectFormat) override {}
    MtpObjectHandleList* getObjectList(MtpStorageID, MtpObjectFormat, MtpObjectHandle) override {
        auto* list = new MtpObjectHandleList();
        for (size_t i = 1; i <= names.size(); i++) list->push_back(i);
        return list;
    }
    int getNumObjects(MtpStorageID, MtpObjectFormat, MtpObjectHandle) override {
        return names.size();
    }
    MtpObjectFormatList* getSupportedPlaybackFormats() override {
        return new MtpObjectFormatList{MTP_FORMAT_UNDEFINED};
    }
    MtpObjectFormatList* getSupportedCaptureFormats() override { return nullptr; }
    MtpObjectPropertyList* getSupportedObjectProperties(MtpObjectFormat) override {
        return nullptr;
    }
    MtpDevicePropertyList* getSupportedDeviceProperties() override { return nullptr; }
    MtpResponseCode getObjectPropertyValue(MtpObjectHandle, MtpObjectProperty,
                                           MtpDataPacket&) override { return no(); }
    MtpResponseCode setObjectPropertyValue(MtpObjectHandle, MtpObjectProperty,
                                           MtpDataPacket&) override { return no(); }
    MtpResponseCode getDevicePropertyValue(MtpDeviceProperty, MtpDataPacket&) override {
        return no();
    }
    MtpResponseCode setDevicePropertyValue(MtpDeviceProperty, MtpDataPacket&) override {
        return no();
    }
    MtpResponseCode resetDeviceProperty(MtpDeviceProperty) override { return no(); }
    MtpResponseCode getObjectPropertyList(MtpObjectHandle, uint32_t, uint32_t, int, int,
                                          MtpDataPacket&) override { return no(); }
    MtpResponseCode getObjectInfo(MtpObjectHandle handle, MtpObjectInfo& info) override {
        struct stat st;
        if (!handle || handle > names.size() || stat(path(handle).c_str(), &st)) return bad();
        info.mStorageID = kStorage;
        info.mFormat = MTP_FORMAT_UNDEFINED;
        info.mCompressedSize = st.st_size;
        info.mName = strdup(names[handle - 1].c_str());
        return MTP_RESPONSE_OK;
    }
    void* getThumbnail(MtpObjectHandle, size_t&) override { return nullptr; }
    MtpResponseCode getObjectFilePath(MtpObjectHandle handle, MtpStringBuffer& out, int64_t& size,
                                      MtpObjectFormat& format) override {
        struct stat st;
        if (!handle || handle > names.size() || stat(path(handle).c_str(), &st)) return bad();
        out.set(path(handle).c_str());
        size = st.st_size;
        format = MTP_FORMAT_UNDEFINED;
        return MTP_RESPONSE_OK;
    }
    MtpResponseCode beginDeleteObject(MtpObjectHandle) override { return no(); }
    void endDeleteObject(MtpObjectHandle, bool) override {}
    MtpObjectHandleList* getObjectReferences(MtpObjectHandle) override { return nullptr; }
    MtpResponseCode setObjectReferences(MtpObjectHandle, MtpObjectHandleList*) override {
        return no();
    }
    MtpProperty* getObjectPropertyDesc(MtpObjectProperty, MtpObjectFormat) override {
        return nullptr;
    }
    MtpProperty* getDevicePropertyDesc(MtpDeviceProperty) override { return nullptr; }
    MtpResponseCode beginMoveObject(MtpObjectHandle, MtpObjectHandle, MtpStorageID) override {
        return no();
    }
    void endMoveObject(MtpObjectHandle, MtpObjectHandle, MtpStorageID, MtpStorageID,
                       MtpObjectHandle, bool) override {}
    MtpResponseCode beginCopyObject(MtpObjectHandle, MtpObjectHandle, MtpStorageID) override {
        return no();
    }
    void endCopyObject(MtpObjectHandle, bool) override {}

  private:
    static MtpResponseCode no() { return MTP_RESPONSE_OPERATION_NOT_SUPPORTED; }
    static MtpResponseCode bad() { return MTP_RESPONSE_INVALID_OBJECT_HANDLE; }
    std::string path(MtpObjectHandle handle) {
        return std::string(kFolder) + "/" + names[handle - 1];
    }
};

/* what the kernel tells about the cable, as Android hears it */
class Watch {
  public:
    Watch() : mFd(uevent_open_socket(256 * 1024, true)) {}
    ~Watch() { close(mFd); }
    /* all states that came within that time, in order */
    std::string states(int ms, const char* until) {
        const int64_t end = elapsedRealtime() + ms;
        std::string all;
        for (int64_t left = ms; left > 0; left = end - elapsedRealtime()) {
            struct pollfd p = {mFd, POLLIN, 0};
            if (poll(&p, 1, left) <= 0) break;
            char text[4096];
            const int size = uevent_kernel_multicast_recv(mFd, text, sizeof(text) - 2);
            if (size <= 0) continue;
            text[size] = text[size + 1] = 0;
            if (!strstr(text, "android_usb/android0")) continue;
            for (char* s = text; *s; s += strlen(s) + 1)
                if (!strncmp(s, "USB_STATE=", 10)) all += std::string(" ") + (s + 10);
            if (strstr(all.c_str(), until)) break;
        }
        return all.empty() ? " none" : all;
    }

  private:
    int mFd;
};

std::string readLine(const char* path) {
    char text[128] = "";
    int fd = open(path, O_RDONLY);
    if (fd < 0) return "missing";
    ssize_t size = read(fd, text, sizeof(text) - 1);
    close(fd);
    return size > 0 ? std::string(text, strcspn(text, "\n")) : "";
}

int bad;
void check(bool ok, const std::string& what) {
    printf("  %s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    fflush(stdout);
    bad += !ok;
}

bool setConfig(const char* config, int64_t* took) {
    char state[PROPERTY_VALUE_MAX];
    const int64_t start = elapsedRealtime();
    property_set("sys.usb.config", config);
    do {
        usleep(20000);
        property_get("sys.usb.state", state, "");
        *took = elapsedRealtime() - start;
    } while (strcmp(state, config) && *took < 3000);
    return !strcmp(state, config);
}

std::vector<uint8_t> pattern(size_t size, uint32_t seed) {
    std::vector<uint8_t> data(size);
    for (uint8_t& b : data) b = (seed = seed * 1103515245 + 12345) >> 16;
    return data;
}

bool save(const std::string& path, const std::vector<uint8_t>& data) {
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = fd >= 0 && write(fd, data.data(), data.size()) == static_cast<ssize_t>(data.size());
    if (fd >= 0) close(fd);
    return ok;
}

std::vector<uint8_t> load(const std::string& path) {
    std::vector<uint8_t> data;
    struct stat st;
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0 || fstat(fd, &st)) return data;
    data.resize(st.st_size);
    if (read(fd, data.data(), data.size()) != static_cast<ssize_t>(data.size())) data.clear();
    close(fd);
    return data;
}

/* What Windows asks for a driver: the IDs of the functions, one after the other */
std::string windowsIds() {
    for (int bus = 1; bus < 4; bus++) {
        for (int dev = 127; dev > 1; dev--) {
            char name[64];
            uint8_t data[256] = {}, vendor;
            snprintf(name, sizeof(name), "/dev/bus/usb/%03d/%03d", bus, dev);
            int fd = open(name, O_RDWR);
            if (fd < 0) continue;
            struct usbdevfs_ctrltransfer ask = {0x80, 6, 0x03ee, 0, 18, 1000, data};
            std::string ids;
            if (ioctl(fd, USBDEVFS_CONTROL, &ask) == 18) {
                for (int i = 2; i < 16; i += 2) ids += data[i];
                vendor = data[16];
                memset(data, 0, sizeof(data));
                ask = {0xc0, vendor, 0, 4, sizeof(data), 1000, data};
                if (ioctl(fd, USBDEVFS_CONTROL, &ask) >= 16)
                    for (int i = 0; i < data[8]; i++)
                        ids += std::string(" ") + reinterpret_cast<char*>(data + 16 + 24 * i + 2);
                else
                    ids += " without IDs";
            }
            close(fd);
            if (!ids.empty()) return ids;
        }
    }
    return "nothing";
}

/* the computer's side, on the bus of dummy_hcd */
MtpDevice* findDevice() {
    for (int tries = 0; tries < 30; tries++, usleep(100000)) {
        for (int bus = 1; bus < 4; bus++) {
            for (int dev = 127; dev > 1; dev--) {
                char name[64];
                snprintf(name, sizeof(name), "/dev/bus/usb/%03d/%03d", bus, dev);
                int fd = open(name, O_RDWR);
                if (fd < 0) continue;
                if (MtpDevice* device = MtpDevice::open(name, fd)) return device;
                close(fd);
            }
        }
    }
    return nullptr;
}

void talk(Folder* folder) {
    MtpDevice* device = findDevice();
    check(device, "a computer finds an MTP device");
    if (!device) return;
    MtpDeviceInfo* info = device->getDeviceInfo();
    check(info && info->mManufacturer, std::string("it says who it is: ") +
          (info && info->mModel ? info->mModel : "?"));
    MtpStorageIDList* ids = device->getStorageIDs();
    check(ids && ids->size() == 1 && ids->at(0) == kStorage, "it has a storage");
    for (size_t size : {size_t(0), size_t(1), size_t(500), size_t(512), size_t(16384 - 12),
                        size_t(16384), size_t(1 << 20), size_t(3000001)}) {
        const std::vector<uint8_t> data = pattern(size, size + 1);
        const std::string path = std::string(kFolder) + "/first.bin", out = "/data/local/tmp/mtpout";
        save(path, data);
        int64_t start = elapsedRealtime();
        const bool got = device->readObject(1, out.c_str(), 0, 0666);
        const int64_t down = elapsedRealtime() - start;
        check(got && load(out) == data, "from the phone: " + std::to_string(size) + " bytes, " +
              std::to_string(down) + " ms");
        /* libmtp as a computer does not end a transfer that just fills its packets */
        if (!size || (size + 12) % 512 == 0) continue;

        MtpObjectInfo to(kInvalidObjectHandle);
        const std::string name = "sent" + std::to_string(size);
        to.mStorageID = kStorage;
        to.mFormat = MTP_FORMAT_UNDEFINED;
        to.mCompressedSize = size;
        to.mName = strdup(name.c_str());
        start = elapsedRealtime();
        const MtpObjectHandle handle = device->sendObjectInfo(&to);
        int fd = open(path.c_str(), O_RDONLY);
        const bool sent = handle != kInvalidObjectHandle && device->sendObject(handle, size, fd);
        close(fd);
        check(sent && load(std::string(kFolder) + "/" + name) == data,
              "to the phone: " + std::to_string(size) + " bytes, " +
              std::to_string(elapsedRealtime() - start) + " ms");
    }
    check(folder->names.size() == 6, "all files are there");
    device->closeSession();
    delete device;
}

}  // namespace

int testUsb(bool own) {
    bad = 0;
    char before[PROPERTY_VALUE_MAX];
    int64_t took;
    int control[2];
    Watch watch;

    property_get("sys.usb.config", before, "adb");
    printf("  config %s, cable %s\n", before,
           readLine("/sys/class/android_usb/android0/state").c_str());
    for (int ptp = 0; ptp < 2; ptp++) {
        /* a running Android has them already */
        control[ptp] = open(ptp ? FFS_PTP_EP0 : FFS_MTP_EP0, O_RDWR);
        const bool ok = control[ptp] >= 0 && writeDescriptors(control[ptp], ptp);
        printf("  %s %s\n", ptp ? "ptp" : "mtp", ok ? "described" : strerror(errno));
        if (own && !ok) bad++;
    }
    for (const char* config : {"mtp", "mtp,adb", "ptp", "ptp,adb", "rndis", "rndis,adb", "adb"}) {
        check(setConfig("none", &took), std::string("none in ") + std::to_string(took) + " ms");
        watch.states(300, "~");
        const bool set = setConfig(config, &took);
        const std::string states = watch.states(5000, "CONFIGURED");
        check(set, std::string(config) + " in " + std::to_string(took) + " ms");
        check(strstr(states.c_str(), "CONFIGURED"), std::string(config) + " reported:" + states);
        check(readLine("/sys/class/android_usb/android0/state") == "CONFIGURED",
              std::string(config) + " state: " +
              readLine("/sys/class/android_usb/android0/state"));
        if (strstr(config, "rndis"))
            check(!access("/sys/class/net/usb0", F_OK), "usb0 is there");
        if (!own) continue;
        const char* wanted = strstr(config, "mtp") ? " MTP" : strstr(config, "ptp") ? " PTP"
                             : strstr(config, "rndis") ? " RNDIS" : "MSFT100";
        usleep(300000);
        const std::string ids = windowsIds();
        check(strstr(ids.c_str(), wanted), std::string(config) + " for Windows: " + ids);
        if (strcmp(config, "mtp,adb")) continue;

        mkdir(kFolder, 0777);
        save(std::string(kFolder) + "/first.bin", pattern(1000, 1));
        Folder folder;
        MtpServer server(&folder, dup(control[0]), false, "maker", "model", "1", "serial");
        MtpStorage storage(kStorage, kFolder, "folder", false, 1ull << 32);
        server.addStorage(&storage);
        std::thread phone([&]() { server.run(); });
        talk(&folder);
        setConfig("none", &took);
        phone.join();
        check(true, "the server ends without the cable");
    }
    setConfig("none", &took);
    setConfig(before, &took);
    for (int fd : control)
        if (fd >= 0) close(fd);
    return bad;
}
