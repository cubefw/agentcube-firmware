// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * GeekMagic Open Firmware
 * Copyright (C) 2026 Times-Z
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <Arduino.h>
#include <Logger.h>
#include <ArduinoJson.h>
#include <Updater.h>

#include "web/Webserver.h"
#include "web/Api.h"
#include "web/StreamServer.h"
#include "web/StreamProtocol.h"
#include "display/DisplayManager.h"
#include "weather/WeatherService.h"

#include "config/ConfigManager.h"
#include "wireless/WiFiManager.h"
#include "ntp/NTPClient.h"

extern ConfigManager configManager;
extern WiFiManager* wifiManager;
extern NTPClient* ntpClient;

static bool otaError = false;
static size_t otaSize = 0;
static String otaStatus;
static volatile bool otaInProgress = false;
static volatile bool otaCancelRequested = false;
static size_t otaTotal = 0;

static constexpr int OTA_TEXT_X_OFFSET = 50;
static constexpr int OTA_TEXT_Y_OFFSET = 80;
static constexpr int OTA_LOADING_Y_OFFSET = 110;

static void otaHandleStart(HTTPUpload& upload, int mode);
static void otaHandleWrite(HTTPUpload& upload);
static void otaHandleEnd(HTTPUpload& upload, int mode);
static void otaHandleAborted(HTTPUpload& upload);
void handleDeleteGif(Webserver* webserver);
void handleGifStatus(Webserver* webserver);

static constexpr int WIFI_CONNECT_TIMEOUT_MS = 15000;
static constexpr size_t NTP_CONFIG_DOC_SIZE = 512;
static constexpr int BEARER_LEN = 7;

/**
 * @brief Register API endpoints for the webserver
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
void registerApiEndpoints(Webserver* webserver) {
    Logger::info("Registering API endpoints", "API");

    // @openapi {get} /wifi/scan version=v1 group=WiFi summary="Scan available WiFi networks" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/wifi/scan", HTTP_GET, [webserver]() { handleWifiScan(webserver); });

    // @openapi {post} /wifi/connect version=v1 group=WiFi summary="Connect to a WiFi network" requiresAuth=true
    // requestBody=application/json requestBodySchema=ssid:string,password:string
    // example={"ssid":"MyNetwork","password":"password123"}
    // responses=200:application/json,400:application/json,401:application/json
    webserver->raw().on("/api/v1/wifi/connect", HTTP_POST, [webserver]() { handleWifiConnect(webserver); });

    // @openapi {get} /wifi/status version=v1 group=WiFi summary="Get WiFi connection status" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/wifi/status", HTTP_GET, [webserver]() { handleWifiStatus(webserver); });

    // @openapi {post} /ntp/sync version=v1 group=NTP summary="Trigger NTP sync" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ntp/sync", HTTP_POST, [webserver]() { handleNtpSync(webserver); });

    // @openapi {get} /ntp/status version=v1 group=NTP summary="Get NTP status" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ntp/status", HTTP_GET, [webserver]() { handleNtpStatus(webserver); });

    // @openapi {get} /ntp/config version=v1 group=NTP summary="Get NTP configuration" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ntp/config", HTTP_GET, [webserver]() { handleNtpConfigGet(webserver); });

    // @openapi {post} /ntp/config version=v1 group=NTP summary="Set NTP configuration" requiresAuth=true
    // requestBody=application/json requestBodySchema=ntp_server:string example={"ntp_server":"pool.ntp.org"}
    // responses=200:application/json,400:application/json,401:application/json
    webserver->raw().on("/api/v1/ntp/config", HTTP_POST, [webserver]() { handleNtpConfigSet(webserver); });

    // @openapi {get} /display/rotation version=v1 group=Display summary="Get display rotation" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/display/rotation", HTTP_GET, [webserver]() { handleDisplayRotationGet(webserver); });

    // @openapi {post} /display/rotation version=v1 group=Display summary="Set display rotation" requiresAuth=true
    // requestBody=application/json requestBodySchema=rotation:integer example={"rotation":4}
    // responses=200:application/json,400:application/json,401:application/json
    webserver->raw().on("/api/v1/display/rotation", HTTP_POST, [webserver]() { handleDisplayRotationSet(webserver); });

    // @openapi {post} /reboot version=v1 group=System summary="Reboot the device" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/reboot", HTTP_POST, [webserver]() { handleReboot(webserver); });

    // AgentCube draw API (HoloClawd-compatible)
    webserver->raw().on("/api/v1/draw/clear", HTTP_POST, [webserver]() { handleDrawClear(webserver); });
    webserver->raw().on("/api/v1/draw/text", HTTP_POST, [webserver]() { handleDrawText(webserver); });
    webserver->raw().on("/api/v1/draw/pixel", HTTP_POST, [webserver]() { handleDrawPixel(webserver); });
    webserver->raw().on("/api/v1/draw/line", HTTP_POST, [webserver]() { handleDrawLine(webserver); });
    webserver->raw().on("/api/v1/draw/rect", HTTP_POST, [webserver]() { handleDrawRect(webserver); });
    webserver->raw().on("/api/v1/draw/circle", HTTP_POST, [webserver]() { handleDrawCircle(webserver); });
    webserver->raw().on("/api/v1/draw/triangle", HTTP_POST, [webserver]() { handleDrawTriangle(webserver); });
    webserver->raw().on("/api/v1/draw/ellipse", HTTP_POST, [webserver]() { handleDrawEllipse(webserver); });
    webserver->raw().on("/api/v1/draw/roundrect", HTTP_POST, [webserver]() { handleDrawRoundRect(webserver); });
    webserver->raw().on("/api/v1/draw/batch", HTTP_POST, [webserver]() { handleDrawBatch(webserver); });
    // RGB565 strip/frame blit (use strips on ESP8266 — full 240x240 may OOM)
    webserver->raw().on("/api/v1/draw/frame", HTTP_POST, [webserver]() { handleDrawFrame(webserver); });

    // ACSP binary stream discovery / stats
    webserver->raw().on("/api/v1/stream/info", HTTP_GET, [webserver]() { handleStreamInfo(webserver); });

    // Weather / city for home screen
    webserver->raw().on("/api/v1/weather/config", HTTP_GET, [webserver]() { handleWeatherConfigGet(webserver); });
    webserver->raw().on("/api/v1/weather/config", HTTP_POST, [webserver]() { handleWeatherConfigSet(webserver); });
    webserver->raw().on("/api/v1/weather/status", HTTP_GET, [webserver]() { handleWeatherStatus(webserver); });

    // @openapi {post} /ota/fw version=v1 group=OTA summary="Upload firmware (OTA)" requiresAuth=true
    // requestBody=multipart/form-data responses=200:application/json,401:application/json
    webserver->raw().on(
        "/api/v1/ota/fw", HTTP_POST, [webserver]() { handleOtaFinished(webserver); },
        [webserver]() { handleOtaUpload(webserver, U_FLASH); });

    // @openapi {post} /ota/fs version=v1 group=OTA summary="Upload filesystem (OTA)" requiresAuth=true
    // requestBody=multipart/form-data responses=200:application/json,401:application/json
    webserver->raw().on(
        "/api/v1/ota/fs", HTTP_POST, [webserver]() { handleOtaFinished(webserver); },
        [webserver]() { handleOtaUpload(webserver, U_FS); });

    // @openapi {get} /ota/status version=v1 group=OTA summary="Get OTA status" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ota/status", HTTP_GET, [webserver]() { handleOtaStatus(webserver); });

    // @openapi {post} /ota/cancel version=v1 group=OTA summary="Cancel OTA" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ota/cancel", HTTP_POST, [webserver]() { handleOtaCancel(webserver); });

    // @openapi {post} /gif version=v1 group=GIF summary="Upload a GIF" requiresAuth=true
    // requestBody=multipart/form-data responses=200:application/json,401:application/json
    webserver->raw().on(
        "/api/v1/gif", HTTP_POST, [webserver]() { handleGifUpload(webserver); },
        [webserver]() { handleGifUpload(webserver); });

    // @openapi {post} /gif/play version=v1 group=GIF summary="Play a GIF by name" requiresAuth=true
    // requestBody=application/json requestBodySchema=name:string example={"name":"animation.gif"}
    // responses=200:application/json,400:application/json,401:application/json,404:application/json
    webserver->raw().on("/api/v1/gif/play", HTTP_POST, [webserver]() { handlePlayGif(webserver); });

    // @openapi {post} /gif/stop version=v1 group=GIF summary="Stop GIF playback" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/gif/stop", HTTP_POST, [webserver]() { handleStopGif(webserver); });
    webserver->raw().on("/api/v1/gif/status", HTTP_GET, [webserver]() { handleGifStatus(webserver); });

    // @openapi {delete} /gif version=v1 group=GIF summary="Delete a GIF by name" requiresAuth=true
    // requestBody=application/json requestBodySchema=name:string example={"name":"animation.gif"}
    // responses=200:application/json,400:application/json,401:application/json,404:application/json
    webserver->raw().on("/api/v1/gif", HTTP_DELETE, [webserver]() { handleDeleteGif(webserver); });

    // @openapi {get} /gif version=v1 group=GIF summary="List GIFs" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/gif", HTTP_GET, [webserver]() { handleListGifs(webserver); });
    webserver->raw().on("/api/v1/gif/rename", HTTP_POST, [webserver]() { handleRenameGif(webserver); });

    // @openapi {get} /token/check version=v1 group=Authentication summary="Check bearer token validity"
    // requiresAuth=true responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/token/check", HTTP_GET, [webserver]() { handleTokenCheck(webserver); });

    // @openapi {post} /token/save version=v1 group=Authentication summary="Save a new bearer token" requiresAuth=true
    // requestBody=application/json requestBodySchema=token:string example={"token":"your_secure_token_value"}
    // responses=200:application/json,401:application/json,400:application/json
    webserver->raw().on("/api/v1/token/save", HTTP_POST, [webserver]() { handleTokenSave(webserver); });

    // @openapi {get} /logs version=v1 group=System summary="Get recent logs" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/logs", HTTP_GET, [webserver]() { handleLogsGet(webserver); });

    // @openapi {get} /logs/download version=v1 group=System summary="Download logs as text file" requiresAuth=true
    // responses=200:text/plain,401:application/json
    webserver->raw().on("/api/v1/logs/download", HTTP_GET, [webserver]() { handleLogsDownload(webserver); });

    // @openapi {post} /logs/clear version=v1 group=System summary="Clear log buffer" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/logs/clear", HTTP_POST, [webserver]() { handleLogsClear(webserver); });

    webserver->raw().onNotFound([webserver]() {
        if (webserver->raw().method() == HTTP_OPTIONS) {
            setCorsHeaders(webserver);
            webserver->raw().send(HTTP_CODE_OK);
        }
    });
}

/**
 * @brief Set CORS headers for API responses
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
void setCorsHeaders(Webserver* webserver) {
    webserver->raw().sendHeader("Access-Control-Allow-Origin", "*");
    webserver->raw().sendHeader("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
    webserver->raw().sendHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    webserver->raw().sendHeader("Access-Control-Max-Age", "3600");
}

/**
 * @brief Validate bearer token from Authorization header
 * @param webserver Pointer to the Webserver instance
 *
 * @return true if token is valid false otherwise
 */
