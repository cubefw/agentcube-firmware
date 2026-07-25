// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * GeekMagic Open Firmware — GIF player (ESP8266 / ST7789)
 * Low-RAM path: embedded AnimatedGIF, simple line blit, heavy WDT feeding.
 */

#include "display/Gif.h"
#include "display/DisplayManager.h"
#include <Arduino_GFX_Library.h>
#include <cstring>

static constexpr uint32_t GIF_MAX_MS_PER_FILE = 120000U;  // 2 min cap
static constexpr uint32_t GIF_MIN_FRAME_MS = 30U;

Gif* Gif::s_instance = nullptr;

Gif::Gif() { s_instance = this; }

Gif::~Gif() {
    stop();
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void Gif::setError(const char* msg) {
    strncpy(m_lastError, msg ? msg : "", sizeof(m_lastError) - 1);
    m_lastError[sizeof(m_lastError) - 1] = '\0';
}

auto Gif::begin() -> bool {
    if (!m_inited) {
        m_gif.begin(GIF_PALETTE_RGB565_LE);
        m_inited = true;
    }
    return true;
}

auto Gif::gifOpenFile(const char* fname, int32_t* pSize) -> void* {
    if (s_instance == nullptr || pSize == nullptr) {
        return nullptr;
    }

    // Always force-close previous handle (stuck m_fileInUse killed re-open)
    if (s_instance->m_fileInUse) {
        if (s_instance->m_file) {
            s_instance->m_file.close();
        }
        s_instance->m_fileInUse = false;
    }

    String path(fname);
    if (!path.startsWith("/")) {
        path = "/" + path;
    }

    s_instance->m_file = LittleFS.open(path, "r");
    if (!s_instance->m_file) {
        return nullptr;
    }

    s_instance->m_fileInUse = true;
    *pSize = static_cast<int32_t>(s_instance->m_file.size());
    return reinterpret_cast<void*>(&s_instance->m_file);
}

auto Gif::gifCloseFile(void* /*pHandle*/) -> void {
    if (s_instance == nullptr) {
        return;
    }
    if (s_instance->m_fileInUse && s_instance->m_file) {
        s_instance->m_file.close();
    }
    s_instance->m_fileInUse = false;
}

auto Gif::gifReadFile(GIFFILE* pFile, uint8_t* pBuf, int32_t iLen) -> int32_t {
    auto* filePtr = reinterpret_cast<File*>(pFile->fHandle);
    if (filePtr == nullptr || !(*filePtr)) {
        return 0;
    }

    int32_t bytesToRead = iLen;
    const int32_t remaining = pFile->iSize - pFile->iPos;
    if (remaining < bytesToRead) {
        bytesToRead = remaining;
    }
    if (bytesToRead <= 0) {
        return 0;
    }

    const auto bytesRead = static_cast<int32_t>(filePtr->read(pBuf, static_cast<size_t>(bytesToRead)));
    if (bytesRead > 0) {
        pFile->iPos += bytesRead;
    }

    static uint8_t kick = 0;
    if ((++kick & 0x0F) == 0) {
        EspClass::wdtFeed();
        yield();
    }
    return bytesRead;
}

auto Gif::gifSeekFile(GIFFILE* pFile, int32_t iPosition) -> int32_t {
    auto* filePtr = reinterpret_cast<File*>(pFile->fHandle);
    if (filePtr == nullptr || !(*filePtr)) {
        return 0;
    }
    if (iPosition < 0) {
        iPosition = 0;
    }
    if (iPosition >= pFile->iSize) {
        iPosition = pFile->iSize - 1;
    }
    pFile->iPos = iPosition;
    (void)filePtr->seek(static_cast<uint32_t>(iPosition), SeekSet);
    return iPosition;
}

/**
 * Line blit with optional nearest-neighbour scale-to-fill (small GIF → 240×240).
 * No disposal complexity — ESP8266 CPU/stack limited.
 */
auto Gif::gifDraw(GIFDRAW* pDraw) -> void {
    auto* gfx = DisplayManager::getGfx();
    if (gfx == nullptr || s_instance == nullptr || pDraw == nullptr) {
        return;
    }
    auto* tft = reinterpret_cast<Arduino_TFT*>(gfx);
    auto* self = s_instance;

    if (pDraw->y == 0) {
        tft->startWrite();
        self->m_inFrameWrite = true;

        if (!self->m_layoutReady) {
            self->m_screenW = static_cast<int>(gfx->width());
            self->m_screenH = static_cast<int>(gfx->height());
            // Prefer real canvas; fall back to this frame size
            int cw = self->m_canvasW > 0 ? self->m_canvasW : static_cast<int>(pDraw->iWidth);
            int ch = self->m_canvasH > 0 ? self->m_canvasH : static_cast<int>(pDraw->iHeight);
            if (cw <= 0) {
                cw = 1;
            }
            if (ch <= 0) {
                ch = 1;
            }
            self->m_canvasW = cw;
            self->m_canvasH = ch;
            // Stretch anything smaller than the panel to fill the cube
            self->m_scaleToFill = (cw < self->m_screenW || ch < self->m_screenH);
            if (!self->m_scaleToFill) {
                self->m_offsetX =
                    static_cast<int16_t>((self->m_screenW - cw) / 2 - static_cast<int>(pDraw->iX));
                self->m_offsetY =
                    static_cast<int16_t>((self->m_screenH - ch) / 2 - static_cast<int>(pDraw->iY));
            } else {
                self->m_offsetX = 0;
                self->m_offsetY = 0;
            }
            self->m_layoutReady = true;
        }
    }

    const int screenW = self->m_screenW;
    const int screenH = self->m_screenH;
    const int canvasW = self->m_canvasW > 0 ? self->m_canvasW : 1;
    const int canvasH = self->m_canvasH > 0 ? self->m_canvasH : 1;
    const int srcY = static_cast<int>(pDraw->iY + pDraw->y);
    const int srcX0 = static_cast<int>(pDraw->iX);
    const int width = static_cast<int>(pDraw->iWidth);
    const bool endOfFrame = (pDraw->y == static_cast<int>(pDraw->iHeight - 1));

    auto endWriteIfNeeded = [&]() {
        if (endOfFrame && self->m_inFrameWrite) {
            tft->endWrite();
            self->m_inFrameWrite = false;
        }
        if ((pDraw->y & 0x0F) == 0) {
            EspClass::wdtFeed();
            yield();
        }
    };

    if (width <= 0) {
        endWriteIfNeeded();
        return;
    }

    const auto* palette = reinterpret_cast<const uint16_t*>(pDraw->pPalette);
    const auto* src = pDraw->pPixels;
    auto& lineBuf = self->m_lineBuf;
    const uint8_t tr = pDraw->ucTransparent;
    const bool hasTr = (pDraw->ucHasTransparency != 0);

    // --- Scale-to-fill path: stretch canvas → full panel ---
    if (self->m_scaleToFill) {
        int destY0 = (srcY * screenH) / canvasH;
        int destY1 = ((srcY + 1) * screenH) / canvasH;
        if (destY1 <= destY0) {
            destY1 = destY0 + 1;
        }
        if (destY0 < 0) {
            destY0 = 0;
        }
        if (destY1 > screenH) {
            destY1 = screenH;
        }
        if (destY0 >= screenH || destY1 <= 0) {
            endWriteIfNeeded();
            return;
        }

        int destX0 = (srcX0 * screenW) / canvasW;
        int destX1 = ((srcX0 + width) * screenW) / canvasW;
        if (destX1 <= destX0) {
            destX1 = destX0 + 1;
        }
        if (destX0 < 0) {
            destX0 = 0;
        }
        if (destX1 > screenW) {
            destX1 = screenW;
        }
        int destW = destX1 - destX0;
        if (destW <= 0) {
            endWriteIfNeeded();
            return;
        }
        if (destW > static_cast<int>(lineBuf.size())) {
            destW = static_cast<int>(lineBuf.size());
            destX1 = destX0 + destW;
        }

        // Build one scaled scanline (nearest neighbour)
        for (int dx = 0; dx < destW; dx++) {
            const int sx = ((destX0 + dx) * canvasW) / screenW;
            const int si = sx - srcX0;
            if (si < 0 || si >= width) {
                lineBuf[static_cast<size_t>(dx)] = 0;  // black padding
                continue;
            }
            const uint8_t idx = src[si];
            if (hasTr && idx == tr) {
                lineBuf[static_cast<size_t>(dx)] = 0xFFFF;  // marker: transparent
            } else {
                lineBuf[static_cast<size_t>(dx)] = palette[idx];
            }
        }

        for (int dy = destY0; dy < destY1; dy++) {
            if (hasTr) {
                int i = 0;
                while (i < destW) {
                    while (i < destW && lineBuf[static_cast<size_t>(i)] == 0xFFFF) {
                        i++;
                    }
                    if (i >= destW) {
                        break;
                    }
                    int run = 0;
                    // Temporary buffer for opaque run (reuse high half of line... or inline write)
                    // Write run directly from lineBuf skip markers by packing into start of row
                    // Simple: emit contiguous opaque pixels from lineBuf
                    // lineBuf already holds scaled pixels; pack opaque run into front of run zone
                    // using a tiny stack buffer (max 240 px)
                    uint16_t runBuf[240];
                    while (i + run < destW && run < 240 &&
                           lineBuf[static_cast<size_t>(i + run)] != 0xFFFF) {
                        runBuf[run] = lineBuf[static_cast<size_t>(i + run)];
                        run++;
                    }
                    if (run > 0) {
                        tft->writeAddrWindow(static_cast<int16_t>(destX0 + i), static_cast<int16_t>(dy),
                                             static_cast<uint16_t>(run), 1);
                        tft->writePixels(runBuf, static_cast<uint32_t>(run));
                    }
                    i += run;
                }
            } else {
                tft->writeAddrWindow(static_cast<int16_t>(destX0), static_cast<int16_t>(dy),
                                     static_cast<uint16_t>(destW), 1);
                tft->writePixels(lineBuf.data(), static_cast<uint32_t>(destW));
            }
        }

        endWriteIfNeeded();
        return;
    }

    // --- 1:1 path (full-size GIFs) ---
    const int yPos = srcY + self->m_offsetY;
    const int xPos = srcX0 + self->m_offsetX;

    if (yPos < 0 || yPos >= screenH) {
        endWriteIfNeeded();
        return;
    }

    int x0 = xPos;
    int srcOff = 0;
    int drawW = width;
    if (x0 < 0) {
        srcOff = -x0;
        drawW += x0;
        x0 = 0;
    }
    if (x0 + drawW > screenW) {
        drawW = screenW - x0;
    }
    if (drawW <= 0) {
        endWriteIfNeeded();
        return;
    }
    if (drawW > static_cast<int>(lineBuf.size())) {
        drawW = static_cast<int>(lineBuf.size());
    }

    if (hasTr) {
        int i = 0;
        while (i < drawW) {
            while (i < drawW && src[srcOff + i] == tr) {
                i++;
            }
            if (i >= drawW) {
                break;
            }
            int run = 0;
            while (i + run < drawW && src[srcOff + i + run] != tr) {
                lineBuf[static_cast<size_t>(run)] = palette[src[srcOff + i + run]];
                run++;
            }
            tft->writeAddrWindow(static_cast<int16_t>(x0 + i), static_cast<int16_t>(yPos),
                                 static_cast<uint16_t>(run), 1);
            tft->writePixels(lineBuf.data(), static_cast<uint32_t>(run));
            i += run;
        }
    } else {
        for (int i = 0; i < drawW; i++) {
            lineBuf[static_cast<size_t>(i)] = palette[src[srcOff + i]];
        }
        tft->writeAddrWindow(static_cast<int16_t>(x0), static_cast<int16_t>(yPos),
                             static_cast<uint16_t>(drawW), 1);
        tft->writePixels(lineBuf.data(), static_cast<uint32_t>(drawW));
    }

    endWriteIfNeeded();
}

auto Gif::playOne(const String& path) -> bool {
    setError("");
    if (!begin()) {
        setError("begin failed");
        return false;
    }

    // Ensure clean state before open
    m_gif.close();
    if (m_fileInUse) {
        if (m_file) {
            m_file.close();
        }
        m_fileInUse = false;
    }

    m_offsetX = 0;
    m_offsetY = 0;
    m_layoutReady = false;
    m_scaleToFill = false;
    m_inFrameWrite = false;
    m_canvasW = 0;
    m_canvasH = 0;

    m_gif.begin(GIF_PALETTE_RGB565_LE);
    EspClass::wdtFeed();

    if (m_gif.open(path.c_str(), gifOpenFile, gifCloseFile, gifReadFile, gifSeekFile, gifDraw) <= 0) {
        setError("open failed");
        m_playing = false;
        return false;
    }
    EspClass::wdtFeed();

    m_canvasW = m_gif.getCanvasWidth();
    m_canvasH = m_gif.getCanvasHeight();
    if (m_canvasW <= 0 || m_canvasH <= 0 || m_canvasW > 240 || m_canvasH > 240) {
        m_gif.close();
        setError("bad canvas size");
        m_playing = false;
        return false;
    }

    m_currentPath = path;
    m_stopRequested = false;
    m_playing = true;
    m_targetMs = 0;
    m_lastFrameMs = millis();
    m_startMs = millis();
    m_frameCount = 0;
    setError("ok");
    return true;
}

auto Gif::update() -> void {
    if (!m_playing || !m_inited) {
        return;
    }

    if (m_stopRequested) {
        m_gif.close();
        m_playing = false;
        m_stopRequested = false;
        return;
    }

    const uint32_t now = millis();
    if (m_targetMs > 0 && (now - m_lastFrameMs) < m_targetMs) {
        return;
    }

    int delayMs = 0;
    EspClass::wdtFeed();
    const int result = m_gif.playFrame(false, &delayMs, nullptr);
    m_frameCount++;
    m_lastFrameMs = now;
    yield();
    EspClass::wdtFeed();

    if (result <= 0) {
        // End of animation or decode error
        if (m_loopEnabled && !m_stopRequested && !m_currentPath.isEmpty()) {
            m_gif.close();
            EspClass::wdtFeed();
            if (m_gif.open(m_currentPath.c_str(), gifOpenFile, gifCloseFile, gifReadFile, gifSeekFile,
                           gifDraw) <= 0) {
                setError("reopen failed");
                m_playing = false;
                return;
            }
            m_layoutReady = false;
            m_targetMs = 0;
            m_lastFrameMs = millis();
            m_startMs = millis();
            return;
        }
        m_gif.close();
        m_playing = false;
        setError("ended");
        return;
    }

    uint32_t target = GIF_MIN_FRAME_MS;
    if (delayMs > 0 && static_cast<uint32_t>(delayMs) > target) {
        target = static_cast<uint32_t>(delayMs);
    }
    // Cap very long delays so UI stays responsive
    if (target > 2000) {
        target = 2000;
    }
    m_targetMs = target;

    if ((millis() - m_startMs) > GIF_MAX_MS_PER_FILE) {
        m_gif.close();
        m_playing = false;
        setError("timeout");
    }
}

auto Gif::stop() -> void {
    m_stopRequested = false;
    m_gif.close();

    if (m_fileInUse && m_file) {
        m_file.close();
        m_fileInUse = false;
    }

    if (m_inFrameWrite) {
        auto* gfx = DisplayManager::getGfx();
        if (gfx != nullptr) {
            reinterpret_cast<Arduino_TFT*>(gfx)->endWrite();
        }
        m_inFrameWrite = false;
    }

    m_playing = false;
    m_loopEnabled = false;
    m_layoutReady = false;
    m_scaleToFill = false;
}

auto Gif::isPlaying() const -> bool { return m_playing; }

auto Gif::setLoopEnabled(bool enabled) -> void { m_loopEnabled = enabled; }
