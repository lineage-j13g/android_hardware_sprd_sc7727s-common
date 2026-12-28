/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SC8830_GPS_DAEMON_H_
#define SC8830_GPS_DAEMON_H_

#include <mutex>
#include <string>

#include "Message.h"

namespace gps {

/* The two named pipes to gpsd.  When gpsd goes away, it waits for the next. */
class Daemon {
  public:
    class Listener {
      public:
        virtual ~Listener() {}
        /* on the thread of run(); gpsd knows nothing yet */
        virtual void onConnected() = 0;
        virtual void onDisconnected() = 0;
        virtual void onMessage(Incoming& message) = 0;
    };

    explicit Daemon(const char* folder);
    /* for a thread of its own; does not return */
    void run(Listener* listener);
    /* one round of it, until gpsd is gone */
    void serve(Listener* listener);
    /* false if gpsd is not there or does not take it */
    bool send(Outgoing&& message);
    bool connected();

  private:
    bool open();
    void close();
    bool readAll(uint8_t* data, size_t size);

    const std::string mToDaemon, mToClient;
    std::mutex mLock;               /* mWrite */
    int mRead = -1, mWrite = -1;
};

}  // namespace gps

#endif