static auto validateBearerToken(Webserver* webserver) -> bool {
    // AgentCube: open LAN API (HoloClawd-style). Token optional later.
    (void)webserver;
    return true;
}

/**
 * @brief Enforce bearer token check and send 401 response if invalid
 * @param webserver Pointer to the Webserver instance
 *
 * @return true if token is valid false otherwise
 */
static auto requireBearerToken(Webserver* webserver) -> bool {
    if (validateBearerToken(webserver)) {
        return true;
    }

    JsonDocument doc;
    doc["status"] = "error";
    doc["message"] = "Invalid or missing token";

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_UNAUTHORIZED, "application/json", json);

    Logger::warn(("Unauthorized request from " + webserver->raw().client().remoteIP().toString()).c_str(), "API");

    return false;
}

/**
 * @brief Check if bearer token is valid
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
void handleTokenCheck(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;
    doc["status"] = "ok";
    doc["message"] = "Token is valid";

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Save a new bearer token
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
void handleTokenSave(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    if (!webserver->raw().hasArg("plain") || webserver->raw().arg("plain").length() == 0) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Missing JSON body";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);

        return;
    }

    String body = webserver->raw().arg("plain");
    JsonDocument ddoc;
    DeserializationError err = deserializeJson(ddoc, body);

    if (err) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Invalid JSON";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);

        Logger::warn("Attempt to save API token with invalid JSON", "API");

        return;
    }

    const char* newToken = ddoc["token"] | "";

    if (strlen(newToken) == 0) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "token field is required";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);

        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);

        Logger::warn("Attempt to save empty API token", "API");
        return;
    }

    configManager.setApiToken(newToken);
    configManager.save();

    JsonDocument doc;
    doc["status"] = "ok";
    doc["message"] = "Token saved successfully";

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);

    Logger::info("API token updated", "API");
}

/**
 * @brief OTA status endpoint
 */
