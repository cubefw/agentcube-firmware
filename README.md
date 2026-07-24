# agentcube-firmware

Open firmware for **AgentCube** desk cubes (GeekMagic / HelloCubic class, ESP8266 + ST7789 240×240).

Based on [GeekMagic-Open-Firmware](https://github.com/) with **AgentCube** admin UI and a **HoloClawd-compatible Draw API**.

Part of [CubeFW](https://github.com/cubefw).

## Features

- Wi‑Fi admin UI (`data/web/index.html`) — compact single-page AgentCube panel
- OTA: `POST /api/v1/ota/fw` and `/api/v1/ota/fs` (multipart `file=@…`)
- **Draw API** (see below) for remote rendering and PC→cube frame streaming (Doom, etc.)
- LittleFS filesystem image for web assets

## VERSION (OTA check)

Root file **[`VERSION`](./VERSION)** is the canonical release metadata (JSON).

```text
https://raw.githubusercontent.com/cubefw/agentcube-firmware/main/VERSION
```

## Draw API

All paths under `/api/v1/draw/…`. JSON bodies unless noted. Colors are `#RRGGBB`.

| Method | Path | Body / headers |
|--------|------|----------------|
| POST | `/clear` | optional `{"color":"#000000"}` |
| POST | `/text` | `x,y,text,size?,color?,bg?,clear?` |
| POST | `/pixel` | `x,y,color` |
| POST | `/line` | `x0,y0,x1,y1,color` |
| POST | `/rect` | `x,y,w,h,color,fill?` |
| POST | `/circle` | `x,y,r,color,fill?` |
| POST | `/triangle` | `x0,y0,x1,y1,x2,y2,color,fill?` |
| POST | `/ellipse` | `x,y,rx,ry,color,fill?` |
| POST | `/roundrect` | `x,y,w,h,r,color,fill?` |
| POST | `/batch` | `{"commands":[…]}` or `{"cmds":[…]}`; each item has `type` + fields |
| POST | `/frame` | raw **RGB565 LE** body; headers `X-Frame-X/Y/W/H` |

### Frame strips (ESP8266)

A full 240×240 RGB565 buffer is ~115 KB — too large for ESP8266 heap / request body.  
Send **horizontal strips** so `W * H * 2 ≤ 12288` (e.g. `W=240`, `H=20` → 9600 bytes).

```bash
# red 240×20 strip at y=0
python3 - <<'PY'
import urllib.request, struct
w,h=240,20
body=struct.pack('<H', 0xF800)*(w*h)
req=urllib.request.Request(
  'http://CUBE_IP/api/v1/draw/frame', data=body, method='POST',
  headers={'Content-Type':'application/octet-stream',
           'X-Frame-X':'0','X-Frame-Y':'0','X-Frame-W':str(w),'X-Frame-H':str(h)})
print(urllib.request.urlopen(req, timeout=5).read())
PY
```

Batch example:

```bash
curl -sS -X POST "http://CUBE_IP/api/v1/draw/batch" \
  -H 'Content-Type: application/json' \
  -d '{"cmds":[{"type":"clear","color":"#001122"},{"type":"text","x":16,"y":100,"text":"hello","color":"#00FF88","size":2}]}'
```

## Build (PlatformIO)

```bash
export PATH="$HOME/Library/Python/3.9/bin:$PATH"
pio run && pio run --target buildfs
# outputs: .pio/build/esp12e/firmware.bin  littlefs.bin
```

## Flash

### OTA (device already on LAN)

```bash
CUBE_IP=192.168.1.97
curl -sS -m 180 -X POST "http://$CUBE_IP/api/v1/ota/fw" \
  -F "file=@.pio/build/esp12e/firmware.bin"
# wait ~20s for reboot, then optional FS:
curl -sS -m 300 -X POST "http://$CUBE_IP/api/v1/ota/fs" \
  -F "file=@.pio/build/esp12e/littlefs.bin"
```

### Serial (CP2102 / esptool, flash mode GPIO0→GND)

Use project flash helpers under `scripts/` or esptool at 115200 if 460800 fails.

## Related

- [agentcube-doom](https://github.com/a2u/agentcube-doom) — Doomgeneric → cube frame stream
- [agentcube-sim](https://github.com/cubefw/agentcube-sim) — device twin
- [agentcube-feed](https://github.com/cubefw/agentcube-feed) — pollable display feed
- [agentcube-python](https://github.com/cubefw/agentcube-python) — Python SDK

## License

GPL-3.0 (GeekMagic Open Firmware heritage). See `LICENSE`.
