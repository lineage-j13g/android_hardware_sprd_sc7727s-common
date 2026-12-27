/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * macaddr.sc8830 <interface>
 *
 * Gives the Wi-Fi chip this phone's own address.  Its settings file carries
 * the same one for every phone of a model.  Samsung keeps the real one in
 * efs, which is only read.  Without it, a random local address is made once
 * and kept.  Neither is written to the log.
 */

#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/unique_fd.h>

namespace {

const char kFactory[] = "/efs/wifi/.mac.info";
const char kKept[] = "/data/vendor/wifi/.macaddr";

bool parse(const std::string& text, uint8_t* mac) {
    unsigned int b[6];

    if (sscanf(text.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x", &b[0], &b[1], &b[2], &b[3], &b[4],
               &b[5]) != 6)
        return false;
    unsigned int all = 0;
    for (int i = 0; i < 6; i++) {
        mac[i] = b[i];
        all |= b[i];
    }
    return all && !(mac[0] & 1);    /* not empty, not a group address */
}

bool readAddress(const char* path, uint8_t* mac) {
    std::string text;

    return android::base::ReadFileToString(path, &text) && parse(text, mac);
}

bool makeAddress(uint8_t* mac) {
    android::base::unique_fd fd(open("/dev/urandom", O_RDONLY | O_CLOEXEC));
    char text[18];

    if (fd < 0 || !android::base::ReadFully(fd, mac, 6)) return false;
    mac[0] = (mac[0] & 0xfc) | 0x02;
    snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3],
             mac[4], mac[5]);
    if (!android::base::WriteStringToFile(text, kKept, 0600, 0, 0))
        PLOG(WARNING) << "cannot keep the random address";
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    ifreq request = {};
    uint8_t mac[6];

    if (argc != 2 || strlen(argv[1]) >= IFNAMSIZ) return 2;
    if (readAddress(kFactory, mac)) {
        LOG(INFO) << "using the phone's own address";
    } else if (readAddress(kKept, mac)) {
        LOG(INFO) << "using the random address made earlier";
    } else if (makeAddress(mac)) {
        LOG(INFO) << "made a random address";
    } else {
        return 1;
    }

    android::base::unique_fd sock(socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0));
    strcpy(request.ifr_name, argv[1]);
    request.ifr_hwaddr.sa_family = ARPHRD_ETHER;
    memcpy(request.ifr_hwaddr.sa_data, mac, sizeof(mac));
    if (sock < 0 || ioctl(sock, SIOCSIFHWADDR, &request)) {
        PLOG(ERROR) << "cannot set the address of " << argv[1];
        return 1;
    }
    return 0;
}
