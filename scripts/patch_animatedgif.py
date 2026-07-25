# Shrink AnimatedGIF RAM for ESP8266 (~24KB → ~14KB struct).
# Applied each build if the lib header is present.
Import("env")
from pathlib import Path

def patch_animatedgif():
    roots = [
        Path(env["PROJECT_DIR"]) / ".pio" / "libdeps" / "esp12e" / "AnimatedGIF" / "src" / "AnimatedGIF.h",
        Path(env["PROJECT_LIBDEPS_DIR"]) / "esp12e" / "AnimatedGIF" / "src" / "AnimatedGIF.h",
    ]
    for p in roots:
        if not p.is_file():
            continue
        text = p.read_text(encoding="utf-8", errors="replace")
        orig = text
        # Prefer smaller LZW dictionary + 240-wide line buffer for ST7789 cube
        text = text.replace("#define MAX_CODE_SIZE 12", "#define MAX_CODE_SIZE 11")
        text = text.replace("#define MAX_WIDTH 480", "#define MAX_WIDTH 240")
        if text != orig:
            p.write_text(text, encoding="utf-8")
            print(f"[patch_animatedgif] Patched {p} (MAX_CODE_SIZE=11, MAX_WIDTH=240)")
        else:
            print(f"[patch_animatedgif] Already patched or markers missing: {p}")
        return
    print("[patch_animatedgif] AnimatedGIF.h not found yet (will need rebuild after lib install)")

patch_animatedgif()
