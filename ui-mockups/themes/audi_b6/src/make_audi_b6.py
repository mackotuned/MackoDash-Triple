"""Audi A4 B6 theme previews.

  left   480 : tachometer, 0-8 (x1000), red from the redline, the maroon LCD
               with the clock and date at the bottom
  right  480 : speedometer, MPH with the red km/h ring inside, the LCD with
               trip and odometer
  center 800 : the DIS: a framed red dot-matrix LCD on black, with the
               B6's pages and warnings

Black faces, DIN-style numerals (Bahnschrift), glowing red needles. The
firmware draws the needles and LCD contents; *_preview.png add samples.

    python make_audi_b6.py
"""
import math
import os

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

SS = 3
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.dirname(HERE)
DIN = "C:/Windows/Fonts/bahnschrift.ttf"

WHITE = (240, 240, 236)
RED = (238, 36, 30)          # red zone print and km/h ring
NEEDLE = (255, 48, 66)       # the lit needle, pink-red
LCD_BG = (58, 6, 10)         # maroon LCD glass
LCD_ON = (255, 58, 40)       # lit segments
LCD_OFF = (82, 14, 16)       # unlit segments, faintly visible
DIS_ORANGE = (255, 150, 20)  # yellow-class warnings
SWEEP = (-125, 125)          # degrees clockwise from 12 o'clock
LCD_BOX = (170, 352, 310, 414)  # at the foot of the dial, as on the B6  # the LCD window under each dial (480 px)


def polar(c, r, deg):
    a = math.radians(deg - 90)
    return c[0] + r * math.cos(a), c[1] + r * math.sin(a)


def din(px, weight="SemiBold"):
    f = ImageFont.truetype(DIN, int(px))
    try:
        f.set_variation_by_name(weight)
    except Exception:
        pass
    return f


class Canvas:
    def __init__(self, size, bg=(8, 8, 9)):
        self.size = size
        self.S = size * SS
        self.img = Image.new("RGB", (self.S, self.S), bg)

    def s(self, v):
        return v * SS

    def ink(self, color, fn, soften=0.3):
        mask = Image.new("L", self.img.size, 0)
        fn(ImageDraw.Draw(mask))
        if soften:
            mask = mask.filter(ImageFilter.GaussianBlur(SS * soften))
        self.img = Image.composite(Image.new("RGB", self.img.size, color), self.img, mask)

    def text(self, xy, txt, px, color, weight="SemiBold", anchor="mm"):
        f = din(self.s(px), weight)
        self.ink(color, lambda d: d.text((self.s(xy[0]), self.s(xy[1])), txt, font=f, fill=255, anchor=anchor))

    def tick(self, c, r0, r1, deg, width, color):
        self.ink(color, lambda d: d.line([polar((self.s(c[0]), self.s(c[1])), self.s(r0), deg),
                                          polar((self.s(c[0]), self.s(c[1])), self.s(r1), deg)],
                                         fill=255, width=int(self.s(width))))

    def save(self, path):
        out = self.img.resize((self.size, self.size), Image.LANCZOS)
        out.save(path)
        return out


def face(size):
    """Black dial with a faint lift toward the centre and a thin dark
    bezel ring at the screen's edge."""
    cv = Canvas(size)
    S = cv.S
    y, x = np.mgrid[0:S, 0:S].astype(np.float32)
    r = np.hypot(x - S / 2, y - S / 2) / (S / 2)
    base = 6 + 10 * np.clip(1 - r, 0, 1) ** 1.5
    grain = np.random.default_rng(3).normal(0, 1.0, (S, S))
    v = np.clip(base + grain, 0, 255).astype(np.uint8)
    cv.img = Image.merge("RGB", [Image.fromarray(v)] * 3)
    ring = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(ring)
    d.ellipse([0, 0, S - 1, S - 1], fill=255)
    d.ellipse([cv.s(7), cv.s(7), S - cv.s(7), S - cv.s(7)], fill=0)
    cv.img = Image.composite(Image.new("RGB", (S, S), (34, 34, 37)), cv.img,
                             ring.filter(ImageFilter.GaussianBlur(SS)))
    return cv


