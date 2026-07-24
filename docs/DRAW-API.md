# Draw API reference

See root [README.md](../README.md#draw-api).

## Batch command `type` values

`clear`, `text`, `pixel`, `line`, `rect`, `circle`, `triangle`, `ellipse`, `roundrect`

## Frame headers

| Header | Default | Meaning |
|--------|---------|---------|
| X-Frame-X | 0 | left |
| X-Frame-Y | 0 | top |
| X-Frame-W | 240 | width |
| X-Frame-H | 240 | height (use ≤20–24 on ESP8266) |

Body: little-endian RGB565, row-major, `W*H*2` bytes.
