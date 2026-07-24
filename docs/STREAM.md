# AgentCube Stream Protocol (ACSP)

High-FPS frame path for video / Doom. **Prefer this over HTTP `/api/v1/draw/frame`.**

## Why

| Path | Heap on cube | RTT per frame | Typical FPS |
|------|----------------|---------------|-------------|
| HTTP strips H=8 | ~4KB × String | ~30 POSTs | ~0.5–1 |
| **ACSP TCP** | **one scanline (480 B)** | **1 connection** | **5–15+** (Wi‑Fi limited) |

ESP8266 cannot hold a 240×240 RGB565 buffer (~115 KB). ACSP never allocates one: payload is **blitted row-by-row** as TCP data arrives.

## Discovery

```http
GET /api/v1/stream/info
```

```json
{
  "protocol": "acsp",
  "version": 1,
  "tcp_port": 81,
  "udp_port": 82,
  "pixel_format": "rgb565le",
  "max_w": 240,
  "max_h": 240,
  "row_stream": true,
  "fps_x10": 85
}
```

## Wire format (little-endian)

```
offset  size  field
0       4     magic = 0x50534341 ('ACSP')
4       1     version = 1
5       1     cmd
6       2     seq
8       2     x (int16)
10      2     y (int16)
12      2     w (uint16)
14      2     h (uint16)
16      4     payload_len
20      …     payload   (header is 20 bytes total)
```

### Commands

| cmd | name  | payload |
|-----|-------|---------|
| 1   | FRAME | `w*h*2` RGB565 LE row-major |
| 2   | CLEAR | 2 bytes RGB565 (optional) |
| 3   | PING  | empty → reply `PONG` |
| 4   | END   | empty (optional EOF marker) |

### TCP (port 81)

Long-lived connection, `TCP_NODELAY`. Send full 240×240 as **one FRAME** (`w=240,h=240,payload_len=115200`) — server streams SPI per row.

Or send **dirty bands** only (`y`,`h` for changed rows) for higher effective FPS.

### UDP (port 82)

Same header + payload in one datagram. Keep payload ≲ 1500 B (e.g. `h≤3` at `w=240`). Fire-and-forget; drops OK for live video.

## Client tips

1. Connect TCP once; reuse for all frames.
2. Default: full-frame OR dirty-row bands (agentcube-doom does both).
3. Do not use HTTP strips on real hardware unless debugging.
4. Scale / convert on the host (Mac has RAM).