def lcd_window(cv, box):
    """The maroon LCD rectangle, inset with a black surround."""
    x0, y0, x1, y1 = box
    d = ImageDraw.Draw(cv.img)
    d.rounded_rectangle([cv.s(x0 - 4), cv.s(y0 - 4), cv.s(x1 + 4), cv.s(y1 + 4)], radius=cv.s(5), fill=(18, 18, 20))
    d.rounded_rectangle([cv.s(x0), cv.s(y0), cv.s(x1), cv.s(y1)], radius=cv.s(3), fill=LCD_BG)


SEGS = {  # 7-segment digits: a b c d e f g
    "0": "abcdef", "1": "bc", "2": "abged", "3": "abgcd", "4": "fgbc", "5": "afgcd",
    "6": "afgedc", "7": "abc", "8": "abcdefg", "9": "abcdfg", ":": ":", ".": ".", " ": "", "-": "g",
}


def seg_width(h, txt):
    """Width seven_seg() takes for txt at digit height h."""
    w, t = h * 0.52, h * 0.13
    return sum(t * 2.2 if ch == ":" else t * 1.4 if ch == "." else w + t * 2.2 for ch in txt) - t * 2.2


def seven_seg_right(cv, right, y, h, txt, **kw):
    return seven_seg(cv, right - seg_width(h, txt), y, h, txt, **kw)


# LCD fields: (name, x, y, digit height, template). '8' is a digit cell,
# ':' and '.' are always lit. Cells sit on whole pixels so the firmware's
# lit digits land exactly on the face's ghost segments.
FIELDS = {
    "tach": [("clock", 204, 360, 22, "88:88"), ("date", 190, 390, 14, "88.88.8888")],
    "speedo": [("trip", 240, 358, 18, "888.8"), ("odo", 223, 388, 16, "888888")],
}


def field_cells(x, h, template):
    """(char, x) of each cell, advancing on whole pixels."""
    w, t = h * 0.52, h * 0.13
    cells, cx = [], float(x)
    for ch in template:
        cells.append((ch, int(round(cx))))
        cx += t * 2.2 if ch == ":" else t * 1.4 if ch == "." else w + t * 2.2
    return cells


def bake_field(cv, field):
    """The face's part: ghost segments in every digit cell, punctuation lit."""
    _, x, y, h, template = field
    for ch, cx in field_cells(x, h, template):
        if ch == "8":
            seven_seg(cv, cx, y, h, " ")
        else:
            seven_seg(cv, cx, y, h, ch, ghost=False)


def show_field(cv, field, text):
    """Lit digits of text (right-aligned in the field's digit cells)."""
    _, x, y, h, template = field
    cells = [(ch, cx) for ch, cx in field_cells(x, h, template) if ch == "8"]
    text = text.rjust(len(cells))
    for (ch, cx), digit in zip(cells, text):
        if digit != " ":
            seven_seg(cv, cx, y, h, digit, ghost=False)


