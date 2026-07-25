// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * AgentCube ACSP — atomic frame present.
 *
 * Correct model (not progressive Wi‑Fi wipe):
 *  1) Receive entire FRAME payload into RAM (no SPI).
 *  2) Previous picture stays on the panel the whole time.
 *  3) SPI-burst the new frame in one go (optional 2× scale 120→240).
 *  4) ACK so host sends the next frame.
 *
 * Max payload: PRESENT_MAX (120×120 RGB565 = 28800 B). Clients must scale.
 */

#include "web/StreamServer.h"

#include <Arduino_GFX_Library.h>
#include <ESP8266WiFi.h>
#include <WiFiUdp.h>

#include "display/DisplayManager.h"
#include <Logger.h>

static WiFiServer s_tcp(ACSP_TCP_PORT);
static WiFiClient s_client;
static WiFiUDP s_udp;

static uint16_t s_tcpPort = ACSP_TCP_PORT;
static uint16_t s_udpPort = ACSP_UDP_PORT;

enum class TcpState : uint8_t { WaitHeader, FillFrame, DrainPayload };
static TcpState s_state = TcpState::WaitHeader;

static AcspHeader s_hdr{};
static uint8_t s_hdrBuf[ACSP_HEADER_SIZE];
static size_t s_hdrGot = 0;

// Back buffer: allocated only while streaming (not static) so GIF play can use heap.
// 80×80×2 = 12800 B; 3× → 240 on present.
static constexpr size_t PRESENT_MAX = 80 * 80 * 2;  // 12800
static uint8_t* s_present = nullptr;
static size_t s_fillNeed = 0;
static size_t s_fillGot = 0;

static auto ensurePresentBuf() -> bool {
    if (s_present != nullptr) {
        return true;
    }
    s_present = static_cast<uint8_t*>(malloc(PRESENT_MAX));
    if (s_present == nullptr) {
        Logger::error("ACSP present malloc failed", "Stream");
        return false;
    }
    return true;
}

// Fallback strip if someone sends > PRESENT_MAX (should not from our clients)
static constexpr uint16_t FALLBACK_ROWS = 12;
static uint16_t s_fbY = 0;
static uint16_t s_fbLeft = 0;
static uint16_t s_fbW = 0;
static size_t s_fbRowNeed = 0;
static size_t s_fbRowGot = 0;
static bool s_fallback = false;

static uint32_t s_frames = 0;
static uint32_t s_bytes = 0;
static uint32_t s_fpsWindowFrames = 0;
static uint32_t s_fpsWindowStartMs = 0;
static uint16_t s_fpsX10 = 0;
static uint32_t s_lastActivityMs = 0;

// No ACSP frames for this long → leave "streaming" mode (home screen)
static constexpr uint32_t STREAM_IDLE_MS = 5000;

static auto gfx() -> Arduino_GFX* { return DisplayManager::getGfx(); }

static auto tft() -> Arduino_TFT* {
    auto* g = gfx();
    return (g != nullptr) ? reinterpret_cast<Arduino_TFT*>(g) : nullptr;
}

static bool s_gifStopped = false;
static void stopGifOnce() {
    // Only once per TCP session — must not clear the panel
    if (!s_gifStopped) {
        DisplayManager::stopGif();
        s_gifStopped = true;
    }
}

static void sendAck() {
    if (s_client && s_client.connected()) {
        const uint8_t a = ACSP_ACK_BYTE;
        s_client.write(&a, 1);
    }
}

static void noteActivity(uint32_t nbytes, bool isFrame) {
    s_lastActivityMs = millis();
    s_bytes += nbytes;
    if (isFrame) {
        s_frames++;
        s_fpsWindowFrames++;
        const uint32_t now = millis();
        if (now - s_fpsWindowStartMs >= 1000) {
            s_fpsX10 = static_cast<uint16_t>((s_fpsWindowFrames * 10000UL) / (now - s_fpsWindowStartMs));
            s_fpsWindowFrames = 0;
            s_fpsWindowStartMs = now;
        }
    }
}

