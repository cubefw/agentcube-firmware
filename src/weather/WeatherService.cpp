// SPDX-License-Identifier: GPL-3.0-or-later
#include "weather/WeatherService.h"

#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <ArduinoJson.h>
#include <ctime>

#include "config/ConfigManager.h"
#include "wireless/WiFiManager.h"
#include <Logger.h>

extern ConfigManager configManager;

namespace {

String s_status = "idle";
bool s_hasData = false;
float s_todayTemp = 0;
int s_todayCode = 0;
float s_tmrMin = 0;
float s_tmrMax = 0;
int s_tmrCode = 0;
int s_utcOffset = 0;
uint32_t s_nextFetchMs = 0;
bool s_force = false;
bool s_updated = false;

static constexpr uint32_t FETCH_INTERVAL_MS = 30UL * 60UL * 1000UL;
static constexpr uint32_t RETRY_MS = 60UL * 1000UL;
static constexpr size_t HTTP_BUF = 2048;

auto urlEncode(const String& s) -> String {
    String o;
    o.reserve(s.length() * 3);
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '~') {
            o += c;
        } else if (c == ' ') {
            o += "%20";
        } else {
            char buf[4];
            snprintf(buf, sizeof(buf), "%%%02X", static_cast<unsigned char>(c));
            o += buf;
        }
    }
    return o;
}

auto httpGet(const String& url, String& outBody) -> bool {
    if (!WiFiManager::isConnected()) {
        s_status = "no wifi";
        return false;
    }
    WiFiClient client;
    HTTPClient http;
    http.setTimeout(8000);
    http.setUserAgent("AgentCube/1.0");
    if (!http.begin(client, url)) {
        s_status = "http begin fail";
        return false;
    }
    const int code = http.GET();
    if (code != HTTP_CODE_OK) {
        s_status = String("http ") + code;
        http.end();
        return false;
    }
    outBody = http.getString();
    http.end();
    if (outBody.length() == 0 || outBody.length() > 6000) {
        s_status = "bad body";
        return false;
    }
    return true;
}

auto geocodeCity(const String& city, float& lat, float& lon) -> bool {
    String url = "http://geocoding-api.open-meteo.com/v1/search?name=" + urlEncode(city) + "&count=1";
    String body;
    if (!httpGet(url, body)) {
        return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, body)) {
        s_status = "geo json";
        return false;
    }
    JsonArray results = doc["results"].as<JsonArray>();
    if (results.isNull() || results.size() == 0) {
        s_status = "city not found";
        return false;
    }
    lat = results[0]["latitude"] | 0.0f;
    lon = results[0]["longitude"] | 0.0f;
    // Prefer official name
    const char* name = results[0]["name"] | city.c_str();
    configManager.weather_city = name;
    configManager.weather_lat = lat;
    configManager.weather_lon = lon;
    configManager.weather_has_coords = true;
    configManager.save();
    return true;
}

auto fetchForecast(float lat, float lon) -> bool {
    String url = String("http://api.open-meteo.com/v1/forecast?latitude=") + String(lat, 4) +
                 "&longitude=" + String(lon, 4) +
                 "&current=temperature_2m,weather_code"
                 "&daily=weather_code,temperature_2m_max,temperature_2m_min"
                 "&forecast_days=2&timezone=auto";
    String body;
    if (!httpGet(url, body)) {
        return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, body)) {
        s_status = "wx json";
        return false;
    }
    s_todayTemp = doc["current"]["temperature_2m"] | 0.0f;
    s_todayCode = doc["current"]["weather_code"] | 0;
    s_utcOffset = doc["utc_offset_seconds"] | 0;
    JsonArray dcode = doc["daily"]["weather_code"].as<JsonArray>();
    JsonArray dmax = doc["daily"]["temperature_2m_max"].as<JsonArray>();
    JsonArray dmin = doc["daily"]["temperature_2m_min"].as<JsonArray>();
    // index 0 = today, 1 = tomorrow
    if (!dcode.isNull() && dcode.size() > 1) {
        s_tmrCode = dcode[1] | 0;
    }
    if (!dmax.isNull() && dmax.size() > 1) {
        s_tmrMax = dmax[1] | 0.0f;
    }
    if (!dmin.isNull() && dmin.size() > 1) {
        s_tmrMin = dmin[1] | 0.0f;
    }
    s_hasData = true;
    s_status = "ok";
    s_updated = true;

    // Align wall clock to location offset (NTP is UTC epoch)
    const char* ntp = configManager.getNtpServer();
    const char* srv = (ntp != nullptr && ntp[0] != '\0') ? ntp : "pool.ntp.org";
    configTime(s_utcOffset, 0, srv);
    return true;
}