def seven_seg(cv, x, y, h, txt, color=LCD_ON, ghost=True):
    """Segment digits, top-left at (x, y), digit height h, slight slant."""
    w, t, slant = h * 0.52, h * 0.13, 0.08
    cx = x
    for ch in txt:
        if ch in ":.":
            def dots(d, cx=cx, ch=ch):
                r = t * 0.6
                pts = [(cx + t, y + h * 0.3), (cx + t, y + h * 0.75)] if ch == ":" else [(cx + t * 0.3, y + h - r)]
                for px, py in pts:
                    d.ellipse([cv.s(px - r), cv.s(py - r), cv.s(px + r), cv.s(py + r)], fill=255)
            cv.ink(color, dots, soften=0.4)
            cx += t * 2.2 if ch == ":" else t * 1.4
            continue
        lit = SEGS.get(ch, "")

        def seg(d, name, cx=cx):
            hx = lambda yy: (h - (yy - y)) * slant  # lean right going up
            spans = {"a": ((cx, y), (cx + w, y)), "g": ((cx, y + h / 2), (cx + w, y + h / 2)),
                     "d": ((cx, y + h), (cx + w, y + h)), "f": ((cx, y), (cx, y + h / 2)),
                     "b": ((cx + w, y), (cx + w, y + h / 2)), "e": ((cx, y + h / 2), (cx, y + h)),
                     "c": ((cx + w, y + h / 2), (cx + w, y + h))}
            (ax, ay), (bx, by) = spans[name]
            g = t * 0.6
            if ay == by:
                pts = [(ax + g, ay), (ax + g + t / 2, ay - t / 2), (bx - g - t / 2, by - t / 2), (bx - g, by),
                       (bx - g - t / 2, by + t / 2), (ax + g + t / 2, ay + t / 2)]
            else:
                pts = [(ax, ay + g), (ax + t / 2, ay + g + t / 2), (bx + t / 2, by - g - t / 2), (bx, by - g),
                       (bx - t / 2, by - g - t / 2), (ax - t / 2, ay + g + t / 2)]
            d.polygon([(cv.s(px + hx(py)), cv.s(py)) for px, py in pts], fill=255)
        if ghost:
            cv.ink(LCD_OFF, lambda d: [seg(d, n) for n in "abcdefg"], soften=0.3)
        cv.ink(color, lambda d: [seg(d, n) for n in lit], soften=0.3)
        cx += w + t * 2.2
    return cx


def glow(img, color, mask, radius, strength):
    halo = mask.filter(ImageFilter.GaussianBlur(radius)).point(lambda v: int(v * strength))
    return Image.composite(Image.new("RGB", img.size, color), img, halo)


def needle(img, c, length, tail, deg, width):
    """Lit red needle with a pale core and a soft glow (preview only)."""
    big = img.resize((img.width * SS, img.height * SS), Image.BICUBIC)
    cc = (c[0] * SS, c[1] * SS)
    tip, back = polar(cc, length * SS, deg), polar(cc, -tail * SS, deg)
    side = width * SS / 2
    pts = [polar(back, side, deg - 90), polar(tip, side * 0.35, deg - 90),
           polar(tip, side * 0.35, deg + 90), polar(back, side, deg + 90)]
    mask = Image.new("L", big.size, 0)
    ImageDraw.Draw(mask).polygon(pts, fill=255)
    big = glow(big, NEEDLE, mask, SS * 6, 0.55)
    big = Image.composite(Image.new("RGB", big.size, NEEDLE), big, mask)
    core = Image.new("L", big.size, 0)
    ImageDraw.Draw(core).line([polar(cc, 30 * SS, deg), polar(cc, (length - 10) * SS, deg)], fill=255,
                              width=max(1, int(side * 0.5)))
    big = Image.composite(Image.new("RGB", big.size, (255, 170, 170)), big,
                          core.filter(ImageFilter.GaussianBlur(SS)).point(lambda v: int(v * 0.6)))
    return big.resize(img.size, Image.LANCZOS)


def cap(img, c, r):
    """Black needle cap centred on the pivot, a grey rim and a soft top
    sheen, covering the needle's tail."""
    big = img.resize((img.width * SS, img.height * SS), Image.BICUBIC)
    x, y, R = c[0] * SS, c[1] * SS, r * SS
    d = ImageDraw.Draw(big)
    d.ellipse([x - R, y - R, x + R, y + R], fill=(58, 58, 62))
    d.ellipse([x - R * 0.88, y - R * 0.88, x + R * 0.88, y + R * 0.88], fill=(16, 16, 18))
    sheen = Image.new("L", big.size, 0)
    ImageDraw.Draw(sheen).ellipse([x - R * 0.6, y - R * 0.75, x + R * 0.6, y - R * 0.05], fill=60)
    sheen = sheen.filter(ImageFilter.GaussianBlur(R * 0.25))
    big = Image.composite(Image.new("RGB", big.size, (90, 90, 96)), big, sheen)
    return big.resize(img.size, Image.LANCZOS)


