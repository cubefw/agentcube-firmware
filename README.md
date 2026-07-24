# agentcube-firmware

Open firmware for **AgentCube** desk cubes (GeekMagic / HelloCubic class: **ESP8266** + **ST7789 240×240**).

Built on GeekMagic Open Firmware with AgentCube admin UI, Draw API, **ACSP** video/frame stream, and a home screen with **clock + weather**.

Part of [CubeFW](https://github.com/cubefw).

| | |
|--|--|
| **VERSION** | [`VERSION`](./VERSION) (JSON release metadata) |
| **Default admin** | `http://<cube-ip>/` |
| **SoftAP** (no Wi‑Fi) | SSID often `GeekMagic`, panel `http://192.168.4.1/` |

## Features

- Compact single-page admin UI (`data/web/index.html`)
- Wi‑Fi, NTP, display rotation, GIF, OTA (fw + LittleFS)
- **Home screen**: splash 3s → large clock, city weather (today + tomorrow), IP footer  
  Idle after **5s** without ACSP frames returns to home
- **Weather**: Open-Meteo (no API key); city set in admin
- **Draw API**: shapes, text, batch, RGB565 strips (HTTP)
- **ACSP stream** (TCP **:81**): atomic 80×80 RGB565 present, 3× SPI upscale to 240×240  
  Previous frame stays on panel until the next full frame is received

Related clients:

- [agentcube-python](https://github.com/cubefw/agentcube-python) — SDK + `play_video()`
- [agentcube-doom](https://github.com/a2u/agentcube-doom) — Doom + stream helpers

---

## Build

```bash
export PATH="$HOME/Library/Python/3.9/bin:$PATH"   # PlatformIO if needed
pio run && pio run --target buildfs
# outputs: .pio/build/esp12e/firmware.bin  littlefs.bin
```

## OTA flash

```bash
CUBE=192.168.1.97
curl -sS -m 180 -X POST "http://$CUBE/api/v1/ota/fw" -F "file=@.pio/build/esp12e/firmware.bin"
# wait ~20s for reboot, then optional filesystem:
curl -sS -m 300 -X POST "http://$CUBE/api/v1/ota/fs" -F "file=@.pio/build/esp12e/littlefs.bin"
```

---

## HTTP API reference

Base URL: `http://<cube-ip>`

**Auth:** current AgentCube builds treat the LAN API as **open** (bearer optional).  
Where a token is configured, send:

```http
Authorization: Bearer <token>
```

**CORS:** draw and many JSON endpoints set permissive CORS for local tools.

### Wi‑Fi

| Method | Path | Body / notes |
|--------|------|----------------|
| `GET` | `/api/v1/wifi/status` | `{ connected, ssid, ip }` |
| `GET` | `/api/v1/wifi/scan` | Array of networks |
| `POST` | `/api/v1/wifi/connect` | JSON `{ "ssid", "password" }` |

### NTP / time

| Method | Path | Body / notes |
|--------|------|----------------|
| `GET` | `/api/v1/ntp/status` | Last sync status |
| `POST` | `/api/v1/ntp/sync` | Trigger sync |
| `GET` | `/api/v1/ntp/config` | Current NTP server |
| `POST` | `/api/v1/ntp/config` | `{ "ntp_server": "pool.ntp.org" }` |

### Display

| Method | Path | Body / notes |
|--------|------|----------------|
| `GET` | `/api/v1/display/rotation` | `{ rotation: 0–7 }` |
| `POST` | `/api/v1/display/rotation` | `{ "rotation": 4 }` |

### Weather / home city

Uses [Open-Meteo](https://open-meteo.com/) (HTTP, no key). Geocodes city name, caches lat/lon in config.

| Method | Path | Body / notes |
|--------|------|----------------|
| `GET` | `/api/v1/weather/config` | `{ city, lat, lon, has_coords }` |
| `POST` | `/api/v1/weather/config` | `{ "city": "Lisbon" }` optional `lat`/`lon` |
| `GET` | `/api/v1/weather/status` | Today/tomorrow temps, WMO labels, `utc_offset` |

Example:

```bash
curl -sS -X POST "http://$CUBE/api/v1/weather/config" \
  -H 'Content-Type: application/json' \
  -d '{"city":"Porto"}'
curl -sS "http://$CUBE/api/v1/weather/status"
```

### Draw API (JSON, HoloClawd-style)

Colors: `"#RRGGBB"`. Screen is **240×240**.

| Method | Path | Body |
|--------|------|------|
| `POST` | `/api/v1/draw/clear` | optional `{ "color" }` |
| `POST` | `/api/v1/draw/text` | `x,y,text,size?,color?,bg?,clear?` |
| `POST` | `/api/v1/draw/pixel` | `x,y,color` |
| `POST` | `/api/v1/draw/line` | `x0,y0,x1,y1,color` |
| `POST` | `/api/v1/draw/rect` | `x,y,w,h,color,fill?` |
| `POST` | `/api/v1/draw/circle` | `x,y,r,color,fill?` |
| `POST` | `/api/v1/draw/triangle` | `x0,y0,x1,y1,x2,y2,color,fill?` |
| `POST` | `/api/v1/draw/ellipse` | `x,y,rx,ry,color,fill?` |
| `POST` | `/api/v1/draw/roundrect` | `x,y,w,h,r,color,fill?` |
| `POST` | `/api/v1/draw/batch` | `{ "commands":[…] }` or `{ "cmds":[…] }` — each item has `type` + fields |

Batch `type` values: `clear`, `text`, `pixel`, `line`, `rect`, `circle`, `triangle`, `ellipse`, `roundrect`.

```bash
curl -sS -X POST "http://$CUBE/api/v1/draw/batch" \
  -H 'Content-Type: application/json' \
  -d '{"cmds":[{"type":"clear","color":"#001122"},{"type":"text","x":16,"y":100,"text":"hi","color":"#00FF88","size":2}]}'
```

#### Raw RGB565 strip (HTTP)

| Method | Path | Body / headers |
|--------|------|----------------|
| `POST` | `/api/v1/draw/frame` | Raw **RGB565 LE** body |

Headers (optional, defaults full 240×240 — too large for ESP8266 heap):

| Header | Meaning |
|--------|---------|
| `X-Frame-X` | left |
| `X-Frame-Y` | top |
| `X-Frame-W` | width |
| `X-Frame-H` | height |

**Prefer ACSP** for video. HTTP body limit ≈ **6 KB** (`W×H×2` ≤ 6144, e.g. `W=240 H≤12`).

### Stream discovery

| Method | Path | Notes |
|--------|------|--------|
| `GET` | `/api/v1/stream/info` | ACSP ports, FPS stats, `idle_ms` (5000), heap |

### GIF + filesystem storage

| Method | Path | Notes |
|--------|------|--------|
| `GET` | `/api/v1/gif` | List + storage stats (see below) |
| `POST` | `/api/v1/gif` | Multipart field `upload` = `.gif` file |
| `DELETE` | `/api/v1/gif` | JSON `{ "name": "file.gif" }` |
| `POST` | `/api/v1/gif/rename` | `{ "from": "a.gif", "to": "b.gif" }` |
| `POST` | `/api/v1/gif/play` | `{ "name" }` |
| `POST` | `/api/v1/gif/stop` | Stop playback |

`GET /api/v1/gif` response fields:

| Field | Meaning |
|-------|---------|
| `files[]` | `{ name, size, path }` |
| `count` | Number of GIFs |
| `gifBytes` | Total size of GIF files |
| `usedBytes` / `totalBytes` / `freeBytes` | Whole LittleFS volume |
| `usedPercent` | 0–100 |

Admin UI section **GIFs / Storage** shows count, used/free bar, upload, play, delete, rename.

### OTA

| Method | Path | Notes |
|--------|------|--------|
| `POST` | `/api/v1/ota/fw` | Multipart field `file` = firmware.bin |
| `POST` | `/api/v1/ota/fs` | Multipart field `file` = littlefs.bin |
| `GET` | `/api/v1/ota/status` | Progress / last status |
| `POST` | `/api/v1/ota/cancel` | Cancel |

### Token / logs / system

| Method | Path | Notes |
|--------|------|--------|
| `GET` | `/api/v1/token/check` | Validate bearer |
| `POST` | `/api/v1/token/save` | Persist token |
| `GET` | `/api/v1/logs` | Recent log lines |
| `GET` | `/api/v1/logs/download` | Download |
| `POST` | `/api/v1/logs/clear` | Clear |
| `POST` | `/api/v1/reboot` | Reboot |

---

## ACSP binary stream (TCP port 81)

Preferred path for **video** and **Doom** (same as [agentcube-python](https://github.com/cubefw/agentcube-python) `play_video` / agentcube-doom).

- **UDP 82**: optional small packets (same header + payload)
- Max atomic frame on ESP8266: **80×80×2 = 12800 bytes** RGB565 LE  
  Firmware **3×** nearest-neighbour → 240×240  
- After present: one byte **ACK `0x06`**
- **5 s** without frames → home screen (clock / weather / IP)

### Header (20 bytes, little-endian)

| Offset | Type | Field |
|--------|------|--------|
| 0 | u32 | magic `0x50534341` (`ACSP`) |
| 4 | u8 | version `1` |
| 5 | u8 | cmd |
| 6 | u16 | seq |
| 8 | i16 | x |
| 10 | i16 | y |
| 12 | u16 | w |
| 14 | u16 | h |
| 16 | u32 | payload_len |

| cmd | Name | Payload |
|-----|------|---------|
| 1 | FRAME | `w*h*2` RGB565 LE |
| 2 | CLEAR | 2 bytes RGB565 |
| 3 | PING | empty → reply `PONG` |
| 4 | END | empty (+ ACK) |

Details: [`docs/STREAM.md`](./docs/STREAM.md).

### Python

```python
from agentcube import Cube
cube = Cube("192.168.1.97")
cube.play_video("clip.mp4", fps=10)
```

### Doom

```bash
./doomgeneric-agentcube -iwad wads/DOOM1.WAD -agentcube 192.168.1.97 -nowindow
```

---

## Home screen behaviour

1. **Boot splash (~3 s):** “AgentCube Framework” + version  
2. **Home:** large clock, date, city, **Now** weather, **Tmr** weather, IP at bottom  
3. **ACSP stream:** takes over the panel  
4. **5 s idle** after last frame → home again  

Weather refresh ~every 30 minutes; home clock redraw ~every 30 s while idle.

---

## Layout

```
agentcube-firmware/
  VERSION                 # release JSON
  README.md
  platformio.ini
  include/                # headers (web, weather, display, …)
  src/                    # firmware sources
  data/web/index.html     # admin UI
  docs/STREAM.md          # ACSP detail
```

## License

GPL-3.0 (GeekMagic Open Firmware heritage). See `LICENSE`.