static void disconnectClient() {
    if (s_client) {
        s_client.stop();
    }
    s_state = TcpState::WaitHeader;
    s_hdrGot = 0;
    s_fillGot = 0;
    s_fallback = false;
}

/** Present 1:1 at (x,y). */
static void presentExact(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t* src) {
    auto* t = tft();
    auto* g = gfx();
    if (w == 0 || h == 0) {
        return;
    }
    if (t != nullptr && x >= 0 && y >= 0 && x + w <= ACSP_MAX_W && y + h <= ACSP_MAX_H) {
        t->startWrite();
        t->writeAddrWindow(x, y, w, h);
        t->writePixels(src, static_cast<uint32_t>(w) * h);
        t->endWrite();
    } else if (g != nullptr) {
        g->draw16bitRGBBitmap(x, y, src, w, h);
    }
}

/**
 * Integer nearest-neighbour upscale to full 240×240 (scale = 240/sw).
 * Old panel content is replaced only during this fast SPI burst.
 */
static void presentScaleFull(const uint16_t* src, uint16_t sw, uint16_t sh) {
    auto* t = tft();
    if (t == nullptr || sw == 0 || sh == 0) {
        return;
    }
    if (ACSP_MAX_W % sw != 0 || ACSP_MAX_H % sh != 0) {
        presentExact(0, 0, sw, sh, const_cast<uint16_t*>(src));
        return;
    }
    const uint16_t sx = static_cast<uint16_t>(ACSP_MAX_W / sw);
    const uint16_t sy = static_cast<uint16_t>(ACSP_MAX_H / sh);

    uint16_t line[ACSP_MAX_W];
    t->startWrite();
    t->writeAddrWindow(0, 0, ACSP_MAX_W, ACSP_MAX_H);
    for (uint16_t y = 0; y < sh; y++) {
        const uint16_t* row = src + static_cast<size_t>(y) * sw;
        size_t p = 0;
        for (uint16_t x = 0; x < sw; x++) {
            const uint16_t c = row[x];
            for (uint16_t k = 0; k < sx; k++) {
                line[p++] = c;
            }
        }
        for (uint16_t v = 0; v < sy; v++) {
            t->writePixels(line, ACSP_MAX_W);
        }
        if ((y & 3) == 0) {
            yield();
        }
    }
    t->endWrite();
}

static void presentLoadedFrame() {
    auto* pixels = reinterpret_cast<uint16_t*>(s_present);
    const uint16_t w = s_hdr.w;
    const uint16_t h = s_hdr.h;
    const int16_t x = s_hdr.x;
    const int16_t y = s_hdr.y;

    // Full-panel integer upscale when frame divides 240 (80→3×, 120→2×, 60→4×)
    if (x == 0 && y == 0 && w > 0 && h > 0 && (ACSP_MAX_W % w) == 0 && (ACSP_MAX_H % h) == 0 &&
        w * (ACSP_MAX_W / w) == ACSP_MAX_W) {
        presentScaleFull(pixels, w, h);
    } else {
        presentExact(x, y, w, h, pixels);
    }
    noteActivity(0, true);
    sendAck();  // host may send next frame; panel now holds the new picture
}

static auto readExact(WiFiClient& c, uint8_t* dst, size_t n, uint32_t timeoutMs) -> bool {
    size_t got = 0;
    const uint32_t start = millis();
    while (got < n) {
        if (!c.connected()) {
            return false;
        }
        int avail = c.available();
        if (avail <= 0) {
            if (millis() - start > timeoutMs) {
                return false;
            }
            yield();
            continue;
        }
        size_t chunk = static_cast<size_t>(avail);
        if (chunk > n - got) {
            chunk = n - got;
        }
        int r = c.read(dst + got, chunk);
        if (r <= 0) {
            yield();
            continue;
        }
        got += static_cast<size_t>(r);
        yield();
    }
    return true;
}

