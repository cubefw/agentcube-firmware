// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef SRC_DISPLAY_GIF_H
#define SRC_DISPLAY_GIF_H

#include <Arduino.h>
#include <AnimatedGIF.h>
#include <LittleFS.h>
#include <array>

class Gif {
   public:
    Gif();
    ~Gif();

    auto begin() -> bool;
    auto playOne(const String& path) -> bool;
    auto update() -> void;
    auto stop() -> void;
    auto isPlaying() const -> bool;
    auto decoderReady() const -> bool { return m_inited; }
    auto setLoopEnabled(bool enabled) -> void;
    auto frameCount() const -> int { return m_frameCount; }
    auto lastError() const -> const char* { return m_lastError; }
    auto currentPath() const -> const String& { return m_currentPath; }
    auto canvasW() const -> int { return m_canvasW; }
    auto canvasH() const -> int { return m_canvasH; }

   private:
    // Embedded decoder — no heap new() (ESP8266 free heap is often <14KB after WiFi)
    AnimatedGIF m_gif;
    bool m_inited = false;

    volatile bool m_playing = false;
    volatile bool m_loopEnabled = false;
    volatile bool m_stopRequested = false;

    uint32_t m_targetMs = 0;
    uint32_t m_lastFrameMs = 0;
    uint32_t m_startMs = 0;
    int m_frameCount = 0;
    int m_canvasW = 0;
    int m_canvasH = 0;
    int m_screenW = 240;
    int m_screenH = 240;
    /** Stretch small GIFs to fill the cube (nearest-neighbour). */
    bool m_scaleToFill = false;

    static constexpr size_t LINEBUF_MAX = 240;
    std::array<uint16_t, LINEBUF_MAX> m_lineBuf{};
    bool m_inFrameWrite = false;

    int16_t m_offsetX = 0;
    int16_t m_offsetY = 0;
    bool m_layoutReady = false;

    String m_currentPath;
    char m_lastError[48] = "";

    File m_file;
    bool m_fileInUse = false;

    static Gif* s_instance;

    void setError(const char* msg);

    static auto gifOpenFile(const char* fname, int32_t* pSize) -> void*;
    static auto gifCloseFile(void* pHandle) -> void;
    static auto gifReadFile(GIFFILE* pFile, uint8_t* pBuf, int32_t iLen) -> int32_t;
    static auto gifSeekFile(GIFFILE* pFile, int32_t iPosition) -> int32_t;
    static auto gifDraw(GIFDRAW* pDraw) -> void;
};

#endif  // SRC_DISPLAY_GIF_H
