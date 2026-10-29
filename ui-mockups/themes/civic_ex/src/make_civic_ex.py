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


def noise_layer(size, step, sigma, seed, blur):
    """Gaussian noise around 128, drawn at 1/step resolution then smoothed."""
    rnd = random.Random(seed)
    small = Image.new("L", (max(1, size // step), max(1, size // step)))
    small.putdata([max(0, min(255, 128 + int(rnd.gauss(0, sigma))))
                   for _ in range(small.width * small.height)])
    layer = small.resize((size, size), Image.BICUBIC)
    return layer.filter(ImageFilter.GaussianBlur(SS * blur)) if blur else layer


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
        # moulded matte plastic: fine grain, faint mottling, light from above
        face = ImageChops.add(face, Image.merge("RGB", [noise_layer(S, 2, 6, 7, 0.55)] * 3),
                              scale=1.0, offset=-128)
        face = ImageChops.add(face, Image.merge("RGB", [noise_layer(S, 24, 1.5, 11, 0)] * 3),
                              scale=1.0, offset=-128)
        top = Image.linear_gradient("L").resize((S, S)).point(lambda v: int((255 - v) * 0.05))
        face = ImageChops.add(face, Image.merge("RGB", [top] * 3))
        # no drawn rim (the round screen is the bezel), only a faint falloff
        shadow = Image.new("L", (S, S), 255)
        ImageDraw.Draw(shadow).ellipse([self.s(6), self.s(6), S - self.s(6), S - self.s(6)], fill=0)
        shadow = shadow.filter(ImageFilter.GaussianBlur(self.s(6))).point(lambda v: int(v * 0.5))
        return Image.composite(Image.new("RGB", (S, S), (16, 16, 18)), face, shadow)

    def ink(self, color, draw_fn):
        """Draws into a mask, softens it a touch like print, composites."""
        mask = Image.new("L", self.img.size, 0)
        draw_fn(ImageDraw.Draw(mask))
        mask = mask.filter(ImageFilter.GaussianBlur(SS * 0.35))
        paint = ImageChops.add(Image.new("RGB", self.img.size, color),
                               Image.merge("RGB", [self.ink_grain()] * 3), scale=1.0, offset=-128)
        self.img = Image.composite(paint, self.img, mask)
        self.d = ImageDraw.Draw(self.img)

    def ink_grain(self):
        if not hasattr(self, "_ink_grain"):
            self._ink_grain = noise_layer(self.S, 1, 5, 3, 0.4)
        return self._ink_grain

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

    def screw(self, xy, r=7):
        x, y, R = self.s(xy[0]), self.s(xy[1]), self.s(r)
        shadow = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(shadow).ellipse([x - R, y - R + SS * 1.5, x + R, y + R + SS * 2.5], fill=170)
        shadow = shadow.filter(ImageFilter.GaussianBlur(SS * 1.8))
        self.img = Image.composite(Image.new("RGB", self.img.size, (12, 12, 13)), self.img, shadow)
        self.d = ImageDraw.Draw(self.img)
        self.d.ellipse([x - R, y - R, x + R, y + R], fill=(36, 36, 39))
        head = R * 0.74
        self.d.ellipse([x - head, y - head, x + head, y + head], fill=(9, 9, 10))
        self.d.arc([x - head * 0.8, y - head * 0.8, x + head * 0.8, y + head * 0.8], 200, 290,
                   fill=(46, 46, 50), width=max(1, int(SS * 0.8)))

    def hub(self, xy, r):
        """Matte black needle cap, printed on the face."""
        x, y, R = self.s(xy[0]), self.s(xy[1]), self.s(r)
        shadow = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(shadow).ellipse([x - R, y - R + SS * 2, x + R, y + R + SS * 4], fill=190)
        shadow = shadow.filter(ImageFilter.GaussianBlur(SS * 3))
        self.img = Image.composite(Image.new("RGB", self.img.size, (10, 10, 11)), self.img, shadow)
        cap = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(cap).ellipse([x - R, y - R, x + R, y + R], fill=255)
        shine = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(shine).ellipse([x - R * 0.7, y - R * 0.8, x + R * 0.2, y - R * 0.05], fill=90)
        shine = ImageChops.multiply(shine.filter(ImageFilter.GaussianBlur(R * 0.3)), cap)
        self.img = Image.composite(Image.new("RGB", self.img.size, (12, 12, 13)), self.img, cap)
        self.img = Image.composite(Image.new("RGB", self.img.size, (44, 44, 48)), self.img, shine)
        self.d = ImageDraw.Draw(self.img)

    def counter(self, box, cells, inverted_last):
        """Drum counter window: black cells (the last one white if inverted)."""
        x0, y0, x1, y1 = box
        # raised bezel lip, then the dark recess
        self.d.rounded_rectangle([self.s(x0 - 8), self.s(y0 - 8), self.s(x1 + 8), self.s(y1 + 8)],
                                 radius=self.s(8), fill=(58, 58, 63))
        self.d.rounded_rectangle([self.s(x0 - 6), self.s(y0 - 6), self.s(x1 + 6), self.s(y1 + 6)],
                                 radius=self.s(6), fill=(12, 12, 14))
        gap = 6
        width = (x1 - x0 - gap * (cells - 1)) / cells
        # drum shading: the cylinder darkens toward its top and bottom
        h = int(self.s(y1 - y0))
        curve = Image.new("L", (1, h))
        curve.putdata([int(255 * (1 - math.sin(math.pi * (i + 0.5) / h)) ** 1.6) for i in range(h)])
        for i in range(cells):
            left = x0 + i * (width + gap)
            fill = (232, 232, 226) if inverted_last and i == cells - 1 else (10, 10, 11)
            cell = [int(self.s(left)), int(self.s(y0)), int(self.s(left + width)), int(self.s(y0)) + h]
            self.d.rectangle(cell, fill=fill)
            shade = curve.resize((cell[2] - cell[0], h))
            region = self.img.crop(cell)
            region = Image.composite(Image.new("RGB", region.size, (0, 0, 0)), region,
                                     shade.point(lambda v: int(v * 0.7)))
            self.img.paste(region, cell[:2])
        # the window's top edge throws a shadow into the recess
        shadow = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(shadow).rectangle([self.s(x0 - 6), self.s(y0 - 6), self.s(x1 + 6), self.s(y0 + 2)],
                                         fill=200)
        shadow = shadow.filter(ImageFilter.GaussianBlur(SS * 3))
        clip = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(clip).rectangle([self.s(x0 - 6), self.s(y0 - 6), self.s(x1 + 6), self.s(y1 + 6)],
                                       fill=255)
        self.img = Image.composite(Image.new("RGB", self.img.size, (0, 0, 0)), self.img,
                                   ImageChops.multiply(shadow, clip))
        self.d = ImageDraw.Draw(self.img)
        return width, gap

    def lens_glare(self):
        S = self.S
        glare = Image.new("L", (S, S), 0)
        ImageDraw.Draw(glare).ellipse([-S * 0.25, -S * 0.62, S * 1.05, S * 0.32], fill=255)
        cut = Image.new("L", (S, S), 0)
        ImageDraw.Draw(cut).ellipse([-S * 0.18, -S * 0.5, S * 1.15, S * 0.40], fill=255)
        glare = ImageChops.subtract(glare, cut).filter(ImageFilter.GaussianBlur(S * 0.03))
        self.img = Image.composite(Image.new("RGB", (S, S), (255, 255, 255)), self.img,
                                   glare.point(lambda v: int(v * 0.07)))

    def save(self, name):
        self.lens_glare()
        out = self.img.resize((self.size, self.size), Image.LANCZOS)
        out.save(os.path.join(OUT, name))
        return out


def needle(img, c, length, tail, deg, width):
    """Tapered white needle over the printed hub (preview only)."""
    big = img.resize((img.width * SS, img.height * SS), Image.BICUBIC)
    d = ImageDraw.Draw(big)
    cc = (c[0] * SS, c[1] * SS)
    tip = polar(cc, length * SS, deg)
    back = polar(cc, -tail * SS, deg)
    side = width * SS / 2
    left = polar(back, side, deg - 90)
    right = polar(back, side, deg + 90)
    tip_l = polar(tip, side * 0.3, deg - 90)
    tip_r = polar(tip, side * 0.3, deg + 90)
    shadow = Image.new("L", big.size, 0)
    ImageDraw.Draw(shadow).polygon([(p[0] + 6 * SS, p[1] + 8 * SS) for p in (left, tip_l, tip_r, right)], fill=150)
    shadow = shadow.filter(ImageFilter.GaussianBlur(6 * SS))
    big = Image.composite(Image.new("RGB", big.size, (10, 10, 12)), big, shadow)
    d = ImageDraw.Draw(big)
    d.polygon([left, tip_l, tip_r, right], fill=NEEDLE)
    return big.resize(img.size, Image.LANCZOS)


def angle(value, top, sweep):
    return sweep[0] + (sweep[1] - sweep[0]) * value / top


def counter_digits(img, box, text, width, gap, inverted_last, px):
    d = ImageDraw.Draw(img)
    for i, digit in enumerate(text):
        left = box[0] + i * (width + gap)
        dark = inverted_last and i == len(text) - 1
        d.text((left + width / 2, (box[1] + box[3]) / 2), digit, font=ImageFont.truetype(FONT, px),
               fill=(16, 16, 18) if dark else (236, 236, 232), anchor="mm")

def tachometer(layout):
    f = Face(800)
    c = f.c
    a_red = angle(TACH_RED_FROM, 8000, TACH_SWEEP)
    # scale runs out to the screen edge
    f.band(c, 399, 377, TACH_SWEEP[0], a_red, BAND)
    f.band(c, 399, 377, a_red, TACH_SWEEP[1], RED)
    for rpm in range(0, 8001, 250):
        deg = angle(rpm, 8000, TACH_SWEEP)
        if rpm % 1000 == 0:
            f.tick(c, 401, 350, deg, 6)
        elif rpm % 500 == 0:
            f.tick(c, 401, 364, deg, 4.5)
        else:
            f.tick(c, 401, 378, deg, 3.2)
    for n in range(9):
        deg = angle(n * 1000, 8000, TACH_SWEEP)
        x, y = polar((400, 400), 312, deg)
        f.text((x, y), str(n), 74)
    f.text((400, 196), "x1000r/min", 26)
    # odometer above the hub and trip below, both drum-counter style
    odo = (262, 244, 538, 300)
    odo_cell, odo_gap = f.counter(odo, 6, False)
    trip = (322, 512, 478, 560)
    trip_cell, trip_gap = f.counter(trip, 4, True)
    for x in (280, 520):
        f.screw((x, 412), 9)
    f.hub((400, 400), 46)
    out = f.save("tach_800.png")
    layout["tach"] = dict(center=[400, 400], sweep_deg=list(TACH_SWEEP), range=[0, 8000],
                          red_from=TACH_RED_FROM, needle_length=390, needle_tail=80,
                          odometer_box=list(odo), odometer_cells=6, trip_box=list(trip), trip_cells=4)
    preview = out.copy()  # digits sit under the needle, as on the car
    counter_digits(preview, odo, "052724", odo_cell, odo_gap, False, 40)
    counter_digits(preview, trip, "0012", trip_cell, trip_gap, True, 36)
    preview = needle(preview, (400, 400), 390, 80, angle(3000, 8000, TACH_SWEEP), 22)
    preview.save(os.path.join(OUT, "tach_800_preview.png"))
def speedometer(layout):
    f = Face(480)
    c = f.c
    f.band(c, 239, 225, SPEEDO_SWEEP[0], SPEEDO_SWEEP[1], BAND)
    for mph in range(0, SPEEDO_MAX_MPH + 1, 5):
        deg = angle(mph, SPEEDO_MAX_MPH, SPEEDO_SWEEP)
        if mph % 20 == 0:
            f.tick(c, 241, 206, deg, 4.5)
        elif mph % 10 == 0:
            f.tick(c, 241, 216, deg, 3.2)
        else:
            f.tick(c, 241, 226, deg, 2.4)
    for mph in range(0, SPEEDO_MAX_MPH + 1, 20):
        x, y = polar((240, 240), 160, angle(mph, SPEEDO_MAX_MPH, SPEEDO_SWEEP))
        f.text((x, y), str(mph), 40)
    f.text((240, 140), "MPH", 24)
    for x in (166, 314):
        f.screw((x, 250), 7)
    f.hub((240, 240), 28)
    out = f.save("speedo_480.png")
    layout["speedo"] = dict(center=[240, 240], sweep_deg=list(SPEEDO_SWEEP), range=[0, SPEEDO_MAX_MPH],
                            needle_length=234, needle_tail=50)
    needle(out, (240, 240), 234, 50, angle(45, SPEEDO_MAX_MPH, SPEEDO_SWEEP), 14).save(
        os.path.join(OUT, "speedo_480_preview.png"))
def fuel_temp(layout):
    f = Face(480)
    # two gauges facing each other, hubs toward the edges like the EK pod
    fuel_c, temp_c = (84, 240), (396, 240)
    fuel_sweep = (34, 146)    # F at the top, E at the bottom, right of the hub
    temp_sweep = (-34, -146)  # H at the top, C at the bottom, left of the hub
    r_out, r_in = 132, 120
    for hub, sweep, low_red in ((fuel_c, fuel_sweep, True), (temp_c, temp_sweep, False)):
        a0, a1 = sorted(sweep)
        hub = (f.s(hub[0]), f.s(hub[1]))  # band and tick work in supersampled pixels
        f.band(hub, r_out, r_in, a0, a1, BAND)
        for i in range(5):
            deg = sweep[0] + (sweep[1] - sweep[0]) * i / 4
            red = (low_red and i == 4) or (not low_red and i == 0)
            f.tick(hub, r_out + 3, r_in - (15 if i % 2 == 0 else 3), deg, 5 if i % 2 == 0 else 3.2,
                   RED if red else INK)
    f.text(polar(fuel_c, 160, fuel_sweep[0]), "F", 33)
    f.text(polar(fuel_c, 160, fuel_sweep[1]), "E", 33)
    f.text(polar(temp_c, 160, temp_sweep[0]), "H", 33)
    f.text(polar(temp_c, 160, temp_sweep[1]), "C", 33)

    def pump(d):  # fuel pump icon
        x, y, s = f.s(128), f.s(266), SS * 1.25
        d.rounded_rectangle([x, y, x + 18 * s, y + 30 * s], radius=3 * s, outline=255, width=int(3 * s))
        d.rectangle([x + 4 * s, y + 5 * s, x + 14 * s, y + 12 * s], fill=255)
        d.line([x + 18 * s, y + 8 * s, x + 25 * s, y + 13 * s, x + 25 * s, y + 26 * s], fill=255, width=int(3 * s))

    def coolant(d):  # thermometer in waves
        x, y, s = f.s(348), f.s(260), SS * 1.25
        d.line([x, y, x, y + 26 * s], fill=255, width=int(4 * s))
        d.ellipse([x - 6 * s, y + 24 * s, x + 6 * s, y + 36 * s], fill=255)
        for k in (8, 14):
            d.line([x + 3 * s, y + k * s, x + 10 * s, y + k * s], fill=255, width=int(2 * s))
        for yy in (y + 40 * s, y + 46 * s):
            pts = [(x - 16 * s + i * s, yy + math.sin(i / 3) * 2 * s) for i in range(33)]
            d.line(pts, fill=255, width=int(2 * s))
    f.ink(INK, pump)
    f.ink(INK, coolant)
    # screws as on the EK pod: one above toward the scale, one below the hub
    f.screw((fuel_c[0] + 16, fuel_c[1] - 54), 6)
    f.screw((fuel_c[0], fuel_c[1] + 56), 6)
    f.screw((temp_c[0] - 16, temp_c[1] - 54), 6)
    f.screw((temp_c[0], temp_c[1] + 56), 6)
    f.hub(fuel_c, 18)
    f.hub(temp_c, 18)
    out = f.save("fueltemp_480.png")
    layout["fuel"] = dict(center=list(fuel_c), sweep_deg=list(fuel_sweep), range=[0, 100],
                          needle_length=136, needle_tail=26)
    layout["temp"] = dict(center=list(temp_c), sweep_deg=list(temp_sweep), range=[0, 100],
                          needle_length=136, needle_tail=26)
    p = needle(out, fuel_c, 136, 26, fuel_sweep[0] + (fuel_sweep[1] - fuel_sweep[0]) * 0.25, 10)
    p = needle(p, temp_c, 136, 26, temp_sweep[0] + (temp_sweep[1] - temp_sweep[0]) * 0.5, 10)
    p.save(os.path.join(OUT, "fueltemp_480_preview.png"))
if __name__ == "__main__":
    layout = {"note": "angles in degrees clockwise from 12 o'clock"}
    tachometer(layout)
    speedometer(layout)
    fuel_temp(layout)
    with open(os.path.join(OUT, "layout.json"), "w") as handle:
        json.dump(layout, handle, indent=2)
    print("Civic EX faces written to", OUT)