static auto handleHeader(const AcspHeader& hdr) -> bool {
    if (hdr.magic != ACSP_MAGIC || hdr.version != ACSP_VERSION) {
        Logger::warn("ACSP bad magic/version", "Stream");
        return false;
    }
    if (hdr.w > ACSP_MAX_W || hdr.h > ACSP_MAX_H) {
        return false;
    }

    switch (hdr.cmd) {
        case ACSP_CMD_PING: {
            const char pong[4] = {'P', 'O', 'N', 'G'};
            if (s_client) {
                s_client.write(reinterpret_cast<const uint8_t*>(pong), 4);
            }
            s_state = TcpState::WaitHeader;
            if (hdr.payload_len > 0) {
                // drain
                s_fillNeed = hdr.payload_len;
                s_fillGot = 0;
                s_state = TcpState::DrainPayload;
            }
            noteActivity(ACSP_HEADER_SIZE, false);
            return true;
        }
        case ACSP_CMD_CLEAR: {
            uint16_t color = 0;
            if (hdr.payload_len >= 2) {
                uint8_t cbuf[2];
                if (!readExact(s_client, cbuf, 2, 200)) {
                    return false;
                }
                color = static_cast<uint16_t>(cbuf[0] | (cbuf[1] << 8));
            }
            auto* g = gfx();
            if (g != nullptr) {
                g->fillScreen(color);
            } else {
                DisplayManager::clearScreen();
            }
            s_state = TcpState::WaitHeader;
            noteActivity(ACSP_HEADER_SIZE + hdr.payload_len, true);
            sendAck();
            return true;
        }
        case ACSP_CMD_END: {
            // Logical frame barrier (optional if FRAME already ACKed)
            noteActivity(ACSP_HEADER_SIZE, false);
            s_state = TcpState::WaitHeader;
            sendAck();
            return true;
        }
        case ACSP_CMD_FRAME: {
            const uint32_t expect = static_cast<uint32_t>(hdr.w) * static_cast<uint32_t>(hdr.h) * 2U;
            if (hdr.payload_len != expect || hdr.w == 0 || hdr.h == 0) {
                Logger::warn("ACSP FRAME size mismatch", "Stream");
                s_fillNeed = hdr.payload_len;
                s_fillGot = 0;
                s_state = (s_fillNeed > 0) ? TcpState::DrainPayload : TcpState::WaitHeader;
                return true;
            }
            stopGifOnce();
            s_hdr = hdr;
            s_fallback = (expect > PRESENT_MAX);
            s_fillGot = 0;

            if (!ensurePresentBuf()) {
                s_fillNeed = hdr.payload_len;
                s_fillGot = 0;
                s_state = (s_fillNeed > 0) ? TcpState::DrainPayload : TcpState::WaitHeader;
                return true;
            }

            if (!s_fallback) {
                // Atomic path: buffer then present (old image stays until present)
                s_fillNeed = expect;
                s_state = TcpState::FillFrame;
            } else {
                // Oversized: progressive 12-row bands (legacy / error path)
                s_fallback = true;
                s_fbY = static_cast<uint16_t>(hdr.y);
                s_fbLeft = hdr.h;
                s_fbW = hdr.w;
                s_fbRowNeed = static_cast<size_t>(hdr.w) * 2U * FALLBACK_ROWS;
                if (s_fbLeft < FALLBACK_ROWS) {
                    s_fbRowNeed = static_cast<size_t>(hdr.w) * 2U * s_fbLeft;
                }
                s_fbRowGot = 0;
                s_fillNeed = expect;
                s_state = TcpState::FillFrame;
            }
            noteActivity(ACSP_HEADER_SIZE, false);
            return true;
        }
        default:
            s_fillNeed = hdr.payload_len;
            s_fillGot = 0;
            s_state = (s_fillNeed > 0) ? TcpState::DrainPayload : TcpState::WaitHeader;
            return true;
    }
}