void doFetch() {
    if (!WiFiManager::isConnected()) {
        s_status = "no wifi";
        s_nextFetchMs = millis() + RETRY_MS;
        return;
    }

    String city = configManager.weather_city.c_str();
    city.trim();
    if (city.length() == 0) {
        s_status = "no city";
        s_nextFetchMs = millis() + FETCH_INTERVAL_MS;
        return;
    }

    float lat = configManager.weather_lat;
    float lon = configManager.weather_lon;
    if (!configManager.weather_has_coords) {
        s_status = "geocoding…";
        if (!geocodeCity(city, lat, lon)) {
            s_nextFetchMs = millis() + RETRY_MS;
            return;
        }
    }

    s_status = "fetching…";
    if (!fetchForecast(lat, lon)) {
        s_nextFetchMs = millis() + RETRY_MS;
        return;
    }
    s_nextFetchMs = millis() + FETCH_INTERVAL_MS;
    Logger::info(("Weather OK " + String(s_todayTemp, 1) + "C").c_str(), "Weather");
}

}  // namespace

void WeatherService::begin() {
    s_nextFetchMs = millis() + 3000;  // shortly after Wi‑Fi settles
    s_status = "starting";
}

void WeatherService::loop() {
    if (s_force || millis() >= s_nextFetchMs) {
        s_force = false;
        doFetch();
        yield();
    }
}

void WeatherService::requestRefresh() {
    configManager.weather_has_coords = false;  // re-geocode city name
    s_force = true;
    s_nextFetchMs = millis();
}

auto WeatherService::takeUpdated() -> bool {
    if (!s_updated) {
        return false;
    }
    s_updated = false;
    return true;
}

auto WeatherService::city() -> const char* {
    return configManager.weather_city.empty() ? "" : configManager.weather_city.c_str();
}
auto WeatherService::hasData() -> bool { return s_hasData; }
auto WeatherService::todayTempC() -> float { return s_todayTemp; }
auto WeatherService::todayCode() -> int { return s_todayCode; }
auto WeatherService::tomorrowMinC() -> float { return s_tmrMin; }
auto WeatherService::tomorrowMaxC() -> float { return s_tmrMax; }
auto WeatherService::tomorrowCode() -> int { return s_tmrCode; }
auto WeatherService::status() -> const char* { return s_status.c_str(); }
auto WeatherService::utcOffsetSec() -> int { return s_utcOffset; }

auto WeatherService::wmoLabel(int code) -> const char* {
    // Latin only (default GFX font has no Cyrillic)
    if (code == 0) {
        return "Clear";
    }
    if (code <= 3) {
        return "Cloud";
    }
    if (code <= 48) {
        return "Fog";
    }
    if (code <= 57) {
        return "Drizl";
    }
    if (code <= 67) {
        return "Rain";
    }
    if (code <= 77) {
        return "Snow";
    }
    if (code <= 82) {
        return "Shwr";
    }
    if (code <= 86) {
        return "Snow";
    }
    if (code >= 95) {
        return "Storm";
    }
    return "---";
}
