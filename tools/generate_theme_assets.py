"""Export theme artwork from ui-mockups/themes/<theme>/ into firmware assets.

    python tools/generate_theme_assets.py            # every theme
    python tools/generate_theme_assets.py graphite   # one theme

The side displays and the knob show 16-bit (RGB565) colour, which only has
32 or 64 steps per channel; dark gradients turn into visible bands. Every
image is therefore ordered-dithered to RGB565 here. The pattern depends only
on the screen position, so an overlay tile placed at its on-screen offset
dithers exactly like the background under it. The centre P4 ships PNGs and
dithers the same way at boot (center_ui.c).
"""
from pathlib import Path
import shutil
import sys
import zlib

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
THEMES = ROOT / "ui-mockups" / "themes"
SIDE = ROOT / "components" / "side_pages" / "assets"
SPEEDO = ROOT / "components" / "side_display" / "assets"
CLIMATE = ROOT / "components" / "climate_display" / "assets"
KNOB = ROOT / "apps" / "knob_s3" / "main" / "assets" / "rgb565z"
CENTER = ROOT / "apps" / "center_p4" / "main" / "assets" / "themes"

BAYER8 = (
    (0, 32, 8, 40, 2, 34, 10, 42), (48, 16, 56, 24, 50, 18, 58, 26),
    (12, 44, 4, 36, 14, 46, 6, 38), (60, 28, 52, 20, 62, 30, 54, 22),
    (3, 35, 11, 43, 1, 33, 9, 41), (51, 19, 59, 27, 49, 17, 57, 25),
    (15, 47, 7, 39, 13, 45, 5, 37), (63, 31, 55, 23, 61, 29, 53, 21),
)

# Air control overlay tiles and where they sit on the 480x480 screen.
AIR_TILES = {
    **{name: (124, 44) for name in ("sel_all", "sel_front", "sel_rear", "sel_fl",
                                    "sel_fr", "sel_rl", "sel_rr")},
    "pressed_prev": (44, 82), "pressed_next": (368, 82),
    "pressed_up": (125, 203), "pressed_down": (125, 279),
    "pressed_airout": (105, 359), "pressed_exit": (241, 359),
}

# Hand-made exports with no matching source yet; left untouched.
KEEP = {
    ("classic", "climate"),          # bakes in demo values; page is being redone
    ("classic", "knob:screen_source_*"),
}


def _level_tables():
    """For each Bayer threshold, map an 8-bit value to its 5- and 6-bit level."""
    tables = []
    for threshold in range(64):
        offset = (threshold + 0.5) / 64.0 - 0.5
        five = bytes(max(0, min(31, round(v * 31 / 255 + offset))) for v in range(256))
        six = bytes(max(0, min(63, round(v * 63 / 255 + offset))) for v in range(256))
        tables.append((five, six))
    return tables


LEVELS = _level_tables()


def dithered_rgb565(source: Path, size: tuple[int, int] | None = None,
                    origin: tuple[int, int] = (0, 0), big_endian: bool = False) -> bytes:
    """Side displays (LVGL) take little-endian pixels; the knob's SPI panel
    takes them big-endian."""
    image = Image.open(source).convert("RGB")
    if size and image.size != size:
        raise ValueError(f"{source} is {image.size}, expected {size}")
    width, height = image.size
    pixels = image.load()
    output = bytearray(width * height * 2)
    offset = 0
    for y in range(height):
        row = BAYER8[(y + origin[1]) & 7]
        for x in range(width):
            five, six = LEVELS[row[(x + origin[0]) & 7]]
            red, green, blue = pixels[x, y]
            value = (five[red] << 11) | (six[green] << 5) | five[blue]
            high, low = value >> 8, value & 0xFF
            output[offset:offset + 2] = (high, low) if big_endian else (low, high)
            offset += 2
    return bytes(output)


def export(source: Path, destination: Path, **options) -> None:
    """RGB565 shipped zlib-compressed; the board inflates it before drawing."""
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(zlib.compress(dithered_rgb565(source, **options), 9))


def copy_png(source: Path, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination)


def export_theme(theme: str) -> None:
    source = THEMES / theme
    prefix = "" if theme == "classic" else f"{theme}_"
    screen = (480, 480)

    side_source = source / "side_480_round.png"
    if theme == "classic":
        side_source = SIDE / "source" / "data_page" / "side_480_round.png"
    export(side_source, SIDE / f"{prefix}side_480_rgb565.z", size=screen)
    export(source / "air_480_round.png", SIDE / f"{prefix}air_480_rgb565.z", size=screen)
    export(source / "speedo_480_round.png", SPEEDO / f"{prefix}speedo_480_rgb565.z", size=screen)
    if (theme, "climate") not in KEEP:
        export(source / "climate480" / "climate_480_bg.png",
               CLIMATE / f"{prefix}climate_480_rgb565.z", size=screen)
    export(source / "airctl" / "control_480_bg.png",
           SIDE / "airctl" / f"{prefix}control_480_bg.z", size=screen)
    for name, origin in AIR_TILES.items():
        export(source / "airctl" / "tiles" / f"{name}.png",
               SIDE / "airctl" / f"{prefix}{name}.z", origin=origin)

    pages = sorted(path.stem for path in KNOB.glob("*.z") if not path.stem.startswith("graphite_"))
    exported = 0
    for name in pages:
        page_source = source / "knob_ui" / f"{name}.png"
        if (theme, "knob:screen_source_*") in KEEP and name.startswith("screen_source_"):
            continue
        if not page_source.exists():
            raise FileNotFoundError(f"{theme} knob page missing: {page_source}")
        export(page_source, KNOB / f"{prefix}{name}.z", size=(240, 240), big_endian=True)
        exported += 1

    # The P4 decodes PNGs itself and dithers them at boot.
    if theme != "classic":
        center = CENTER / theme
        copy_png(source / "tach_ek_800.png", center / f"{prefix}tach_ek_800.png")
        copy_png(source / "airctl" / "pressure_800_bg.png",
                 center / "airctl" / f"{prefix}pressure_800_bg.png")
        for name in ("car_none", "car_all", "car_front", "car_rear", "car_fl", "car_fr",
                     "car_rl", "car_rr", "comp_off", "comp_auto", "comp_run"):
            copy_png(source / "airctl" / "tiles" / f"{name}.png",
                     center / "airctl" / f"{prefix}{name}.png")

    print(f"{theme}: side, speedo, air and climate images plus {exported} knob pages")


def main() -> None:
    themes = sys.argv[1:] or sorted(path.name for path in THEMES.iterdir() if path.is_dir())
    for theme in themes:
        export_theme(theme)


if __name__ == "__main__":
    main()