void StreamServer::begin(uint16_t tcpPort, uint16_t udpPort) {
    s_tcpPort = tcpPort;
    s_udpPort = udpPort;
    s_tcp.begin(tcpPort);
    s_tcp.setNoDelay(true);
    s_udp.begin(udpPort);
    s_fpsWindowStartMs = millis();
    s_lastActivityMs = 0;  // idle until first frame
    Logger::info(("ACSP atomic present max=" + String(PRESENT_MAX) + "B idle=" + String(STREAM_IDLE_MS) + "ms TCP:" +
                  String(tcpPort))
                     .c_str(),
                 "Stream");
}

auto StreamServer::tcpPort() -> uint16_t { return s_tcpPort; }
auto StreamServer::udpPort() -> uint16_t { return s_udpPort; }
auto StreamServer::clientConnected() -> bool { return s_client && s_client.connected(); }
auto StreamServer::framesReceived() -> uint32_t { return s_frames; }
auto StreamServer::bytesReceived() -> uint32_t { return s_bytes; }
auto StreamServer::lastFpsX10() -> uint16_t { return s_fpsX10; }

auto StreamServer::active() -> bool {
    // True only while frames are arriving. TCP may stay open idle — after
    // STREAM_IDLE_MS without a frame we release the panel for the home screen.
    if (s_lastActivityMs == 0) {
        return false;
    }
    return (millis() - s_lastActivityMs) < STREAM_IDLE_MS;
}

void StreamServer::releaseBuffers() {
    if (s_present != nullptr) {
        free(s_present);
        s_present = nullptr;
        Logger::info("ACSP present buffer freed", "Stream");
    }
}

void StreamServer::pauseForGif() {
    if (s_client) {
        s_client.stop();
    }
    resetTcpParse();
    s_lastActivityMs = 0;  // leave stream-active mode so home/GIF can run
    s_gifStopped = false;
    releaseBuffers();
}

void StreamServer::resetTcpParse() {
    s_state = TcpState::WaitHeader;
    s_hdrGot = 0;
    s_fillGot = 0;
    s_fallback = false;
}

void StreamServer::acceptTcp() {
    if (!s_tcp.hasClient()) {
        return;
    }
    WiFiClient incoming = s_tcp.accept();
    if (!incoming) {
        return;
    }
    if (s_client && s_client.connected()) {
        s_client.stop();
    }
    s_client = incoming;
    s_client.setNoDelay(true);
    s_client.setTimeout(50);
    resetTcpParse();
    s_gifStopped = false;
    stopGifOnce();
    Logger::info("ACSP client connected", "Stream");
}