void handleOtaStatus(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;
    doc["inProgress"] = otaInProgress;
    doc["bytesWritten"] = otaSize;
    doc["totalBytes"] = otaTotal;
    doc["error"] = otaError;
    doc["message"] = otaStatus;

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief OTA cancel endpoint
 */
void handleOtaCancel(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    otaCancelRequested = true;
    otaStatus = "Cancel requested";

    JsonDocument doc;
    doc["status"] = "cancelling";
    doc["message"] = "Cancel request received";

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief List GIF files and FS info
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
static auto gifBaseName(String name) -> String {
    name.replace("\\", "/");
    const int slash = name.lastIndexOf('/');
    if (slash >= 0) {
        name = name.substring(slash + 1);
    }
    return name;
}

static auto gifResolvePath(const String& baseName) -> String {
    String p1 = String("/gif/") + baseName;
    String p2 = String("/gifs/") + baseName;
    if (LittleFS.exists(p1)) {
        return p1;
    }
    if (LittleFS.exists(p2)) {
        return p2;
    }
    return String();
}

void handleListGifs(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;
    JsonArray files = doc["files"].to<JsonArray>();

    size_t fsUsed = 0;
    size_t fsTotal = 0;
    size_t gifBytes = 0;
    int gifCount = 0;

    if (LittleFS.begin()) {
        // Prefer /gif; also scan /gifs for legacy
        const char* dirs[] = {"/gif", "/gifs"};
        for (const char* dpath : dirs) {
            Dir dir = LittleFS.openDir(dpath);
            while (dir.next()) {
                String name = dir.fileName();
                if (!(name.endsWith(".gif") || name.endsWith(".GIF"))) {
                    continue;
                }
                String base = gifBaseName(name);
                // de-dupe by basename
                bool exists = false;
                for (JsonObject f : files) {
                    if (String(f["name"] | "") == base) {
                        exists = true;
                        break;
                    }
                }
                if (exists) {
                    continue;
                }
                JsonObject fileObj = files.add<JsonObject>();
                fileObj["name"] = base;
                fileObj["size"] = dir.fileSize();
                fileObj["path"] = String(dpath) + "/" + base;
                gifBytes += dir.fileSize();
                gifCount++;
            }
        }

        FSInfo fs_info;
        if (LittleFS.info(fs_info)) {
            fsTotal = fs_info.totalBytes;
            fsUsed = fs_info.usedBytes;
        }
    }

    const size_t freeBytes = fsTotal > fsUsed ? fsTotal - fsUsed : 0;
    doc["count"] = gifCount;
    doc["gifBytes"] = gifBytes;
    doc["usedBytes"] = fsUsed;
    doc["totalBytes"] = fsTotal;
    doc["freeBytes"] = freeBytes;
    doc["usedPercent"] = fsTotal > 0 ? static_cast<int>((fsUsed * 100) / fsTotal) : 0;

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Handle GIF upload start
 * @param currentFilename The current filename being uploaded
 * @param gifFile Reference to the File object for the GIF
 * @param uploadError Reference to the upload error flag
 *
 * @return void
 */
void handleGifUploadStart(const String& currentFilename, File& gifFile, bool& uploadError) {
    uploadError = false;
    Logger::info((String("UPLOAD_FILE_START for: ") + currentFilename).c_str(), "API::GIF");

    if (!LittleFS.exists("/gif")) {
        Logger::info("/gif directory does not exist, creating...", "API::GIF");
        if (!LittleFS.mkdir("/gif")) {
            Logger::error("Failed to create /gif directory!", "API::GIF");
        }
    }

    gifFile = LittleFS.open(currentFilename, "w");
    if (!gifFile) {
        uploadError = true;
        Logger::error((String("Impossible to open file: ") + currentFilename).c_str(), "API::GIF");
        Logger::error("GIF UPLOAD Failed to open file", "API::GIF");
    } else {
        Logger::info("File opened successfully for writing.", "API::GIF");
    }
}

/**
 * @brief Handle GIF upload write
 * @param upload Reference to the HTTPUpload object
 * @param gifFile Reference to the File object for the GIF
 * @param uploadError Reference to the upload error flag
 *
 * @return void
 */
void handleGifUploadWrite(HTTPUpload& upload, File& gifFile, bool& uploadError) {
    if (!uploadError && gifFile) {
        size_t total = 0;

        while (total < upload.currentSize) {
            size_t remaining = upload.currentSize - total;
            int toWrite = static_cast<int>(remaining > static_cast<size_t>(INT_MAX) ? INT_MAX : remaining);
            size_t written = gifFile.write(upload.buf + total, toWrite);

            if (written == 0) {
                Logger::error("Write returned 0 bytes!", "API::GIF");
                uploadError = true;
                break;
            }

            total += written;
        }
    } else {
        Logger::error("Cannot write, file not open or previous error", "API::GIF");
    }
}

/**
 * @brief Handle GIF upload end
 * @param currentFilename The current filename being uploaded
 * @param gifFile Reference to the File object for the GIF
 *
 * @return void
 */
void handleGifUploadEnd(const String& currentFilename, File& gifFile) {
    if (gifFile) {
        gifFile.close();
    }

    Logger::info((String("Gif upload end: ") + currentFilename).c_str(), "API::GIF");
}

/**
 * @brief Handle GIF upload aborted
 * @param currentFilename The current filename being uploaded
 * @param gifFile Reference to the File object for the GIF
 * @param uploadError Reference to the upload error flag
 *
 * @return void
 */
void handleGifUploadAborted(const String& currentFilename, File& gifFile, bool& uploadError) {
    Logger::warn("UPLOAD_FILE_ABORTED", "API::GIF");

    if (gifFile) {
        gifFile.close();

        Logger::warn("File closed after abort", "API::GIF");
    }

    if (!currentFilename.isEmpty()) {
        if (LittleFS.remove(currentFilename)) {
            Logger::warn((String("Removed incomplete file: ") + currentFilename).c_str(), "API::GIF");
        } else {
            Logger::error((String("Failed to remove incomplete file: ") + currentFilename).c_str(), "API::GIF");
        }
    }

    uploadError = true;
}

/**
 * @brief Send GIF upload result
 * @param webserver Pointer to the Webserver instance
 * @param currentFilename The current filename being uploaded
 * @param uploadError The upload error flag
 *
 * @return void
 */
void sendGifUploadResult(Webserver* webserver, const String& currentFilename, bool uploadError) {
    JsonDocument doc;

    if (uploadError) {
        doc["status"] = "error";
        doc["message"] = "Error during GIF upload";

        Logger::error("GIF UPLOAD Error during upload", "API::GIF");
    } else {
        doc["status"] = "success";
        doc["message"] = "GIF uploaded successfully";
        doc["filename"] = currentFilename;

        Logger::info((String("Gif upload success, filename: ") + currentFilename).c_str(), "API::GIF");
    }

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Handle GIF upload
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
void handleGifUpload(Webserver* webserver) {
    HTTPUpload& upload = webserver->raw().upload();
    static File gifFile;
    static bool uploadError = false;

    if (upload.status == UPLOAD_FILE_START && !validateBearerToken(webserver)) {
        uploadError = true;
        JsonDocument doc;

        doc["status"] = "error";
        doc["message"] = "Invalid or missing token";

        String json;
        serializeJson(doc, json);
        setCorsHeaders(webserver);

        webserver->raw().send(HTTP_CODE_UNAUTHORIZED, "application/json", json);

        return;
    }

    String filename = upload.filename;
    filename.replace("\\", "/");
    filename = filename.substring(filename.lastIndexOf('/') + 1);
    String currentFilename = "/gif/" + filename;

    switch (upload.status) {
        case UPLOAD_FILE_START:
            handleGifUploadStart(currentFilename, gifFile, uploadError);
            break;
        case UPLOAD_FILE_WRITE:
            handleGifUploadWrite(upload, gifFile, uploadError);
            break;
        case UPLOAD_FILE_END:
            handleGifUploadEnd(currentFilename, gifFile);
            break;
        case UPLOAD_FILE_ABORTED:
            handleGifUploadAborted(currentFilename, gifFile, uploadError);
            break;
        default:
            Logger::warn("Unknown upload status.", "API::GIF");
            break;
    }

    if (upload.status == UPLOAD_FILE_END || upload.status == UPLOAD_FILE_ABORTED) {
        sendGifUploadResult(webserver, currentFilename, uploadError);
    }
}

/**
 * @brief Reboot endpoint
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
void handleReboot(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;
    int constexpr rebootDelayMs = 1000;

    doc["status"] = "rebooting";
    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);

    delay(rebootDelayMs);
    ESP.restart();  // NOLINT(readability-static-accessed-through-instance)
}

/**
 * @brief Manual NTP sync trigger endpoint
 */
void handleNtpSync(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;

    if (ntpClient == nullptr) {
        doc["status"] = "error";
        doc["message"] = "NTP client not initialized";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", json);

        return;
    }

    bool syncOk = ntpClient->syncNow();
    doc["status"] = syncOk ? "ok" : "error";
    doc["lastStatus"] = ntpClient->lastStatus();
    doc["lastSyncTime"] = ntpClient->lastSyncTime();

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Return NTP status
 */
void handleNtpStatus(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;

    if (ntpClient == nullptr) {
        doc["status"] = "error";
        doc["message"] = "NTP client not initialized";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", json);
        return;
    }

    doc["lastOk"] = ntpClient->lastSyncOk();
    doc["lastStatus"] = ntpClient->lastStatus();
    doc["lastSyncTime"] = ntpClient->lastSyncTime();

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Get NTP configuration
 */
void handleNtpConfigGet(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;
    doc["ntp_server"] = configManager.getNtpServer();

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Set NTP configuration
 */
void handleNtpConfigSet(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    if (!webserver->raw().hasArg("plain") || webserver->raw().arg("plain").length() == 0) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Missing JSON body";

        String json;

        serializeJson(doc, json);
        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);

        return;
    }

    String body = webserver->raw().arg("plain");
    JsonDocument ddoc;
    DeserializationError err = deserializeJson(ddoc, body);

    if (err) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Invalid JSON";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);

        return;
    }

    const char* server = ddoc["ntp_server"] | "";

    if (strlen(server) == 0) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "ntp_server missing";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);

        return;
    }

    configManager.setNtpServer(server);

    if (!configManager.save()) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Failed to save config";

        String json;

        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", json);

        return;
    }

    // optionally trigger a sync
    if (ntpClient != nullptr) {
        ntpClient->syncNow();
    }

    JsonDocument doc;
    doc["status"] = "ok";
    doc["ntp_server"] = server;
    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Get display rotation configuration
 */
void handleDisplayRotationGet(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;
    doc["rotation"] = configManager.getLCDRotationSafe();

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Set display rotation configuration
 */
void handleDisplayRotationSet(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    if (!webserver->raw().hasArg("plain") || webserver->raw().arg("plain").length() == 0) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Missing JSON body";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);

        return;
    }

    String body = webserver->raw().arg("plain");
    JsonDocument ddoc;
    DeserializationError err = deserializeJson(ddoc, body);

    if (err || !ddoc["rotation"].is<int>()) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Invalid JSON or missing rotation";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);

        return;
    }

    int rotation = ddoc["rotation"].as<int>();
    const int rotation_range_min = 0;
    const int rotation_range_max = 7;

    if (rotation < rotation_range_min || rotation > rotation_range_max) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] =
            "rotation must be between " + String(rotation_range_min) + " and " + String(rotation_range_max);

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);

        return;
    }

    auto newRotation = static_cast<uint8_t>(rotation);
    configManager.setLCDRotation(newRotation);
    String currentIP = "unknown";

    if (wifiManager != nullptr) {
        currentIP = wifiManager->getIP().toString();
    }

    DisplayManager::setRotation(newRotation, currentIP);

    if (!configManager.save()) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Failed to save config";

        String json;
        serializeJson(doc, json);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", json);

        return;
    }

    JsonDocument doc;
    doc["status"] = "ok";
    doc["rotation"] = newRotation;

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);

    Logger::info(("Display rotation updated to " + String(newRotation)).c_str(), "API");
}

