// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Arduino.h>

/**
 * Open-Meteo weather (HTTP) — current + tomorrow.
 * City → geocode once; forecast every ~30 min when Wi‑Fi is up.
 */
class WeatherService {
   public:
    static void begin();
    static void loop();  // call from main loop
    static void requestRefresh();  // after city change
    static auto takeUpdated() -> bool;  // true once after successful fetch

    static auto city() -> const char*;
    static auto hasData() -> bool;
    static auto todayTempC() -> float;
    static auto todayCode() -> int;
    static auto tomorrowMinC() -> float;
    static auto tomorrowMaxC() -> float;
    static auto tomorrowCode() -> int;
    static auto status() -> const char*;
    static auto utcOffsetSec() -> int;
    static auto wmoLabel(int code) -> const char*;
};
