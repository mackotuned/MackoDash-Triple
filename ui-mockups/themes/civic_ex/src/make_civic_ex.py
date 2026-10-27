"""
2000 Civic EX (EK) cluster, split across the three round screens.

  center 800 : tachometer 0-8 x1000 r/min, red from 7, odometer LCD window
  left   480 : speedometer (MPH)
  right  480 : fuel (left) and coolant temperature (right), as in the EK pod

Charcoal faces, a periwinkle scale band under white ticks, rounded white
numerals, white needles on black hubs. The firmware draws the needles,
hubs and odometer digits; the *_preview.png files add them for checking.

Font: Varela Round (SIL OFL, see OFL.txt), the closest open match to
Honda's rounded EK numerals.

Outputs (in the theme folder):
  tach_800.png, speedo_480.png, fueltemp_480.png   - backgrounds
  *_preview.png                                    - with needles, for review
  layout.json                                      - angles and boxes for LVGL
"""
import json
import math
import os
import random

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

SS = 3
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.dirname(HERE)
FONT = os.path.join(HERE, "VarelaRound-Regular.ttf")

FACE_CENTER = (66, 66, 71)
FACE_EDGE = (40, 40, 44)
BAND = (96, 99, 172)
BAND_DARK = (70, 72, 132)
RED = (226, 86, 58)
INK = (242, 242, 238)
NEEDLE = (238, 238, 234)

SPEEDO_MAX_MPH = 120
SPEEDO_SWEEP = (-128, 128)   # degrees clockwise from 12 o'clock
TACH_SWEEP = (-125, 125)
TACH_RED_FROM = 7000


def polar(c, r, deg):
    a = math.radians(deg - 90)
    return c[0] + r * math.cos(a), c[1] + r * math.sin(a)


def font(px):
    return ImageFont.truetype(FONT, int(px * SS))