/**
 * @brief Handle OTA upload
 * @param webserver Pointer to the Webserver instance
 * @param mode Update mode U_FLASH U_FS
 *
 * @return void
 */
void handleOtaUpload(Webserver* webserver, int mode) {
    HTTPUpload& upload = webserver->raw().upload();

    if (upload.status == UPLOAD_FILE_START && !validateBearerToken(webserver)) {
        otaError = true;
        otaStatus = "Unauthorized";

        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Invalid or missing token";

        String json;

        serializeJson(doc, json);
        setCorsHeaders(webserver);

        webserver->raw().send(HTTP_CODE_UNAUTHORIZED, "application/json", json);

        return;
    }

    switch (upload.status) {
        case UPLOAD_FILE_START:
            otaHandleStart(upload, mode);
            break;
        case UPLOAD_FILE_WRITE:
            otaHandleWrite(upload);
            break;
        case UPLOAD_FILE_END:
            otaHandleEnd(upload, mode);
            break;
        case UPLOAD_FILE_ABORTED:
            otaHandleAborted(upload);
            break;
        default:
            break;
    }
}

/**
 * @brief Handle OTA finished
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
void handleOtaFinished(Webserver* webserver) {
    if (!validateBearerToken(webserver)) {
        JsonDocument doc;
        doc["status"] = "error";
        doc["message"] = "Invalid or missing token";

        String json;
        serializeJson(doc, json);
        setCorsHeaders(webserver);

        webserver->raw().send(HTTP_CODE_UNAUTHORIZED, "application/json", json);

        return;
    }

    JsonDocument doc;
    int constexpr rebootDelayMs = 5000;

    doc["status"] = "Upload successful";
    doc["message"] = otaStatus;

    if (otaError) {
        doc["status"] = "Error";
    }

    otaInProgress = false;
    otaCancelRequested = false;

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);

    if (!otaError) {
        delay(rebootDelayMs);
        ESP.restart();  // NOLINT(readability-static-accessed-through-instance)
    }
}

/**
 * @brief Play a GIF from LittleFS full screen
 *
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
void handlePlayGif(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    String body = webserver->raw().arg("plain");
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);

    if (err) {
        JsonDocument resp;

        resp["status"] = "error";
        resp["message"] = "invalid json";

        String jsonOut;

        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", jsonOut);

        return;
    }

    const char* name = doc["name"];
    if (name == nullptr || strlen(name) == 0) {
        JsonDocument resp;
        resp["status"] = "error";
        resp["message"] = "missing name";

        String jsonOut;
        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", jsonOut);

        return;
    }

    String filename(name);
    filename.replace("\\", "/");
    filename = filename.substring(filename.lastIndexOf('/') + 1);

    String path1 = String("/gifs/") + filename;
    String path2 = String("/gif/") + filename;
    String foundPath;

    if (LittleFS.exists(path1)) {
        foundPath = path1;
    } else if (LittleFS.exists(path2)) {
        foundPath = path2;
    } else {
        JsonDocument resp;

        resp["status"] = "error";
        resp["message"] = "file not found";

        String jsonOut;
        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_NOT_FOUND, "application/json", jsonOut);

        return;
    }

    // Non-blocking: queue play; decode starts in main loop after HTTP closes
    DisplayManager::requestPlayGif(foundPath);

    JsonDocument resp;
    resp["status"] = "queued";
    resp["file"] = foundPath;
    resp["heap"] = static_cast<int>(ESP.getFreeHeap());
    resp["maxblk"] = static_cast<int>(ESP.getMaxFreeBlockSize());
    resp["playing"] = DisplayManager::isGifPlaying();
    resp["last_error"] = DisplayManager::gifLastError();
    resp["message"] = "playback starts after HTTP response";

    String jsonOut;
    serializeJson(resp, jsonOut);

    setCorsHeaders(webserver);
    webserver->raw().sendHeader("Connection", "close");
    webserver->raw().send(HTTP_CODE_OK, "application/json", jsonOut);
    webserver->raw().client().flush();
    webserver->raw().client().stop();
}

/**
 * @brief Stop currently playing GIF
 */
void handleStopGif(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument resp;

    const bool stopped = DisplayManager::stopGif();
    // API stop: blank panel (stopGif no longer clears — avoids ACSP frame flash)
    DisplayManager::clearScreen();

    resp["status"] = stopped ? "stopped" : "error";

    String jsonOut;
    serializeJson(resp, jsonOut);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", jsonOut);
}

void handleGifStatus(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument resp;
    resp["playing"] = DisplayManager::isGifPlaying();
    resp["frames"] = DisplayManager::gifFrameCount();
    resp["path"] = DisplayManager::gifCurrentPath();
    resp["error"] = DisplayManager::gifLastError();
    resp["heap"] = static_cast<int>(ESP.getFreeHeap());
    resp["maxblk"] = static_cast<int>(ESP.getMaxFreeBlockSize());
    String jsonOut;
    serializeJson(resp, jsonOut);
    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", jsonOut);
}

/**
 * @brief Delete a GIF file from storage
 */
void handleDeleteGif(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    String body = webserver->raw().arg("plain");
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);

    if (err) {
        JsonDocument resp;
        resp["status"] = "error";
        resp["message"] = "invalid json";

        String jsonOut;

        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", jsonOut);

        return;
    }

    const char* name = doc["name"];
    if (name == nullptr || strlen(name) == 0) {
        JsonDocument resp;
        resp["status"] = "error";
        resp["message"] = "missing name";

        String jsonOut;

        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", jsonOut);

        return;
    }

    String filename = gifBaseName(String(name));
    String path = gifResolvePath(filename);

    if (path.isEmpty()) {
        JsonDocument resp;
        resp["status"] = "error";
        resp["message"] = "file not found";

        String jsonOut;

        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_NOT_FOUND, "application/json", jsonOut);

        return;
    }

    if (LittleFS.remove(path)) {
        JsonDocument resp;
        resp["status"] = "success";
        resp["message"] = "file removed";
        resp["file"] = path;

        String jsonOut;
        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_OK, "application/json", jsonOut);

        Logger::info((String("Removed file: ") + path).c_str(), "API::GIF");
    } else {
        JsonDocument resp;
        resp["status"] = "error";
        resp["message"] = "failed to remove file";

        String jsonOut;
        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", jsonOut);

        Logger::error((String("Failed to remove file: ") + path).c_str(), "API::GIF");
    }
}


void handleRenameGif(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    String body = webserver->raw().arg("plain");
    JsonDocument doc;
    if (deserializeJson(doc, body)) {
        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json",
                              "{\"status\":\"error\",\"message\":\"invalid json\"}");
        return;
    }

    const char* fromC = doc["from"] | doc["name"] | "";
    const char* toC = doc["to"] | doc["new_name"] | "";
    if (fromC[0] == '\0' || toC[0] == '\0') {
        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json",
                              "{\"status\":\"error\",\"message\":\"from and to required\"}");
        return;
    }

    String fromName = gifBaseName(String(fromC));
    String toName = gifBaseName(String(toC));
    if (!toName.endsWith(".gif") && !toName.endsWith(".GIF")) {
        toName += ".gif";
    }

    // sanitize: no path tricks
    if (fromName.indexOf("..") >= 0 || toName.indexOf("..") >= 0 || toName.indexOf('/') >= 0) {
        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json",
                              "{\"status\":\"error\",\"message\":\"invalid name\"}");
        return;
    }

    String fromPath = gifResolvePath(fromName);
    if (fromPath.isEmpty()) {
        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_NOT_FOUND, "application/json",
                              "{\"status\":\"error\",\"message\":\"source not found\"}");
        return;
    }

    // keep same directory as source
    String dir = "/gif";
    if (fromPath.startsWith("/gifs/")) {
        dir = "/gifs";
    }
    String toPath = dir + "/" + toName;

    if (fromPath == toPath) {
        JsonDocument resp;
        resp["status"] = "ok";
        resp["message"] = "unchanged";
        resp["file"] = toPath;
        String json;
        serializeJson(resp, json);
        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_OK, "application/json", json);
        return;
    }

    if (LittleFS.exists(toPath)) {
        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json",
                              "{\"status\":\"error\",\"message\":\"target exists\"}");
        return;
    }

    // LittleFS rename = copy + remove if rename not available
    bool ok = false;
