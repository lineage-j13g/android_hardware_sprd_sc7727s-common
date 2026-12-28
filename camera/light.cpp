/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "light.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <log/log.h>

namespace {

#define LED "/sys/class/leds/torch/"

int most() {
    char text[16] = {};
    int fd = open(LED "max_brightness", O_RDONLY | O_CLOEXEC);

    if (fd < 0) return 0;
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    return n > 0 ? atoi(text) : 0;
}

}  // namespace

bool lightExists() {
    static const bool exists = most() > 0;
    return exists;
}

bool lightSet(bool on) {
    char text[16];
    int len = snprintf(text, sizeof(text), "%d", on ? most() : 0);
    int fd = open(LED "brightness", O_WRONLY | O_CLOEXEC);
    bool ok = fd >= 0 && write(fd, text, len) == len;

    if (!ok) ALOGE("light: %s", strerror(errno));
    if (fd >= 0) close(fd);
    return ok;
}
