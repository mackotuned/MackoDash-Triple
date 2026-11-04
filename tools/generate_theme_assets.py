"""Export theme artwork from ui-mockups/themes/<theme>/ into firmware assets.

    python tools/generate_theme_assets.py            # every theme
    python tools/generate_theme_assets.py graphite   # one theme

The side displays and the knob show 16-bit (RGB565) colour, which only has
32 or 64 steps per channel; dark gradients turn into visible bands. Every
image is therefore ordered-dithered to RGB565 here. The pattern depends only
on the screen position, so a tile exported with its on-screen `origin`
dithers exactly like the background under it. The centre P4 ships PNGs and
dithers the same way at boot (center_ui.c).

Air Ride, Pressure and Climate pages are drawn by the firmware from the
theme colours, so they need no artwork here.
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
KNOB = ROOT / "apps" / "knob_s3" / "main" / "assets" / "rgb565z"
CENTER = ROOT / "apps" / "center_p4" / "main" / "assets" / "themes"
SD_THEMES = ROOT / "sd_themes"

# Themes that live on the SD cards: source art -> the file each board loads.
# Files are raw little-endian RGB565 (dithered), pushed with tools/theme_push.py.
# Civic EK has one SD folder per trim (sd_themes/civic_ek_<trim>), its art in
# ui-mockups/themes/civic_ek/<trim>/.
CIVIC_EK_FILES = [("tach_800.png", "tach_800.rgb565", (800, 800)),
                  ("speedo_480.png", "speedo_480.rgb565", (480, 480)),
                  ("fueltemp_480.png", "fueltemp_480.rgb565", (480, 480)),
                  # swapped layout: speedo on the centre, tach on the left
                  ("speedo_800.png", "speedo_800.rgb565", (800, 800)),
                  ("tach_480.png", "tach_480.rgb565", (480, 480))]
CIVIC_EK_TRIMS = ("ex", "si", "type_r", "spoon", "rd1", "mugen")
SD_THEME_FILES = {f"civic_ek_{trim}": CIVIC_EK_FILES for trim in CIVIC_EK_TRIMS}
SD_THEME_SOURCES = {f"civic_ek_{trim}": THEMES / "civic_ek" / trim for trim in CIVIC_EK_TRIMS}
# Audi B6: tach on the left, speedo on the right, the DIS frame on the centre.
SD_THEME_FILES["audi_b6"] = [("tach_480.png", "tach_480.rgb565", (480, 480)),
                             ("speedo_480.png", "speedo_480.rgb565", (480, 480)),
                             ("dis_800.png", "dis_800.rgb565", (800, 800))]

BAYER8 = (
    (0, 32, 8, 40, 2, 34, 10, 42), (48, 16, 56, 24, 50, 18, 58, 26),
    (12, 44, 4, 36, 14, 46, 6, 38), (60, 28, 52, 20, 62, 30, 54, 22),
    (3, 35, 11, 43, 1, 33, 9, 41), (51, 19, 59, 27, 49, 17, 57, 25),
    (15, 47, 7, 39, 13, 45, 5, 37), (63, 31, 55, 23, 61, 29, 53, 21),
)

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


def export_sd_theme(theme: str) -> None:
    source = SD_THEME_SOURCES.get(theme, THEMES / theme)
    target = SD_THEMES / theme
    target.mkdir(parents=True, exist_ok=True)
    for art, name, size in SD_THEME_FILES[theme]:
        (target / name).write_bytes(dithered_rgb565(source / art, size=size))
    print(f"{theme}: {len(SD_THEME_FILES[theme])} SD files in {target.relative_to(ROOT)}")


def export_theme(theme: str) -> None:
    if theme == "civic_ek":  # every trim
        for trim in CIVIC_EK_TRIMS:
            export_sd_theme(f"civic_ek_{trim}")
        return
    if theme in SD_THEME_FILES:
        export_sd_theme(theme)
        return
    source = THEMES / theme
    prefix = "" if theme == "classic" else f"{theme}_"
    screen = (480, 480)

    side_source = source / "side_480_round.png"
    if theme == "classic":
        side_source = SIDE / "source" / "data_page" / "side_480_round.png"
    export(side_source, SIDE / f"{prefix}side_480_rgb565.z", size=screen)
    export(source / "speedo_480_round.png", SPEEDO / f"{prefix}speedo_480_rgb565.z", size=screen)

    # The classic knob pages name the set; every theme has the same pages.
    pages = sorted(path.stem for path in (THEMES / "classic" / "knob_ui").glob("*.png"))
    for old in KNOB.glob(f"{prefix}*.z"):           # pages that no longer exist
        if not prefix and old.stem.startswith("graphite_"):
            continue
        if old.stem[len(prefix):] not in pages:
            old.unlink()
    exported = 0
    for name in pages:
        page_source = source / "knob_ui" / f"{name}.png"
        if not page_source.exists():
            raise FileNotFoundError(f"{theme} knob page missing: {page_source}")
        export(page_source, KNOB / f"{prefix}{name}.z", size=(240, 240), big_endian=True)
        exported += 1

    # Textured backdrop for the pages the firmware draws itself.
    if (source / "face_480_round.png").exists():
        export(source / "face_480_round.png", SIDE / f"{prefix}face_480_rgb565.z", size=screen)
        copy_png(source / "face_800_round.png", CENTER.parent / f"{prefix}face_800_round.png")

    # The P4 decodes PNGs itself and dithers them at boot.
    if theme != "classic":
        copy_png(source / "tach_ek_800.png", CENTER / theme / f"{prefix}tach_ek_800.png")

    print(f"{theme}: side and speedo faces plus {exported} knob pages")


def main() -> None:
    themes = sys.argv[1:] or sorted(path.name for path in THEMES.iterdir() if path.is_dir())
    for theme in themes:
        export_theme(theme)


if __name__ == "__main__":
    main()