void StreamServer::serviceTcp() {
    if (!s_client || !s_client.connected()) {
        if (s_client) {
            disconnectClient();
        }
        return;
    }

    for (int spin = 0; spin < 128; spin++) {
        if (!s_client.connected()) {
            disconnectClient();
            return;
        }

        if (s_state == TcpState::WaitHeader) {
            int avail = s_client.available();
            if (avail <= 0) {
                return;
            }
            size_t need = ACSP_HEADER_SIZE - s_hdrGot;
            size_t take = static_cast<size_t>(avail);
            if (take > need) {
                take = need;
            }
            int r = s_client.read(s_hdrBuf + s_hdrGot, take);
            if (r <= 0) {
                return;
            }
            s_hdrGot += static_cast<size_t>(r);
            if (s_hdrGot < ACSP_HEADER_SIZE) {
                continue;
            }
            AcspHeader hdr{};
            memcpy(&hdr, s_hdrBuf, ACSP_HEADER_SIZE);
            s_hdrGot = 0;
            if (!handleHeader(hdr)) {
                disconnectClient();
                return;
            }
            continue;
        }

        if (s_state == TcpState::DrainPayload) {
            int avail = s_client.available();
            if (avail <= 0) {
                return;
            }
            uint8_t trash[64];
            size_t take = static_cast<size_t>(avail);
            if (take > sizeof(trash)) {
                take = sizeof(trash);
            }
            if (take > s_fillNeed - s_fillGot) {
                take = s_fillNeed - s_fillGot;
            }
            int r = s_client.read(trash, take);
            if (r > 0) {
                s_fillGot += static_cast<size_t>(r);
            }
            if (s_fillGot >= s_fillNeed) {
                s_state = TcpState::WaitHeader;
            }
            continue;
        }

        if (s_state == TcpState::FillFrame) {
            int avail = s_client.available();
            if (avail <= 0) {
                return;
            }

            if (!s_fallback) {
                size_t need = s_fillNeed - s_fillGot;
                size_t take = static_cast<size_t>(avail);
                if (take > need) {
                    take = need;
                }
                int r = s_client.read(s_present + s_fillGot, take);
                if (r <= 0) {
                    return;
                }
                s_fillGot += static_cast<size_t>(r);
                s_bytes += static_cast<uint32_t>(r);
                s_lastActivityMs = millis();
                if (s_fillGot >= s_fillNeed) {
                    // Entire frame in RAM — NOW paint (old image was intact until here)
                    presentLoadedFrame();
                    s_state = TcpState::WaitHeader;
                }
                continue;
            }

            // Fallback progressive (oversized frames only)
            size_t need = s_fbRowNeed - s_fbRowGot;
            size_t take = static_cast<size_t>(avail);
            if (take > need) {
                take = need;
            }
            int r = s_client.read(s_present + s_fbRowGot, take);
            if (r <= 0) {
                return;
            }
            s_fbRowGot += static_cast<size_t>(r);
            s_fillGot += static_cast<size_t>(r);
            s_bytes += static_cast<uint32_t>(r);
            if (s_fbRowGot >= s_fbRowNeed) {
                uint16_t rows = FALLBACK_ROWS;
                if (s_fbLeft < rows) {
                    rows = s_fbLeft;
                }
                presentExact(s_hdr.x, static_cast<int16_t>(s_fbY), s_fbW, rows,
                             reinterpret_cast<uint16_t*>(s_present));
                s_fbY = static_cast<uint16_t>(s_fbY + rows);
                s_fbLeft = static_cast<uint16_t>(s_fbLeft - rows);
                s_fbRowGot = 0;
                if (s_fbLeft == 0) {
                    noteActivity(0, true);
                    sendAck();
                    s_state = TcpState::WaitHeader;
                    s_fallback = false;
                } else {
                    s_fbRowNeed = static_cast<size_t>(s_fbW) * 2U *
                                  ((s_fbLeft < FALLBACK_ROWS) ? s_fbLeft : FALLBACK_ROWS);
                }
                yield();
            }
            continue;
        }
    }
}

void StreamServer::serviceUdp() {
    int packetSize = s_udp.parsePacket();
    if (packetSize < static_cast<int>(ACSP_HEADER_SIZE)) {
        return;
    }
    if (packetSize > static_cast<int>(ACSP_HEADER_SIZE + PRESENT_MAX)) {
        while (s_udp.available()) {
            s_udp.read();
        }
        return;
    }
    // Reuse present buffer for UDP payload after header
    uint8_t hdrRaw[ACSP_HEADER_SIZE];
    if (s_udp.read(hdrRaw, ACSP_HEADER_SIZE) != static_cast<int>(ACSP_HEADER_SIZE)) {
        return;
    }
    AcspHeader hdr{};
    memcpy(&hdr, hdrRaw, ACSP_HEADER_SIZE);
    if (hdr.magic != ACSP_MAGIC || hdr.version != ACSP_VERSION || hdr.cmd != ACSP_CMD_FRAME) {
        return;
    }
    const size_t plen = static_cast<size_t>(packetSize) - ACSP_HEADER_SIZE;
    if (plen > PRESENT_MAX || plen != static_cast<size_t>(hdr.w) * hdr.h * 2U) {
        return;
    }
    if (!ensurePresentBuf()) {
        return;
    }
    if (s_udp.read(s_present, plen) != static_cast<int>(plen)) {
        return;
    }
    stopGifOnce();
    s_hdr = hdr;
    presentLoadedFrame();
}

void StreamServer::loop() {
    acceptTcp();
    serviceTcp();
    serviceUdp();
}