#if defined(FS_HAS_RENAME) || 1
    // ESP8266 LittleFS has rename in recent cores
    ok = LittleFS.rename(fromPath, toPath);
#endif
    if (!ok) {
        File src = LittleFS.open(fromPath, "r");
        File dst = LittleFS.open(toPath, "w");
        if (src && dst) {
            uint8_t buf[512];
            while (src.available()) {
                int n = src.read(buf, sizeof(buf));
                if (n <= 0) break;
                dst.write(buf, n);
                yield();
            }
            src.close();
            dst.close();
            LittleFS.remove(fromPath);
            ok = LittleFS.exists(toPath);
        } else {
            if (src) src.close();
            if (dst) {
                dst.close();
                LittleFS.remove(toPath);
            }
        }
    }

    JsonDocument resp;
    if (ok) {
        resp["status"] = "ok";
        resp["message"] = "renamed";
        resp["from"] = fromPath;
        resp["to"] = toPath;
        Logger::info((String("Renamed GIF ") + fromPath + " -> " + toPath).c_str(), "API::GIF");
    } else {
        resp["status"] = "error";
        resp["message"] = "rename failed";
    }
    String json;
    serializeJson(resp, json);
    setCorsHeaders(webserver);
    webserver->raw().send(ok ? HTTP_CODE_OK : HTTP_CODE_INTERNAL_ERROR, "application/json", json);
}


/**
 * @brief Handle WiFi scan
 */
void handleWifiScan(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;
    JsonArray networks = doc["networks"].to<JsonArray>();

    if (wifiManager != nullptr) {
        WiFiManager::scanNetworks(networks);
    }

    String out;
    serializeJson(doc["networks"], out);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", out);
}

/**
 * @brief Handle WiFi connect request
 */
void handleWifiConnect(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    String body = webserver->raw().arg("plain");
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);

    if (err) {
        JsonDocument resp;

        resp["status"] = "error";
        resp["message"] = "invalid json";

        String jsonOut;
        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", jsonOut);

        return;
    }

    const char* ssid = doc["ssid"] | "";
    const char* password = doc["password"] | "";

    if (strlen(ssid) == 0) {
        JsonDocument resp;

        resp["status"] = "error";
        resp["message"] = "missing ssid";

        String jsonOut;

        serializeJson(resp, jsonOut);

        setCorsHeaders(webserver);
        webserver->raw().send(HTTP_CODE_INTERNAL_ERROR, "application/json", jsonOut);

        return;
    }

    bool connectOk = false;
    if (wifiManager != nullptr) {
        connectOk = wifiManager->connectToNetwork(ssid, password, WIFI_CONNECT_TIMEOUT_MS);
    }

    JsonDocument resp;

    resp["status"] = connectOk ? "connected" : "error";
    resp["ssid"] = ssid;

    if (connectOk) {
        resp["ip"] = wifiManager->getIP().toString();
        configManager.setWiFi(ssid, password);
        configManager.save();
    }

    if (!connectOk) {
        resp["message"] = "failed to connect";
    }

    String jsonOut;
    serializeJson(resp, jsonOut);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", jsonOut);
}

/**
 * @brief WiFi status
 */
void handleWifiStatus(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument resp;

    bool connected = (wifiManager != nullptr) && WiFiManager::isConnected();

    resp["connected"] = connected;
    resp["ssid"] = connected ? WiFiManager::getConnectedSSID() : "";
    resp["ip"] = connected ? wifiManager->getIP().toString() : "";

    String jsonOut;
    serializeJson(resp, jsonOut);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", jsonOut);
}

/**
 * @brief Handle OTA start
 *
 * @param upload Reference to the HTTPUpload object
 * @param mode Update mode U_FLASH or U_FS
 *
 * @return void
 */
static void otaHandleStart(HTTPUpload& upload, int mode) {
    Logger::info((String("OTA start: ") + upload.filename).c_str(), "API::OTA");

    otaError = false;
    otaSize = 0;
    otaStatus = "";
    otaInProgress = true;
    otaCancelRequested = false;
    otaTotal = static_cast<size_t>(upload.contentLength);

    DisplayManager::clearScreen();
    DisplayManager::drawTextWrapped(OTA_TEXT_X_OFFSET, OTA_TEXT_Y_OFFSET, "Uploading...", 2, LCD_WHITE, LCD_BLACK,
                                    true);
    DisplayManager::drawLoadingBar(0.0F, OTA_LOADING_Y_OFFSET);

    int constexpr security_space = 0x1000;
    u_int constexpr bin_mask = 0xFFFFF000;

    FSInfo fs_info;
    LittleFS.info(fs_info);
    size_t fsSize = fs_info.totalBytes;
    size_t maxSketchSpace =
        (ESP.getFreeSketchSpace() - security_space) &  // NOLINT(readability-static-accessed-through-instance)
        bin_mask;
    size_t place = (mode == U_FS) ? fsSize : maxSketchSpace;

    if (!Update.begin(place, mode)) {
        otaError = true;
        otaStatus = Update.getErrorString();
        Logger::error((String("Update.begin failed: ") + otaStatus).c_str(), "API::OTA");
    }
}

/**
 * @brief Handle OTA write
 *
 * @param upload Reference to the HTTPUpload object
 *
 * @return void
 */
static void otaHandleWrite(HTTPUpload& upload) {
    if (!otaError) {
        if (otaCancelRequested) {
            Update.end();
            otaError = true;
            otaStatus = "Update canceled";
            otaInProgress = false;
            Logger::warn("OTA canceled by user", "API::OTA");

            DisplayManager::drawTextWrapped(OTA_TEXT_X_OFFSET, OTA_TEXT_Y_OFFSET, "Canceled", 2, LCD_WHITE, LCD_BLACK,
                                            true);
            DisplayManager::drawLoadingBar(0.0F, OTA_LOADING_Y_OFFSET);

            return;
        }

        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            otaError = true;
            otaStatus = Update.getErrorString();
            Logger::error((String("Write failed: ") + otaStatus).c_str(), "API::OTA");
        }

        otaSize += upload.currentSize;

        float progress = 0.0F;
        if (otaTotal > 0) {
            progress = static_cast<float>(otaSize) / static_cast<float>(otaTotal);
        }

        DisplayManager::drawLoadingBar(progress, OTA_LOADING_Y_OFFSET);
    }
}

/**
 * @brief Handle OTA end
 *
 * @param upload Reference to the HTTPUpload object
 * @param mode Update mode U_FLASH or U_FS
 *
 * @return void
 */
static void otaHandleEnd(HTTPUpload& /*upload*/, int mode) {
    if (!otaError) {
        if (Update.end(true)) {
            if (mode == U_FS) {
                Logger::info("OTA FS update complete, mounting file system...", "API::OTA");
                LittleFS.begin();
            }

            otaStatus = String("Update OK (") + String(otaSize) + " bytes)";
            Logger::info(otaStatus.c_str(), "API::OTA");

            DisplayManager::drawLoadingBar(1.0F, OTA_LOADING_Y_OFFSET);
            DisplayManager::drawTextWrapped(OTA_TEXT_X_OFFSET, OTA_TEXT_Y_OFFSET, "Success!", 2, LCD_WHITE, LCD_BLACK,
                                            true);
        } else {
            otaError = true;
            otaStatus = Update.getErrorString();
        }
    }
}

