// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WEB_STREAM_SERVER_H
#define WEB_STREAM_SERVER_H

#include <Arduino.h>
#include <stdint.h>

#include "web/StreamProtocol.h"

/**
 * Binary frame stream server (ACSP).
 * - TCP :81 — band-buffer + SPI burst + ACK after each FRAME
 * - UDP :82 — fire-and-forget small strips
 */
class StreamServer {
   public:
    static void begin(uint16_t tcpPort = ACSP_TCP_PORT, uint16_t udpPort = ACSP_UDP_PORT);
    static void loop();

    static auto tcpPort() -> uint16_t;
    static auto udpPort() -> uint16_t;
    static auto clientConnected() -> bool;
    static auto framesReceived() -> uint32_t;
    static auto bytesReceived() -> uint32_t;
    static auto lastFpsX10() -> uint16_t;
    static auto active() -> bool;
    /** Free ACSP present buffer so GIF/other can use heap (~12 KB). */
    static void releaseBuffers();
    /** Drop ACSP TCP client + free present buffer before GIF decode. */
    static void pauseForGif();

   private:
    static void acceptTcp();
    static void serviceTcp();
    static void serviceUdp();
    static void resetTcpParse();
};

#endif  // WEB_STREAM_SERVER_H
