# agentcube-firmware

Open firmware for **AgentCube** desk cubes (GeekMagic / HelloCubic class, ESP8266 + ST7789 240×240).

Based on GeekMagic Open Firmware with AgentCube admin UI, Draw API, and **ACSP** binary frame stream.

Part of [CubeFW](https://github.com/cubefw).

## VERSION

Canonical release metadata: **[`VERSION`](./VERSION)** (JSON).

## ACSP stream (high-FPS video / Doom)

Long-lived **TCP port 81** (UDP 82 optional).

1. Client sends full frame as **80×80 RGB565 LE** (`AcspHeader` + payload).
2. Cube keeps the **previous** LCD image while the payload is received into RAM.
3. Fast SPI **3×** present to 240×240, then **ACK** (`0x06`).

Discovery: `GET /api/v1/stream/info`

See [`docs/STREAM.md`](./docs/STREAM.md).

Related client: [agentcube-doom](https://github.com/a2u/agentcube-doom) — Doom + `scripts/stream_video_to_cube.py`.

## Draw API (HTTP)

JSON shapes under `/api/v1/draw/*` and strip `POST /api/v1/draw/frame` (heap-limited; prefer ACSP for video).

## Build

```bash
export PATH="$HOME/Library/Python/3.9/bin:$PATH"
pio run && pio run --target buildfs
# .pio/build/esp12e/firmware.bin  littlefs.bin
```

## OTA

```bash
CUBE_IP=192.168.1.97
curl -sS -m 180 -X POST "http://$CUBE_IP/api/v1/ota/fw" \
  -F "file=@.pio/build/esp12e/firmware.bin"
```

## License

GPL-3.0 (GeekMagic Open Firmware heritage). See `LICENSE`.
