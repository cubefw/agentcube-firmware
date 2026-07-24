// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * AgentCube Stream Protocol (ACSP) — binary frame pipe for high-FPS video.
 *
 * Why not HTTP POST /draw/frame?
 *  - ESP8266 buffers the whole body in a heap String → OOM above ~6KB
 *  - One HTTP round-trip per strip → tens of ms × 30 strips
 *
 * ACSP streams RGB565 row-by-row over a long-lived TCP (or UDP) socket.
 * Server RAM: one scanline (~480 B), never a full 240×240 framebuffer.
 *
 * Wire format (little-endian):
 *
 *   struct AcspHeader {           // 20 bytes packed
 *     uint32_t magic;             // ACSP_MAGIC = 0x50534341 ('ACSP')
 *     uint8_t  version;           // ACSP_VERSION = 1
 *     uint8_t  cmd;               // AcspCmd
 *     uint16_t seq;               // free-running frame / packet id
 *     int16_t  x, y;              // top-left of rect
 *     uint16_t w, h;              // size in pixels
 *     uint32_t payload_len;       // bytes after header
 *   };
 *
 * Commands:
 *   FRAME (1)  payload = w*h*2 RGB565 LE, row-major. May be full screen or a strip.
 *   CLEAR (2)  payload_len=2, one RGB565 color (or 0 → black)
 *   PING  (3)  payload empty; server replies 4 bytes "PONG"
 *   END   (4)  optional end-of-frame marker (stats); payload empty
 *
 * FRAME paints *over* existing pixels (no clear). Use dirty rects so the
 * previous picture stays in untouched regions.
 *
 * ACK (1 byte 0x06) is sent after CLEAR and END — not after each FRAME —
 * so the host can push many dirty bands, then END, then wait one ACK.
 *
 * Server paints in 16-line bands: fill band from TCP, then SPI burst.
 *
 * Default TCP port: 81  (HTTP discovery: GET /api/v1/stream/info)
 */

#ifndef WEB_STREAM_PROTOCOL_H
#define WEB_STREAM_PROTOCOL_H

#include <stdint.h>

static constexpr uint32_t ACSP_MAGIC = 0x50534341u;  // 'ACSP' LE
static constexpr uint8_t ACSP_VERSION = 1;
static constexpr uint16_t ACSP_TCP_PORT = 81;
static constexpr uint16_t ACSP_UDP_PORT = 82;
static constexpr uint16_t ACSP_MAX_W = 240;
static constexpr uint16_t ACSP_MAX_H = 240;
static constexpr size_t ACSP_HEADER_SIZE = 20;
static constexpr uint8_t ACSP_ACK_BYTE = 0x06;

enum AcspCmd : uint8_t {
    ACSP_CMD_FRAME = 1,
    ACSP_CMD_CLEAR = 2,
    ACSP_CMD_PING = 3,
    ACSP_CMD_END = 4,
};

// Packed header — layout must match host clients (C struct, LE).
struct __attribute__((packed)) AcspHeader {
    uint32_t magic;
    uint8_t version;
    uint8_t cmd;
    uint16_t seq;
    int16_t x;
    int16_t y;
    uint16_t w;
    uint16_t h;
    uint32_t payload_len;
};

static_assert(sizeof(AcspHeader) == ACSP_HEADER_SIZE, "AcspHeader size");

#endif  // WEB_STREAM_PROTOCOL_H
