# agentcube-firmware

Open firmware for **AgentCube** (GeekMagic-class desk cubes).  
Part of [CubeFW](https://github.com/cubefw).

> **Status:** scaffold / stub. Application code and build pipeline will land later.

## VERSION (OTA check)

Root file **[`VERSION`](./VERSION)** is the canonical release metadata.

Firmware (when implemented) will periodically **HTTP GET** this file from the public repo (or a mirror) and compare `version` to the running build. If newer, the cube can show an update notice (and later offer OTA URLs).

### Format (JSON)

| Field | Meaning |
|-------|---------|
| `version` | Semver string, e.g. `0.1.0` |
| `channel` | `stable` / `beta` / … |
| `released` | ISO date |
| `title` / `notes` | Human-readable blurb for the display / UI |
| `firmware_url` | Optional URL to `firmware.bin` |
| `filesystem_url` | Optional URL to LittleFS image |
| `poll_hint_hours` | Suggested check interval |

Example raw URL (after first release on `main`):

```text
https://raw.githubusercontent.com/cubefw/agentcube-firmware/main/VERSION
```

Cube config (planned):

```json
{
  "version_url": "https://raw.githubusercontent.com/cubefw/agentcube-firmware/main/VERSION",
  "version_check_enabled": true
}
```

## Layout (planned)

```
agentcube-firmware/
  VERSION                 # release metadata (required)
  README.md
  docs/
  src/                    # firmware sources (TBD)
  platformio.ini          # TBD
```

## Related

- [agentcube-sim](https://github.com/cubefw/agentcube-sim) — device twin  
- [agentcube-feed](https://github.com/cubefw/agentcube-feed) — pollable display feed  
- [agentcube-python](https://github.com/cubefw/agentcube-python) — Python SDK  
- [agentcube-doom](https://github.com/a2u/agentcube-doom) — PC→cube frame stream demo  

## License

TBD (likely GPL-3.0 if based on GeekMagic Open Firmware, or dual — decide at first real code drop).