/**
 * @brief Handle OTA aborted
 *
 * @param upload Reference to the HTTPUpload object
 *
 * @return void
 */
static void otaHandleAborted(HTTPUpload& /*upload*/) {
    Update.end();
    otaError = true;
    otaStatus = "Update aborted";
    otaInProgress = false;
    otaCancelRequested = false;

    DisplayManager::drawTextWrapped(OTA_TEXT_X_OFFSET, OTA_TEXT_Y_OFFSET, "Aborted", 2, LCD_WHITE, LCD_BLACK, true);
    DisplayManager::drawLoadingBar(0.0F, OTA_LOADING_Y_OFFSET);
}

/**
 * @brief Get recent logs
 * @param webserver Pointer to the Webserver instance
 */
void handleLogsGet(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    JsonDocument doc;
    JsonArray logsArray = doc["logs"].to<JsonArray>();

    size_t count = Logger::getLogCount();
    for (size_t i = 0; i < count; i++) {
        const char* entry = Logger::getLogEntry(i);
        if (entry != nullptr) {
            logsArray.add(entry);
        }
    }

    doc["count"] = count;

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Download logs as a text file
 * @param webserver Pointer to the Webserver instance
 */
void handleLogsDownload(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    String logs = Logger::getLogsAsString();

    setCorsHeaders(webserver);
    webserver->raw().sendHeader("Content-Disposition", "attachment; filename=\"logs.log\"");
    webserver->raw().send(HTTP_CODE_OK, "text/plain", logs);
}

/**
 * @brief Clear log buffer
 * @param webserver Pointer to the Webserver instance
 */
void handleLogsClear(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    Logger::clearLogs();

    JsonDocument doc;
    doc["status"] = "ok";
    doc["message"] = "Logs cleared";

    String json;
    serializeJson(doc, json);

    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

// --- AgentCube draw API (HoloClawd-compatible) ---

static constexpr int16_t DRAW_DEFAULT_POS = 0;
static constexpr int16_t DRAW_DEFAULT_CENTER = 120;
static constexpr int16_t DRAW_DEFAULT_SIZE_SMALL = 10;
static constexpr int16_t DRAW_DEFAULT_SIZE_MEDIUM = 30;
static constexpr int16_t DRAW_DEFAULT_SIZE_LARGE = 50;
static constexpr int16_t DRAW_DEFAULT_CORNER = 5;
static constexpr int16_t DRAW_SCREEN = 240;
static constexpr uint8_t DRAW_DEFAULT_TEXT_SIZE = 2;
// ESP8266: POST body lives in a heap String + WiFi buffers. >~6KB strips OOM/reboot.
// W=240 → max H ≈ 12 (5760 bytes). Prefer H=8 in clients.
static constexpr size_t DRAW_FRAME_MAX_BYTES = 6 * 1024;

static auto hexToRgb565(String hex) -> uint16_t {
    hex.trim();
    if (hex.startsWith("#")) {
        hex = hex.substring(1);
    }
    if (hex.length() != 6) {
        return LCD_WHITE;
    }
    long v = strtol(hex.c_str(), nullptr, 16);
    uint8_t r = (v >> 16) & 0xFF;
    uint8_t g = (v >> 8) & 0xFF;
    uint8_t b = v & 0xFF;
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static auto getColorFromJson(JsonObjectConst obj, const char* key = "color") -> uint16_t {
    if (obj[key].is<const char*>()) {
        return hexToRgb565(String(obj[key].as<const char*>()));
    }
    return LCD_WHITE;
}

// overload for JsonDocument root
static auto getColorFromJsonDoc(JsonDocument& doc, const char* key = "color") -> uint16_t {
    if (doc[key].is<const char*>()) {
        return hexToRgb565(String(doc[key].as<const char*>()));
    }
    return LCD_WHITE;
}

static auto sendDrawOk(Webserver* webserver) -> void {
    JsonDocument doc;
    doc["status"] = "ok";
    String json;
    serializeJson(doc, json);
    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

static auto sendDrawError(Webserver* webserver, const char* message) -> void {
    JsonDocument doc;
    doc["status"] = "error";
    doc["message"] = message;
    String json;
    serializeJson(doc, json);
    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", json);
}

static auto gfxOrNull() -> Arduino_GFX* { return DisplayManager::getGfx(); }

static auto parseDrawJson(Webserver* webserver, JsonDocument& doc) -> bool {
    if (!webserver->raw().hasArg("plain") || webserver->raw().arg("plain").length() == 0) {
        sendDrawError(webserver, "missing body");
        return false;
    }
    if (deserializeJson(doc, webserver->raw().arg("plain"))) {
        sendDrawError(webserver, "invalid json");
        return false;
    }
    return true;
}

void handleDrawClear(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    uint16_t color = LCD_BLACK;
    if (webserver->raw().hasArg("plain") && webserver->raw().arg("plain").length() > 0) {
        JsonDocument doc;
        if (!deserializeJson(doc, webserver->raw().arg("plain"))) {
            color = getColorFromJsonDoc(doc);
            if (!doc["color"].is<const char*>()) {
                color = LCD_BLACK;
            }
        }
    }
    auto* gfx = gfxOrNull();
    if (gfx != nullptr) {
        gfx->fillScreen(color);
    } else {
        DisplayManager::clearScreen();
    }
    sendDrawOk(webserver);
}

void handleDrawText(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    if (!parseDrawJson(webserver, doc)) {
        return;
    }
    int16_t x = doc["x"] | DRAW_DEFAULT_POS;
    int16_t y = doc["y"] | DRAW_DEFAULT_POS;
    String text = doc["text"] | "";
    uint8_t size = doc["size"] | DRAW_DEFAULT_TEXT_SIZE;
    uint16_t fg = getColorFromJsonDoc(doc);
    uint16_t bg = LCD_BLACK;
    if (doc["bg"].is<const char*>()) {
        bg = hexToRgb565(String(doc["bg"].as<const char*>()));
    }
    bool clearBg = doc["clear"] | false;
    DisplayManager::drawTextWrapped(x, y, text, size, fg, bg, clearBg);
    sendDrawOk(webserver);
}

void handleDrawPixel(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    if (!parseDrawJson(webserver, doc)) {
        return;
    }
    auto* gfx = gfxOrNull();
    if (gfx == nullptr) {
        sendDrawError(webserver, "no display");
        return;
    }
    gfx->drawPixel(doc["x"] | DRAW_DEFAULT_POS, doc["y"] | DRAW_DEFAULT_POS, getColorFromJsonDoc(doc));
    sendDrawOk(webserver);
}

void handleDrawLine(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    if (!parseDrawJson(webserver, doc)) {
        return;
    }
    auto* gfx = gfxOrNull();
    if (gfx == nullptr) {
        sendDrawError(webserver, "no display");
        return;
    }
    gfx->drawLine(doc["x0"] | DRAW_DEFAULT_POS, doc["y0"] | DRAW_DEFAULT_POS, doc["x1"] | DRAW_SCREEN,
                  doc["y1"] | DRAW_SCREEN, getColorFromJsonDoc(doc));
    sendDrawOk(webserver);
}

void handleDrawRect(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    if (!parseDrawJson(webserver, doc)) {
        return;
    }
    auto* gfx = gfxOrNull();
    if (gfx == nullptr) {
        sendDrawError(webserver, "no display");
        return;
    }
    int16_t x = doc["x"] | DRAW_DEFAULT_POS;
    int16_t y = doc["y"] | DRAW_DEFAULT_POS;
    int16_t w = doc["w"] | DRAW_DEFAULT_SIZE_SMALL;
    int16_t h = doc["h"] | DRAW_DEFAULT_SIZE_SMALL;
    uint16_t color = getColorFromJsonDoc(doc);
    if (doc["fill"] | true) {
        gfx->fillRect(x, y, w, h, color);
    } else {
        gfx->drawRect(x, y, w, h, color);
    }
    sendDrawOk(webserver);
}

void handleDrawCircle(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    if (!parseDrawJson(webserver, doc)) {
        return;
    }
    auto* gfx = gfxOrNull();
    if (gfx == nullptr) {
        sendDrawError(webserver, "no display");
        return;
    }
    int16_t x = doc["x"] | DRAW_DEFAULT_CENTER;
    int16_t y = doc["y"] | DRAW_DEFAULT_CENTER;
    int16_t r = doc["r"] | DRAW_DEFAULT_SIZE_LARGE;
    uint16_t color = getColorFromJsonDoc(doc);
    if (doc["fill"] | true) {
        gfx->fillCircle(x, y, r, color);
    } else {
        gfx->drawCircle(x, y, r, color);
    }
    sendDrawOk(webserver);
}

void handleDrawTriangle(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    if (!parseDrawJson(webserver, doc)) {
        return;
    }
    auto* gfx = gfxOrNull();
    if (gfx == nullptr) {
        sendDrawError(webserver, "no display");
        return;
    }
    int16_t x0 = doc["x0"] | DRAW_DEFAULT_POS;
    int16_t y0 = doc["y0"] | DRAW_DEFAULT_POS;
    int16_t x1 = doc["x1"] | DRAW_DEFAULT_POS;
    int16_t y1 = doc["y1"] | DRAW_DEFAULT_POS;
    int16_t x2 = doc["x2"] | DRAW_DEFAULT_POS;
    int16_t y2 = doc["y2"] | DRAW_DEFAULT_POS;
    uint16_t color = getColorFromJsonDoc(doc);
    if (doc["fill"] | true) {
        gfx->fillTriangle(x0, y0, x1, y1, x2, y2, color);
    } else {
        gfx->drawTriangle(x0, y0, x1, y1, x2, y2, color);
    }
    sendDrawOk(webserver);
}

void handleDrawEllipse(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    if (!parseDrawJson(webserver, doc)) {
        return;
    }
    auto* gfx = gfxOrNull();
    if (gfx == nullptr) {
        sendDrawError(webserver, "no display");
        return;
    }
    int16_t x = doc["x"] | DRAW_DEFAULT_CENTER;
    int16_t y = doc["y"] | DRAW_DEFAULT_CENTER;
    int16_t rx = doc["rx"] | DRAW_DEFAULT_SIZE_LARGE;
    int16_t ry = doc["ry"] | DRAW_DEFAULT_SIZE_MEDIUM;
    uint16_t color = getColorFromJsonDoc(doc);
    if (doc["fill"] | true) {
        gfx->fillEllipse(x, y, rx, ry, color);
    } else {
        gfx->drawEllipse(x, y, rx, ry, color);
    }
    sendDrawOk(webserver);
}

void handleDrawRoundRect(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    if (!parseDrawJson(webserver, doc)) {
        return;
    }
    auto* gfx = gfxOrNull();
    if (gfx == nullptr) {
        sendDrawError(webserver, "no display");
        return;
    }
    int16_t x = doc["x"] | DRAW_DEFAULT_POS;
    int16_t y = doc["y"] | DRAW_DEFAULT_POS;
    int16_t w = doc["w"] | DRAW_DEFAULT_SIZE_LARGE;
    int16_t h = doc["h"] | DRAW_DEFAULT_SIZE_MEDIUM;
    int16_t r = doc["r"] | DRAW_DEFAULT_CORNER;
    uint16_t color = getColorFromJsonDoc(doc);
    if (doc["fill"] | true) {
        gfx->fillRoundRect(x, y, w, h, r, color);
    } else {
        gfx->drawRoundRect(x, y, w, h, r, color);
    }
    sendDrawOk(webserver);
}

static auto applyBatchCommand(JsonObject cmd) -> void {
    auto* gfx = gfxOrNull();
    String type = cmd["type"] | "";
    uint16_t color = LCD_WHITE;
    if (cmd["color"].is<const char*>()) {
        color = hexToRgb565(String(cmd["color"].as<const char*>()));
    }

    if (type == "clear") {
        if (gfx != nullptr) {
            gfx->fillScreen(color);
        } else {
            DisplayManager::clearScreen();
        }
    } else if (type == "text") {
        int16_t x = cmd["x"] | DRAW_DEFAULT_POS;
        int16_t y = cmd["y"] | DRAW_DEFAULT_POS;
        String text = cmd["text"] | "";
        uint8_t size = cmd["size"] | DRAW_DEFAULT_TEXT_SIZE;
        uint16_t bg = LCD_BLACK;
        if (cmd["bg"].is<const char*>()) {
            bg = hexToRgb565(String(cmd["bg"].as<const char*>()));
        }
        bool clearBg = cmd["clear"] | false;
        DisplayManager::drawTextWrapped(x, y, text, size, color, bg, clearBg);
    } else if (gfx == nullptr) {
        return;
    } else if (type == "pixel") {
        gfx->drawPixel(cmd["x"] | DRAW_DEFAULT_POS, cmd["y"] | DRAW_DEFAULT_POS, color);
    } else if (type == "line") {
        gfx->drawLine(cmd["x0"] | DRAW_DEFAULT_POS, cmd["y0"] | DRAW_DEFAULT_POS, cmd["x1"] | DRAW_SCREEN,
                      cmd["y1"] | DRAW_SCREEN, color);
    } else if (type == "rect") {
        int16_t x = cmd["x"] | DRAW_DEFAULT_POS;
        int16_t y = cmd["y"] | DRAW_DEFAULT_POS;
        int16_t w = cmd["w"] | DRAW_DEFAULT_SIZE_SMALL;
        int16_t h = cmd["h"] | DRAW_DEFAULT_SIZE_SMALL;
        if (cmd["fill"] | true) {
            gfx->fillRect(x, y, w, h, color);
        } else {
            gfx->drawRect(x, y, w, h, color);
        }
    } else if (type == "circle") {
        int16_t x = cmd["x"] | DRAW_DEFAULT_CENTER;
        int16_t y = cmd["y"] | DRAW_DEFAULT_CENTER;
        int16_t r = cmd["r"] | DRAW_DEFAULT_SIZE_LARGE;
        if (cmd["fill"] | true) {
            gfx->fillCircle(x, y, r, color);
        } else {
            gfx->drawCircle(x, y, r, color);
        }
    } else if (type == "triangle") {
        int16_t x0 = cmd["x0"] | DRAW_DEFAULT_POS;
        int16_t y0 = cmd["y0"] | DRAW_DEFAULT_POS;
        int16_t x1 = cmd["x1"] | DRAW_DEFAULT_POS;
        int16_t y1 = cmd["y1"] | DRAW_DEFAULT_POS;
        int16_t x2 = cmd["x2"] | DRAW_DEFAULT_POS;
        int16_t y2 = cmd["y2"] | DRAW_DEFAULT_POS;
        if (cmd["fill"] | true) {
            gfx->fillTriangle(x0, y0, x1, y1, x2, y2, color);
        } else {
            gfx->drawTriangle(x0, y0, x1, y1, x2, y2, color);
        }
    } else if (type == "ellipse") {
        int16_t x = cmd["x"] | DRAW_DEFAULT_CENTER;
        int16_t y = cmd["y"] | DRAW_DEFAULT_CENTER;
        int16_t rx = cmd["rx"] | DRAW_DEFAULT_SIZE_LARGE;
        int16_t ry = cmd["ry"] | DRAW_DEFAULT_SIZE_MEDIUM;
        if (cmd["fill"] | true) {
            gfx->fillEllipse(x, y, rx, ry, color);
        } else {
            gfx->drawEllipse(x, y, rx, ry, color);
        }
    } else if (type == "roundrect") {
        int16_t x = cmd["x"] | DRAW_DEFAULT_POS;
        int16_t y = cmd["y"] | DRAW_DEFAULT_POS;
        int16_t w = cmd["w"] | DRAW_DEFAULT_SIZE_LARGE;
        int16_t h = cmd["h"] | DRAW_DEFAULT_SIZE_MEDIUM;
        int16_t r = cmd["r"] | DRAW_DEFAULT_CORNER;
        if (cmd["fill"] | true) {
            gfx->fillRoundRect(x, y, w, h, r, color);
        } else {
            gfx->drawRoundRect(x, y, w, h, r, color);
        }
    }
}

void handleDrawBatch(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    if (!parseDrawJson(webserver, doc)) {
        return;
    }
    // Accept both "commands" (HoloClawd) and "cmds" (short alias)
    JsonArray commands = doc["commands"].as<JsonArray>();
    if (commands.isNull()) {
        commands = doc["cmds"].as<JsonArray>();
    }
    int processed = 0;
    for (JsonObject cmd : commands) {
        applyBatchCommand(cmd);
        processed++;
        yield();
    }
    JsonDocument resp;
    resp["status"] = "ok";
    resp["processed"] = processed;
    String json;
    serializeJson(resp, json);
    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * POST /api/v1/draw/frame
 * Raw RGB565 LE body. Headers (optional): X-Frame-X/Y/W/H (default full 240x240).
 * ESP8266: send strips only — W=240 H=8 (3840 B) is safe; H>12 often OOM/reboots.
 */
void handleDrawFrame(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }

    auto* gfx = gfxOrNull();
    if (gfx == nullptr) {
        sendDrawError(webserver, "no display");
        return;
    }

    // Leave headroom for response JSON + TCP; large POSTs already ate heap
    if (ESP.getFreeHeap() < 4096) {
        sendDrawError(webserver, "low heap — retry with smaller strip");
        return;
    }

    int16_t posX = 0;
    int16_t posY = 0;
    int16_t width = DRAW_SCREEN;
    int16_t height = DRAW_SCREEN;

    if (webserver->raw().hasHeader("X-Frame-X")) {
        posX = static_cast<int16_t>(webserver->raw().header("X-Frame-X").toInt());
    }
    if (webserver->raw().hasHeader("X-Frame-Y")) {
        posY = static_cast<int16_t>(webserver->raw().header("X-Frame-Y").toInt());
    }
    if (webserver->raw().hasHeader("X-Frame-W")) {
        width = static_cast<int16_t>(webserver->raw().header("X-Frame-W").toInt());
    }
    if (webserver->raw().hasHeader("X-Frame-H")) {
        height = static_cast<int16_t>(webserver->raw().header("X-Frame-H").toInt());
    }

    if (width <= 0 || height <= 0 || width > DRAW_SCREEN || height > DRAW_SCREEN) {
        sendDrawError(webserver, "bad frame size");
        return;
    }

    size_t need = static_cast<size_t>(width) * static_cast<size_t>(height) * 2U;
    if (need > DRAW_FRAME_MAX_BYTES) {
        sendDrawError(webserver, "frame too large — use H<=12 (prefer H=8)");
        return;
    }

    if (!webserver->raw().hasArg("plain")) {
        sendDrawError(webserver, "missing body");
        return;
    }

    // Do not copy: arg("plain") already owns the POST body (binary incl. 0x00 OK)
    const String& body = webserver->raw().arg("plain");
    size_t bodyLen = body.length();
    if (bodyLen < need) {
        sendDrawError(webserver, "short body");
        return;
    }

    const auto* raw = reinterpret_cast<const uint8_t*>(body.c_str());
    // Row-wise blit with yield — avoids long SPI bursts tripping the soft WDT
    // and works even if the String buffer is oddly aligned for bulk helpers.
    for (int16_t row = 0; row < height; row++) {
        int16_t py = posY + row;
        if (py < 0 || py >= DRAW_SCREEN) {
            continue;
        }
        size_t rowOff = static_cast<size_t>(row) * static_cast<size_t>(width) * 2U;
        // Build one aligned line (480 bytes max for W=240)
        uint16_t line[DRAW_SCREEN];
        int16_t drawW = 0;
        int16_t drawX = posX;
        if (drawX < 0) {
            drawX = 0;
        }
        for (int16_t col = 0; col < width; col++) {
            int16_t px = posX + col;
            if (px < 0 || px >= DRAW_SCREEN) {
                continue;
            }
            size_t i = rowOff + static_cast<size_t>(col) * 2U;
            line[drawW++] = static_cast<uint16_t>(raw[i] | (raw[i + 1] << 8));
        }
        if (drawW > 0) {
            gfx->draw16bitRGBBitmap(drawX, py, line, drawW, 1);
        }
        yield();
    }

    JsonDocument resp;
    resp["status"] = "ok";
    resp["x"] = posX;
    resp["y"] = posY;
    resp["w"] = width;
    resp["h"] = height;
    resp["bytes"] = static_cast<int>(need);
    resp["heap"] = static_cast<int>(ESP.getFreeHeap());
    String json;
    serializeJson(resp, json);
    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

void handleStreamInfo(Webserver* webserver) {
    JsonDocument doc;
    doc["status"] = "ok";
    doc["protocol"] = "acsp";
    doc["version"] = ACSP_VERSION;
    doc["magic"] = "ACSP";
    doc["tcp_port"] = StreamServer::tcpPort();
    doc["udp_port"] = StreamServer::udpPort();
    doc["max_w"] = ACSP_MAX_W;
    doc["max_h"] = ACSP_MAX_H;
    doc["pixel_format"] = "rgb565le";
    doc["header_bytes"] = static_cast<int>(ACSP_HEADER_SIZE);
    doc["row_stream"] = true;
    doc["note"] = "TCP: one long-lived connection, send AcspHeader + RGB565 payload. Server blits row-by-row (480B RAM). Prefer full-frame or large strips over HTTP /draw/frame.";
    doc["client_connected"] = StreamServer::clientConnected();
    doc["active"] = StreamServer::active();
    doc["idle_ms"] = 5000;
    doc["frames"] = StreamServer::framesReceived();
    doc["bytes"] = StreamServer::bytesReceived();
    doc["fps_x10"] = StreamServer::lastFpsX10();
    doc["heap"] = ESP.getFreeHeap();
    doc["home"] = "AgentCube Framework";
    String json;
    serializeJson(doc, json);
    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

void handleWeatherConfigGet(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    doc["status"] = "ok";
    doc["city"] = configManager.weather_city.c_str();
    doc["lat"] = configManager.weather_lat;
    doc["lon"] = configManager.weather_lon;
    doc["has_coords"] = configManager.weather_has_coords;
    String json;
    serializeJson(doc, json);
    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

void handleWeatherConfigSet(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    if (!webserver->raw().hasArg("plain")) {
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", "{\"status\":\"error\",\"message\":\"no body\"}");
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, webserver->raw().arg("plain"))) {
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", "{\"status\":\"error\",\"message\":\"bad json\"}");
        return;
    }
    const char* city = doc["city"] | "";
    if (city[0] == '\0') {
        webserver->raw().send(HTTP_CODE_BAD_REQUEST, "application/json", "{\"status\":\"error\",\"message\":\"city required\"}");
        return;
    }
    configManager.setWeatherCity(city);
    // Optional lat/lon from client (skip geocode)
    if (!doc["lat"].isNull() && !doc["lon"].isNull()) {
        configManager.weather_lat = doc["lat"].as<float>();
        configManager.weather_lon = doc["lon"].as<float>();
        configManager.weather_has_coords = true;
    }
    configManager.save();
    WeatherService::requestRefresh();

    JsonDocument resp;
    resp["status"] = "ok";
    resp["city"] = configManager.weather_city.c_str();
    resp["lat"] = configManager.weather_lat;
    resp["lon"] = configManager.weather_lon;
    String json;
    serializeJson(resp, json);
    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

void handleWeatherStatus(Webserver* webserver) {
    if (!requireBearerToken(webserver)) {
        return;
    }
    JsonDocument doc;
    doc["status"] = WeatherService::status();
    doc["city"] = WeatherService::city();
    doc["has_data"] = WeatherService::hasData();
    doc["today_temp"] = WeatherService::todayTempC();
    doc["today_code"] = WeatherService::todayCode();
    doc["today_label"] = WeatherService::wmoLabel(WeatherService::todayCode());
    doc["tomorrow_min"] = WeatherService::tomorrowMinC();
    doc["tomorrow_max"] = WeatherService::tomorrowMaxC();
    doc["tomorrow_code"] = WeatherService::tomorrowCode();
    doc["tomorrow_label"] = WeatherService::wmoLabel(WeatherService::tomorrowCode());
    doc["utc_offset"] = WeatherService::utcOffsetSec();
    String json;
    serializeJson(doc, json);
    setCorsHeaders(webserver);
    webserver->raw().send(HTTP_CODE_OK, "application/json", json);
}