class Face:
    """One round screen drawn at SS times its size."""

    def __init__(self, size):
        self.size = size
        self.S = size * SS
        self.c = (self.S / 2, self.S / 2)
        self.img = self._face()
        self.d = ImageDraw.Draw(self.img)

    def s(self, v):
        return v * SS

    def _face(self):
        S, c = self.S, (self.S / 2, self.S / 2)
        # radial charcoal with a soft top-left light, like the real dial
        grad = Image.radial_gradient("L").resize((S, S), Image.BICUBIC)
        light = Image.new("L", (S, S), 0)
        ImageDraw.Draw(light).ellipse([S * 0.18, S * 0.12, S * 0.78, S * 0.66], fill=255)
        light = light.filter(ImageFilter.GaussianBlur(S * 0.16))
        mix = ImageChops.subtract(grad, ImageChops.multiply(light, Image.new("L", (S, S), 90)))
        face = Image.new("RGB", (S, S))
        lut = []
        for ch in range(3):
            a, b = FACE_CENTER[ch], FACE_EDGE[ch]
            lut += [int(a + (b - a) * min(1.0, v / 255 * 1.35)) for v in range(256)]
        face = Image.merge("RGB", [mix] * 3).point(lut)
        # fine matte grain
        rnd = random.Random(7)
        noise = Image.new("L", (S // 2, S // 2))
        noise.putdata([128 + int(rnd.gauss(0, 7)) for _ in range(noise.width * noise.height)])
        noise = noise.resize((S, S), Image.BICUBIC).filter(ImageFilter.GaussianBlur(SS * 0.6))
        face = ImageChops.add(face, Image.merge("RGB", [noise] * 3), scale=1.0, offset=-128)
        # dark bezel ring with an inner shadow
        ring = Image.new("L", (S, S), 0)
        rd = ImageDraw.Draw(ring)
        rd.ellipse([0, 0, S, S], fill=255)
        rd.ellipse([self.s(9), self.s(9), S - self.s(9), S - self.s(9)], fill=0)
        shadow = Image.new("L", (S, S), 0)
        ImageDraw.Draw(shadow).ellipse([0, 0, S, S], fill=200)
        ImageDraw.Draw(shadow).ellipse([self.s(9), self.s(9), S - self.s(9), S - self.s(9)], fill=0)
        shadow = shadow.filter(ImageFilter.GaussianBlur(self.s(9)))
        face = Image.composite(Image.new("RGB", (S, S), (8, 8, 9)), face, shadow)
        face = Image.composite(Image.new("RGB", (S, S), (14, 14, 15)), face, ring)
        return face

    def ink(self, color, draw_fn):
        """Draws into a mask, softens it a touch like print, composites."""
        mask = Image.new("L", self.img.size, 0)
        draw_fn(ImageDraw.Draw(mask))
        mask = mask.filter(ImageFilter.GaussianBlur(SS * 0.35))
        self.img = Image.composite(Image.new("RGB", self.img.size, color), self.img, mask)
        self.d = ImageDraw.Draw(self.img)

    def band(self, c, r_out, r_in, a0, a1, color):
        def draw(d):
            steps = max(8, int(abs(a1 - a0) * 3))
            outer = [polar(c, self.s(r_out), a0 + (a1 - a0) * i / steps) for i in range(steps + 1)]
            inner = [polar(c, self.s(r_in), a1 - (a1 - a0) * i / steps) for i in range(steps + 1)]
            d.polygon(outer + inner, fill=255)
        self.ink(color, draw)

    def tick(self, c, r0, r1, deg, width, color=INK):
        self.ink(color, lambda d: d.line([polar(c, self.s(r0), deg), polar(c, self.s(r1), deg)],
                                         fill=255, width=int(self.s(width))))

    def text(self, xy, txt, px, color=INK, anchor="mm"):
        self.ink(color, lambda d: d.text((self.s(xy[0]), self.s(xy[1])), txt, font=font(px),
                                         fill=255, anchor=anchor))

    def screw(self, xy):
        x, y = self.s(xy[0]), self.s(xy[1])
        r = self.s(5)
        self.d.ellipse([x - r, y - r, x + r, y + r], fill=(16, 16, 17))
        self.d.ellipse([x - r * 0.5, y - r * 0.6, x + r * 0.2, y - r * 0.1], fill=(52, 52, 56))

    def save(self, name):
        out = self.img.resize((self.size, self.size), Image.LANCZOS)
        out.save(os.path.join(OUT, name))
        return out


def needle(img, c, length, tail, deg, width, scale=1):
    """Tapered white needle on a black hub (preview only)."""
    big = img.resize((img.width * SS, img.height * SS), Image.BICUBIC)
    d = ImageDraw.Draw(big)
    cc = (c[0] * SS, c[1] * SS)
    tip = polar(cc, length * SS, deg)
    back = polar(cc, -tail * SS, deg)
    side = width * SS / 2
    left = polar(back, side, deg - 90)
    right = polar(back, side, deg + 90)
    tip_l = polar(tip, side * 0.35, deg - 90)
    tip_r = polar(tip, side * 0.35, deg + 90)
    shadow = Image.new("L", big.size, 0)
    ImageDraw.Draw(shadow).polygon([(p[0] + 6 * SS, p[1] + 8 * SS) for p in (left, tip_l, tip_r, right)], fill=150)
    shadow = shadow.filter(ImageFilter.GaussianBlur(6 * SS))
    big = Image.composite(Image.new("RGB", big.size, (10, 10, 12)), big, shadow)
    d = ImageDraw.Draw(big)
    d.polygon([left, tip_l, tip_r, right], fill=NEEDLE)
    hub = 0.06 * scale * img.width * SS
    d.ellipse([cc[0] - hub, cc[1] - hub, cc[0] + hub, cc[1] + hub], fill=(12, 12, 13))
    d.ellipse([cc[0] - hub * 0.55, cc[1] - hub * 0.75, cc[0] + hub * 0.1, cc[1] - hub * 0.3], fill=(44, 44, 48))
    return big.resize(img.size, Image.LANCZOS)


def angle(value, top, sweep):
    return sweep[0] + (sweep[1] - sweep[0]) * value / top


def tachometer(layout):
    f = Face(800)
    c = f.c
    a_red = angle(TACH_RED_FROM, 8000, TACH_SWEEP)
    f.band(c, 362, 342, TACH_SWEEP[0], a_red, BAND)
    f.band(c, 362, 342, a_red, TACH_SWEEP[1], RED)
    for rpm in range(0, 8001, 250):
        deg = angle(rpm, 8000, TACH_SWEEP)
        if rpm % 1000 == 0:
            f.tick(c, 364, 322, deg, 5.5)
        elif rpm % 500 == 0:
            f.tick(c, 364, 334, deg, 4)
        else:
            f.tick(c, 364, 346, deg, 3)
    for n in range(9):
        deg = angle(n * 1000, 8000, TACH_SWEEP)
        x, y = polar((400, 400), 280, deg)
        f.text((x, y), str(n), 66)
    f.text((400, 262), "x1000r/min", 25)
    # odometer LCD window
    box = (290, 548, 510, 612)
    f.d.rounded_rectangle([f.s(box[0]) - f.s(5), f.s(box[1]) - f.s(5), f.s(box[2]) + f.s(5),
                           f.s(box[3]) + f.s(5)], radius=f.s(8), fill=(20, 20, 22))
    f.d.rounded_rectangle([f.s(v) for v in box], radius=f.s(5), fill=(150, 156, 146))
    for x in (344, 456):
        f.screw((x, 400))
    out = f.save("tach_800.png")
    layout["tach"] = dict(center=[400, 400], sweep_deg=list(TACH_SWEEP), range=[0, 8000],
                          red_from=TACH_RED_FROM, needle_length=330, odometer_box=list(box))
    preview = needle(out, (400, 400), 330, 40, angle(3000, 8000, TACH_SWEEP), 18, scale=1.0)
    d = ImageDraw.Draw(preview)
    d.text(((box[0] + box[2]) / 2, (box[1] + box[3]) / 2), "052724", font=ImageFont.truetype(FONT, 46),
           fill=(32, 36, 32), anchor="mm")
    preview.save(os.path.join(OUT, "tach_800_preview.png"))


def speedometer(layout):
    f = Face(480)
    c = f.c
    f.band(c, 220, 202, SPEEDO_SWEEP[0], SPEEDO_SWEEP[1], BAND)
    for mph in range(0, SPEEDO_MAX_MPH + 1, 5):
        deg = angle(mph, SPEEDO_MAX_MPH, SPEEDO_SWEEP)
        if mph % 20 == 0:
            f.tick(c, 222, 192, deg, 4)
        elif mph % 10 == 0:
            f.tick(c, 222, 200, deg, 3)
        else:
            f.tick(c, 222, 210, deg, 2.2)
    for mph in range(0, SPEEDO_MAX_MPH + 1, 20):
        x, y = polar((240, 240), 160, angle(mph, SPEEDO_MAX_MPH, SPEEDO_SWEEP))
        f.text((x, y), str(mph), 36)
    f.text((240, 150), "MPH", 22)
    for x in (204, 276):
        f.screw((x, 240))
    out = f.save("speedo_480.png")
    layout["speedo"] = dict(center=[240, 240], sweep_deg=list(SPEEDO_SWEEP), range=[0, SPEEDO_MAX_MPH],
                            needle_length=196)
    needle(out, (240, 240), 196, 20, angle(45, SPEEDO_MAX_MPH, SPEEDO_SWEEP), 12, scale=0.9).save(
        os.path.join(OUT, "speedo_480_preview.png"))


def fuel_temp(layout):
    f = Face(480)
    fuel_c, temp_c = (104, 244), (376, 244)
    fuel_sweep = (40, 140)    # F at the top, E at the bottom, on the right of the hub
    temp_sweep = (-40, -140)  # H at the top, C at the bottom, on the left of the hub
    r_out, r_in = 98, 88
    for hub, sweep, low_red in ((fuel_c, fuel_sweep, True), (temp_c, temp_sweep, False)):
        a0, a1 = sorted(sweep)
        hub = (f.s(hub[0]), f.s(hub[1]))  # band and tick work in supersampled pixels
        f.band(hub, r_out, r_in, a0, a1, BAND)
        for i in range(5):
            deg = sweep[0] + (sweep[1] - sweep[0]) * i / 4
            red = (low_red and i == 4) or (not low_red and i == 0)
            f.tick(hub, r_out + 2, r_in - (10 if i % 2 == 0 else 2), deg, 4 if i % 2 == 0 else 2.5,
                   RED if red else INK)
    f.text(polar(fuel_c, 124, fuel_sweep[0]), "F", 26)
    f.text(polar(fuel_c, 124, fuel_sweep[1]), "E", 26)
    f.text(polar(temp_c, 124, temp_sweep[0]), "H", 26)
    f.text(polar(temp_c, 124, temp_sweep[1]), "C", 26)

    def pump(d):  # fuel pump icon
        x, y, s = f.s(140), f.s(258), SS
        d.rounded_rectangle([x, y, x + 18 * s, y + 30 * s], radius=3 * s, outline=255, width=int(3 * s))
        d.rectangle([x + 4 * s, y + 5 * s, x + 14 * s, y + 12 * s], fill=255)
        d.line([x + 18 * s, y + 8 * s, x + 25 * s, y + 13 * s, x + 25 * s, y + 26 * s], fill=255, width=int(3 * s))

    def coolant(d):  # thermometer in waves
        x, y, s = f.s(336), f.s(254), SS
        d.line([x, y, x, y + 26 * s], fill=255, width=int(4 * s))
        d.ellipse([x - 6 * s, y + 24 * s, x + 6 * s, y + 36 * s], fill=255)
        for k in (8, 14):
            d.line([x + 3 * s, y + k * s, x + 10 * s, y + k * s], fill=255, width=int(2 * s))
        for yy in (y + 40 * s, y + 46 * s):
            pts = [(x - 16 * s + i * s, yy + math.sin(i / 3) * 2 * s) for i in range(33)]
            d.line(pts, fill=255, width=int(2 * s))
    f.ink(INK, pump)
    f.ink(INK, coolant)
    for hub in (fuel_c, temp_c):
        f.screw((hub[0], hub[1] + 50))
    out = f.save("fueltemp_480.png")
    layout["fuel"] = dict(center=list(fuel_c), sweep_deg=list(fuel_sweep), range=[0, 100], needle_length=92)
    layout["temp"] = dict(center=list(temp_c), sweep_deg=list(temp_sweep), range=[0, 100], needle_length=92)
    p = needle(out, fuel_c, 92, 10, fuel_sweep[0] + (fuel_sweep[1] - fuel_sweep[0]) * 0.25, 9, scale=0.55)
    p = needle(p, temp_c, 92, 10, temp_sweep[0] + (temp_sweep[1] - temp_sweep[0]) * 0.5, 9, scale=0.55)
    p.save(os.path.join(OUT, "fueltemp_480_preview.png"))


if __name__ == "__main__":
    layout = {"note": "angles in degrees clockwise from 12 o'clock"}
    tachometer(layout)
    speedometer(layout)
    fuel_temp(layout)
    with open(os.path.join(OUT, "layout.json"), "w") as handle:
        json.dump(layout, handle, indent=2)
    print("Civic EX faces written to", OUT)