def scale(cv, top, step_minor, step_major, label_every, red_from, numeral_px, fmt, red_numerals=True):
    """Ticks and numerals round the rim, red from red_from."""
    c = (240, 240)
    deg = lambda v: SWEEP[0] + (SWEEP[1] - SWEEP[0]) * v / top
    v = 0
    while v <= top + 1e-6:
        color = RED if red_from is not None and v >= red_from else WHITE
        if abs(v / step_major - round(v / step_major)) < 1e-6:
            cv.tick(c, 222, 200, deg(v), 4.2, color)
        else:
            cv.tick(c, 222, 211, deg(v), 2.2, color)
        v += step_minor
    v = 0
    while v <= top + 1e-6:
        color = RED if red_numerals and red_from is not None and v >= red_from else WHITE
        x, y = polar(c, 176, deg(v))
        cv.text((x, y), fmt(v), numeral_px, color)
        v += label_every
    return deg


def tachometer(redline=7000):
    cv = face(480)
    top = 8000
    deg = scale(cv, top, 250, 1000, 1000, redline, 38, lambda v: str(int(v // 1000)))
    cv.text((240, 140), "1/min x 1000", 13, WHITE, "Regular")
    lcd_window(cv, LCD_BOX)
    for field in FIELDS["tach"]:
        bake_field(cv, field)
    out = cv.save(os.path.join(OUT, "tach_480.png"))
    # preview: clock and date in the LCD, needle at 3,200
    pv = Canvas(480)
    pv.img = out.resize((480 * SS, 480 * SS), Image.BICUBIC)
    clock, date = FIELDS["tach"]
    show_field(pv, clock, "1203")
    show_field(pv, date, "04162015")
    prev = pv.img.resize((480, 480), Image.LANCZOS)
    prev = needle(prev, (240, 240), 205, 22, deg(3200), 9)
    prev = cap(prev, (240, 240), 26)
    prev.save(os.path.join(OUT, "tach_480_preview.png"))


def speedometer():
    cv = face(480)
    top = 160
    deg = scale(cv, top, 5, 10, 20, None, 34, lambda v: str(int(v)))
    # inner km/h ring in red, every 30 km/h
    c = (240, 240)
    kmh = 30
    while kmh / 1.609344 <= top:
        x, y = polar(c, 128, deg(kmh / 1.609344))
        cv.text((x, y), str(kmh), 15, RED)
        kmh += 30
    cv.text((240, 168), "km/h", 13, RED, "Regular")
    cv.text((350, 300), "MPH", 13, WHITE, "Regular")
    lcd_window(cv, LCD_BOX)
    cv.text((186, 367), "miles", 9, LCD_ON, "Regular")
    for field in FIELDS["speedo"]:
        bake_field(cv, field)
    out = cv.save(os.path.join(OUT, "speedo_480.png"))
    pv = Canvas(480)
    pv.img = out.resize((480 * SS, 480 * SS), Image.BICUBIC)
    trip, odo = FIELDS["speedo"]
    show_field(pv, trip, "00")
    show_field(pv, odo, "130243")
    prev = pv.img.resize((480, 480), Image.LANCZOS)
    prev = needle(prev, (240, 240), 205, 22, deg(55), 9)
    prev = cap(prev, (240, 240), 26)
    prev.save(os.path.join(OUT, "speedo_480_preview.png"))


# ---- DIS (centre) -------------------------------------------------------------
DIS_BOX = (220, 170, 580, 630)   # the LCD on the 800 px centre screen
DOT = 4                          # dot pitch of the dot-matrix (800 px)


def dis_frame():
    """Black screen, grey plastic surround, maroon LCD."""
    cv = Canvas(800, bg=(4, 4, 5))
    x0, y0, x1, y1 = DIS_BOX
    d = ImageDraw.Draw(cv.img)
    d.rounded_rectangle([cv.s(x0 - 22), cv.s(y0 - 22), cv.s(x1 + 22), cv.s(y1 + 22)], radius=cv.s(10),
                        fill=(52, 52, 56))
    d.rounded_rectangle([cv.s(x0 - 14), cv.s(y0 - 14), cv.s(x1 + 14), cv.s(y1 + 14)], radius=cv.s(6),
                        fill=(10, 10, 11))
    d.rectangle([cv.s(x0), cv.s(y0), cv.s(x1), cv.s(y1)], fill=LCD_BG)
    return cv


def dot_matrix(lines, width, height, color, sizes):
    """Text as an LCD dot matrix: drawn at one pixel per dot, then each
    dot becomes a square with a gap. Returns an L mask (800 px units)."""
    cols, rows = width // DOT, height // DOT
    small = Image.new("L", (cols, rows), 0)
    d = ImageDraw.Draw(small)
    for (txt, y, size) in lines:
        f = din(size, "Bold")
        d.text((cols / 2, y / DOT), txt, font=f, fill=255, anchor="mm")
    small = small.point(lambda v: 255 if v > 110 else 0)
    big = small.resize((cols * DOT * SS, rows * DOT * SS), Image.NEAREST)
    grid = Image.new("L", big.size, 0)
    gd = ImageDraw.Draw(grid)
    step, gap = DOT * SS, max(1, SS)
    for gx in range(0, big.width, step):
        for gy in range(0, big.height, step):
            gd.rectangle([gx, gy, gx + step - gap - 1, gy + step - gap - 1], fill=255)
    return ImageChops.multiply(big, grid)


def icon_coolant(d, cx, cy, s, fill=255):
    d.rounded_rectangle([cx - 3 * s, cy - 16 * s, cx + 3 * s, cy + 6 * s], radius=3 * s, fill=fill)
    d.ellipse([cx - 7 * s, cy + 2 * s, cx + 7 * s, cy + 15 * s], fill=fill)
    for k, ln in ((-12, 9), (-6, 6), (0, 9)):
        d.line([cx + 4 * s, cy + k * s, cx + (4 + ln) * s, cy + k * s], fill=fill, width=int(2.4 * s))
    for row in (19, 25):
        pts = [(cx + (i - 18) * s, cy + row * s + math.sin(i / 2.6) * 2 * s) for i in range(37)]
        d.line(pts, fill=fill, width=int(2.4 * s), joint="curve")


def icon_fuel(d, cx, cy, s, fill=255):
    x, y = cx - 12 * s, cy - 18 * s
    d.rounded_rectangle([x, y, x + 18 * s, y + 32 * s], radius=3 * s, fill=fill)
    d.rectangle([x + 4 * s, y + 4 * s, x + 14 * s, y + 12 * s], fill=0)
    d.rectangle([x - 2 * s, y + 32 * s, x + 20 * s, y + 36 * s], fill=fill)
    d.line([x + 18 * s, y + 22 * s, x + 24 * s, y + 22 * s, x + 26 * s, y + 18 * s, x + 26 * s, y + 6 * s],
           fill=fill, width=int(3 * s), joint="curve")


def icon_brake(d, cx, cy, s, fill=255):
    d.ellipse([cx - 16 * s, cy - 16 * s, cx + 16 * s, cy + 16 * s], outline=fill, width=int(3.5 * s))
    d.arc([cx - 24 * s, cy - 22 * s, cx + 24 * s, cy + 22 * s], 120, 240, fill=fill, width=int(3.5 * s))
    d.arc([cx - 24 * s, cy - 22 * s, cx + 24 * s, cy + 22 * s], -60, 60, fill=fill, width=int(3.5 * s))
    d.rectangle([cx - 2.5 * s, cy - 10 * s, cx + 2.5 * s, cy + 3 * s], fill=fill)
    d.rectangle([cx - 2.5 * s, cy + 6 * s, cx + 2.5 * s, cy + 10 * s], fill=fill)


def icon_oil(d, cx, cy, s, fill=255):
    d.polygon([(cx - 22 * s, cy - 2 * s), (cx + 6 * s, cy - 2 * s), (cx + 20 * s, cy - 10 * s),
               (cx + 20 * s, cy - 6 * s), (cx + 8 * s, cy + 10 * s), (cx - 22 * s, cy + 10 * s)], fill=fill)
    d.rectangle([cx - 30 * s, cy - 4 * s, cx - 22 * s, cy], fill=fill)
    d.rectangle([cx - 12 * s, cy - 10 * s, cx - 4 * s, cy - 2 * s], fill=fill)
    d.ellipse([cx + 22 * s, cy + 4 * s, cx + 27 * s, cy + 11 * s], fill=fill)


def dis_page(name, items):
    """One DIS page: items are ('text', str, y, size, color) or
    ('icon', fn, y, color) and ('rule', y, color) in LCD units (px)."""
    cv = dis_frame()
    x0, y0, x1, y1 = DIS_BOX
    w, h = x1 - x0, y1 - y0
    for item in items:
        kind = item[0]
        if kind == "text":
            _, txt, y, size, color = item
            mask = dot_matrix([(txt, y, size / DOT * 1.0)], w, h, color, None)
            layer = Image.new("L", cv.img.size, 0)
            layer.paste(mask, (cv.s(x0), cv.s(y0)))
            cv.img = glow(cv.img, color, layer, SS * 4, 0.35)
            cv.img = Image.composite(Image.new("RGB", cv.img.size, color), cv.img, layer)
        elif kind == "icon":
            _, fn, y, color = item
            layer = Image.new("L", cv.img.size, 0)
            fn(ImageDraw.Draw(layer), cv.s(400), cv.s(y0 + y), 2.6 * SS)
            cv.img = glow(cv.img, color, layer, SS * 5, 0.4)
            cv.img = Image.composite(Image.new("RGB", cv.img.size, color), cv.img, layer)
        elif kind == "rule":
            _, y, color = item
            cv.ink(color, lambda d: d.rectangle([cv.s(x0 + 16), cv.s(y0 + y), cv.s(x1 - 16), cv.s(y0 + y + 4)], fill=255))
    return cv.save(os.path.join(OUT, f"dis_{name}.png"))


def dis_pages():
    pages = {
        "coolant": [("icon", icon_fuel, 95, DIS_ORANGE), ("rule", 190, LCD_ON),
                    ("icon", icon_coolant, 290, LCD_ON), ("text", "COOLANT", 400, 44, LCD_ON)],
        "brake": [("text", "SENSOR", 95, 40, DIS_ORANGE), ("rule", 190, LCD_ON),
                  ("icon", icon_brake, 290, LCD_ON), ("text", "BRAKE", 400, 44, LCD_ON)],
        "clutch": [("text", "PRESS", 120, 44, LCD_ON), ("text", "CLUTCH", 175, 44, LCD_ON),
                   ("text", "PEDAL", 230, 44, LCD_ON), ("text", "TO START", 285, 44, LCD_ON),
                   ("text", "ENGINE", 340, 44, LCD_ON)],
        "info": [("text", "GEAR 3", 80, 44, LCD_ON), ("rule", 140, LCD_ON),
                 ("text", "+91°F", 210, 56, LCD_ON), ("rule", 280, LCD_ON),
                 ("text", "90 mph", 350, 56, LCD_ON)],
    }
    dis_frame().save(os.path.join(OUT, "dis_800.png"))
    return {name: dis_page(name, items) for name, items in pages.items()}


def sheet(pages):
    tach = Image.open(os.path.join(OUT, "tach_480_preview.png"))
    speedo = Image.open(os.path.join(OUT, "speedo_480_preview.png"))
    out = Image.new("RGB", (480 * 2 + 800 + 40, 800), (16, 16, 18))
    out.paste(tach, (0, 160))
    out.paste(pages["coolant"], (500, 0))
    out.paste(speedo, (1320, 160))
    out.save(os.path.join(OUT, "preview_sheet.png"))
    row = Image.new("RGB", (400 * 4 + 30, 400), (16, 16, 18))
    for i, name in enumerate(("coolant", "brake", "clutch", "info")):
        row.paste(pages[name].resize((400, 400), Image.LANCZOS), (i * 410, 0))
    row.save(os.path.join(OUT, "dis_pages_sheet.png"))


def main():
    tachometer()
    speedometer()
    pages = dis_pages()
    sheet(pages)
    print("wrote", OUT)


if __name__ == "__main__":
    main()
