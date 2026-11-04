"""
Civic EK cluster faces, split across the three round screens, in four
trims that share one layout:

  center 800 : tachometer, drum trip above the hub and odometer below
  left   480 : speedometer (MPH)
  right  480 : fuel (left) and coolant temperature (right), as in the EK pod

Two styles share the layout:
  ex       the US EX cluster: charcoal plastic, periwinkle band
All print is Microgramma, the square-cornered face of 1990s Honda clusters.
  si       the US Si cluster: charcoal face printed with fine white dots,
           140 mph speedo with an inner km/h ring, orange-red needles, the
           Si logo on the fuel/temp gauge and comb-dash fuel/temp scales
  classic  Type R: the Classic theme's woven black face, Microgramma
           numerals, segmented red band and hatched red zone, the trim's
           badge at the bottom of the speedo
  spoon    the Spoon Sports cluster: slate-blue face, white EK numerals,
           orange hatched block and red wedge at the redline, green needles
Logos: put si.png, type_r.png and spoon.png in src/logos/ and they replace
the printed badges.
The firmware draws the needles and counter digits; the *_preview.png files
add them for checking.

Usage: python make_civic_ek.py [trim ...]     (default: all trims)
Outputs: ../<trim>/tach_800.png, speedo_480.png, fueltemp_480.png,
         *_preview.png and layout.json; for the swapped layout (speedo on
         the centre, tach on the left) also speedo_800.png and tach_480.png:
         the same designs drawn at the other screen's size, the counters
         moving to the speedo with the logo.
"""
import json
import math
import os
import random
import sys

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

SS = 3
# What the current render pass changes; empty for the normal layout. The
# swapped pass draws a design at the other screen's size: "out" is the
# output size, "ratio" design/out, "names" renames the files, "swap" moves
# the counters from the tach to the speedo.
RENDER = {}
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
FONT = os.path.join(HERE, "VarelaRound-Regular.ttf")

SPEEDO_SWEEP = (-128, 128)   # degrees clockwise from 12 o'clock
TACH_SWEEP = (-125, 125)

WOVEN = ((26, 26, 28), (11, 11, 12))
BLACK = "C:/Windows/Fonts/ariblk.ttf"  # badges; slanted, the RD1's numerals and mph
SANS = "C:/Windows/Fonts/arial.ttf"  # the EX's plain lower-case mph
CLASSIC_WHITE = (236, 236, 231)
CLASSIC_RED = (232, 30, 30)
SI_RED = (236, 46, 34)  # the Si cluster's needles and logo

TRIMS = {
    # The US EX cluster: charcoal moulded plastic, periwinkle band.
    "ex": dict(name="EX", style="ex", face=((64, 64, 69), (38, 38, 42)), texture="grain",
               band=(96, 99, 172), red=(226, 86, 58), ink=(242, 242, 238),
               needle=(238, 238, 234), tach_max=8, red_from=7000, speedo_max=120),
    # RD1: the EX in every detail, with the orange bands of the RD1 CR-V
    # cluster in place of the blue, and its red redline.
    "rd1": dict(name="RD1", style="ex", face=((64, 64, 69), (38, 38, 42)), texture="grain",
                band=(236, 92, 36), red=(206, 30, 30), ink=(242, 242, 238),
                needle=(238, 238, 234), tach_max=8, red_from=7000, speedo_max=120,
                numeral_face=BLACK, numeral_italic=0.2, numeral_scale=1.2 * 62 / 72, red_dots=(6750, 8050)),
    # The US Si cluster, from photos of a real one.
    "si": dict(name="Si", style="si", face=((46, 46, 50), (27, 27, 30)), texture="dots", band=None,
               red=SI_RED, ink=CLASSIC_WHITE, needle=SI_RED,
               tach_max=9, red_from=8000, speedo_max=140, badge="si", odo_cells=6),
    "type_r": dict(name="Type R", style="classic", face=WOVEN, texture="woven", band=None,
                   red=CLASSIC_RED, ink=CLASSIC_WHITE, needle=(255, 204, 0),
                   tach_max=10, red_from=8500, speedo_max=180, badge="type_r"),
    # From the Spoon Sports EK cluster.
    "spoon": dict(name="Spoon", style="spoon", face=((52, 62, 84), (30, 36, 52)), texture="grain",
                  band=None, red=(222, 36, 30), ink=(240, 240, 236), needle=(120, 226, 60),
                  accent=(120, 226, 60), hatch=(246, 178, 26),
                  tach_max=11, red_from=9000, speedo_max=160, badge="spoon"),
    # From photos of the Mugen EK cluster: white faces and black print on the
    # Si's layout (ticks, comb fuel/temp, red band and hatch), the hatched
    # block from 8,300 to 9,000 and the red band from 9,000 to 10, a km/h
    # speedo to 240 with km/h over the trip, red-orange needles, the Mugen
    # Power logo (src/logos/mugen.png) at the bottom of the speedo.
    "mugen": dict(name="Mugen", style="si", face=((248, 248, 244), (226, 226, 222)), texture="grain",
                  band=None, red=(226, 40, 30), ink=(24, 24, 26), needle=(240, 74, 34),
                  tach_max=10, red_from=9000, hatch_rpm=(8300, 9000), band_end=10150,
                  speedo_max=240, speedo_kmh=True, badge="mugen"),
}

MICRO = os.path.join(os.environ.get("LOCALAPPDATA", ""), "Microsoft", "Windows", "Fonts",
                     "Microgramma D Extended Bold.otf")
if not os.path.exists(MICRO):
    MICRO = "C:/Windows/Fonts/bahnschrift.ttf"
LOGOS = os.path.join(HERE, "logos")

# Drum counters (center screen), as on the EK speedo: the trip's four drums
# above the hub, the odometer's seven below it (six miles and a tenths
# drum); each ends in the white tenths drum. MPH and, on the EX, the
# MAINTENANCE REQUIRED lamp print sit under the odometer.
# Proportions measured from a US EX speedo photo, scaled to a 400 px face
# radius: the windows, mph, MAINTENANCE REQUIRED and its lamp in front.
TRIP_BOX = (288, 268, 512, 318)
ODO_BOX = (267, 494, 533, 540)
ODO_CELLS = 7
MPH_Y = 588
MAINTENANCE_Y = (699, 724)
MAINTENANCE_CAP = 17
MAINTENANCE_WIDTH = 238
LAMP_SIZE = (22, 14)  # drawn (and lit) by the firmware
# The EX's small print (mph, MAINTENANCE REQUIRED) is a lighter weight than
# Microgramma Bold: each stroke edge is pulled in by this much of the cap.
LIGHT = 0.04


def polar(c, r, deg):
    a = math.radians(deg - 90)
    return c[0] + r * math.cos(a), c[1] + r * math.sin(a)


def angle(value, top, sweep):
    return sweep[0] + (sweep[1] - sweep[0]) * value / top


def font(px):
    return ImageFont.truetype(FONT, int(px * SS))


def gray(arr):
    return Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), "L")


def texture(kind, S, seed):
    """Brightness offsets around 128 for the face material."""
    rnd = np.random.default_rng(seed)
    y, x = np.mgrid[0:S, 0:S].astype(np.float32)
    if kind == "grain":   # moulded matte plastic: fine even grain
        fine = rnd.normal(0, 4.0, (S // 2, S // 2)).astype(np.float32)
        layer = gray(128 + fine).resize((S, S), Image.BICUBIC).filter(ImageFilter.GaussianBlur(SS * 0.5))
        return layer
    if kind == "brushed":  # concentric brushing around the centre
        r = np.hypot(x - S / 2, y - S / 2)
        rings = rnd.normal(0, 7.0, int(S)).astype(np.float32)
        rings = np.convolve(rings, np.ones(3) / 3, mode="same")
        base = rings[np.clip(r.astype(np.int32), 0, S - 1)]
        return gray(128 + base + rnd.normal(0, 1.5, (S, S)))
    if kind == "carbon":   # 2x2 twill weave, the tows shaded like round fibres
        cell = 10 * SS
        i, j = (x // cell).astype(np.int32), (y // cell).astype(np.int32)
        across_x = ((i + j) % 4) < 2
        fx, fy = (x % cell) / cell, (y % cell) / cell
        shade = np.where(across_x, np.sin(np.pi * fy), np.sin(np.pi * fx))
        glint = np.where(across_x, 1.0, 0.55)  # the light catches one direction more
        weave = 128 + (shade * 26 - 13) * glint
        return gray(weave + rnd.normal(0, 2.0, (S, S))).filter(ImageFilter.GaussianBlur(SS * 0.4))
    if kind == "dots":    # the Si face: fine light dots on a square grid
        pitch = 8.5 * SS * RENDER.get("ratio", 1.0)   # the same on every screen
        dx = (x % pitch) - pitch / 2
        dy = (y % pitch) - pitch / 2
        d = np.hypot(dx, dy)
        r = 2.1 * SS * RENDER.get("ratio", 1.0)
        dot = np.clip((r - d) / (0.6 * SS) + 0.5, 0, 1)
        return gray(128 + dot * 40 + rnd.normal(0, 1.2, (S, S)))
    if kind == "woven":   # the Classic theme's fine woven grid
        cell = int(round(4 * SS * RENDER.get("ratio", 1.0)))
        tile = Image.new("L", (cell * 2, cell * 2), 128)
        td = ImageDraw.Draw(tile)
        td.rectangle([0, 0, cell - 1, cell - 1], fill=146)
        td.rectangle([cell, cell, 2 * cell - 1, 2 * cell - 1], fill=146)
        td.rectangle([cell, 0, 2 * cell - 1, cell - 1], fill=112)
        td.rectangle([0, cell, cell - 1, 2 * cell - 1], fill=112)
        for k in (0, cell):
            td.line([(k, 0), (k, 2 * cell)], fill=96, width=max(1, int(SS // 2)))
            td.line([(0, k), (2 * cell, k)], fill=96, width=max(1, int(SS // 2)))
        tile = tile.filter(ImageFilter.GaussianBlur(SS * 0.45))
        tex = Image.new("L", (S, S))
        for yy in range(0, S, tile.height):
            for xx in range(0, S, tile.width):
                tex.paste(tile, (xx, yy))
        return tex.point(lambda v: int(128 + (v - 128) * 0.24))
    # smooth: printed white card, barely any grain
    return gray(128 + rnd.normal(0, 1.6, (S, S))).filter(ImageFilter.GaussianBlur(SS * 0.6))


class Face:
    """One round screen drawn at SS times its size."""

    def __init__(self, size, trim):
        self.size, self.t = size, trim
        self.out = RENDER.get("out", size)
        self.S = int(round(size * SS))
        self.c = (self.S / 2, self.S / 2)
        self.img = self._face()

    def s(self, v):
        return v * SS

    def _classic_face(self):
        """The Classic theme's face: same colour, weave, top light and vignette."""
        S, c = self.S, self.S / 2
        k = SS * (self.size / 2) / 372  # Classic design units -> supersampled px
        face_rgb = (19, 19, 21)
        tex = texture("woven", S, 0)
        face = Image.merge("RGB", [tex.point(lambda v, ch=ch: max(0, min(255, ch + v - 128))) for ch in face_rgb])
        light = Image.new("L", (S, S), 0)
        ImageDraw.Draw(light).ellipse([c - 300 * k, c - 390 * k, c + 300 * k, c + 130 * k], fill=255)
        light = light.filter(ImageFilter.GaussianBlur(110 * k))
        face = Image.composite(ImageChops.add(face, Image.new("RGB", (S, S), (9, 9, 10))), face, light)
        g = Image.radial_gradient("L").resize((S, S), Image.BILINEAR)
        lut = [int(120 * min(1, max(0, (v / 255 * (S / 2) / k - 200) / (372 - 200)))) for v in range(256)]
        return Image.composite(Image.new("RGB", (S, S), (4, 4, 5)), face, g.point(lut))

    def _face(self):
        S, t = self.S, self.t
        if t["texture"] == "woven":
            return self._classic_face()
        # radial falloff from the face colour to its edge colour, soft top light
        y, x = np.mgrid[0:S, 0:S].astype(np.float32)
        r = np.hypot(x - S / 2, (y - S * 0.42) * 1.08) / (S / 2)
        mix = np.clip(r ** 1.6, 0, 1)
        a, b = np.array(t["face"][0], np.float32), np.array(t["face"][1], np.float32)
        rgb = a[None, None, :] * (1 - mix[..., None]) + b[None, None, :] * mix[..., None]
        tex = np.asarray(texture(t["texture"], S, len(t["name"])), np.float32) - 128
        rgb += tex[..., None]
        face = Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8), "RGB")
        # the round screen is the bezel: only a faint falloff at the very edge
        shadow = Image.new("L", (S, S), 255)
        ImageDraw.Draw(shadow).ellipse([self.s(5), self.s(5), S - self.s(5), S - self.s(5)], fill=0)
        shadow = shadow.filter(ImageFilter.GaussianBlur(self.s(5))).point(lambda v: int(v * 0.45))
        edge = tuple(int(c * 0.4) for c in t["face"][1])
        return Image.composite(Image.new("RGB", (S, S), edge), face, shadow)

    def ink(self, color, draw_fn, soften=0.35):
        """Draws into a mask, softens it a touch like print, composites."""
        mask = Image.new("L", self.img.size, 0)
        draw_fn(ImageDraw.Draw(mask))
        if soften:
            mask = mask.filter(ImageFilter.GaussianBlur(SS * soften))
        self.img = Image.composite(Image.new("RGB", self.img.size, color), self.img, mask)

    def band(self, c, r_out, r_in, a0, a1, color):
        def draw(d):
            steps = max(8, int(abs(a1 - a0) * 3))
            outer = [polar(c, self.s(r_out), a0 + (a1 - a0) * i / steps) for i in range(steps + 1)]
            inner = [polar(c, self.s(r_in), a1 - (a1 - a0) * i / steps) for i in range(steps + 1)]
            d.polygon(outer + inner, fill=255)
        self.ink(color, draw)

    def tick(self, c, r0, r1, deg, width, color):
        self.ink(color, lambda d: d.line([polar(c, self.s(r0), deg), polar(c, self.s(r1), deg)],
                                         fill=255, width=int(self.s(width))))

    def glyph(self, txt, cap, squeeze=1.0, italic=0.0, face=None, thin=0.0):
        """Text as an L mask with the given cap height (final px), squeezed;
        thin (a fraction of the cap) slims every stroke edge."""
        # Slimmed text is drawn larger first so the strokes thin evenly.
        f = ImageFont.truetype(face or MICRO, int(self.s(cap) * (6 if thin else 1.5)))
        l, t, r, b = f.getbbox(txt)
        pad = int(self.s(8))
        m = Image.new("L", (r - l + 2 * pad, b - t + 2 * pad), 0)
        ImageDraw.Draw(m).text((pad - l, pad - t), txt, font=f, fill=255)
        hb = f.getbbox("H")
        if thin:
            m = m.filter(ImageFilter.MinFilter(2 * round(thin * (hb[3] - hb[1])) + 1))
        m = m.crop(m.getbbox())
        k = self.s(cap) / (hb[3] - hb[1])
        m = m.resize((max(1, int(m.width * k * squeeze)), max(1, int(m.height * k))), Image.LANCZOS)
        if italic:
            w2 = int(m.width + italic * m.height)
            m = m.transform((w2, m.height), Image.AFFINE, (1, italic, -italic * m.height, 0, 1, 0),
                            Image.BICUBIC)
        return m

    def stamp(self, color, mask, xy):
        """Prints a glyph mask centred on xy (final px)."""
        layer = Image.new("L", self.img.size, 0)
        layer.paste(mask, (int(self.s(xy[0]) - mask.width / 2), int(self.s(xy[1]) - mask.height / 2)))
        self.ink(color, lambda d: None, soften=0)  # keeps ink() signature users happy
        layer = layer.filter(ImageFilter.GaussianBlur(SS * 0.35))
        self.img = Image.composite(Image.new("RGB", self.img.size, color), self.img, layer)

    def numeral(self, txt, cap, deg, center, r_in, gap, color, squeeze=0.74, face=None):
        """A numeral whose nearest edge sits gap inside r_in, whatever its width.
        With a face, the trim's numeral_scale and numeral_italic apply."""
        if face:
            m = self.glyph(txt, cap * self.t.get("numeral_scale", 1.0), 0.92,
                           self.t.get("numeral_italic", 0.0), face=face)
        else:
            m = self.glyph(txt, cap, squeeze)
        a = math.radians(deg)
        w, h = m.width / SS, m.height / SS
        ext = abs(w / 2 * math.sin(a)) + abs(h / 2 * math.cos(a))
        self.stamp(color, m, polar(center, r_in - gap - ext, deg))

    def text(self, xy, txt, px, color, anchor="mm", spacing=None):
        """Microgramma, squeezed like the Classic numerals; px is the old
        Varela size, kept so the layout reads the same."""
        if spacing is None and anchor == "mm":
            self.stamp(color, self.glyph(txt, px * 0.66, 0.74), xy)
            return

        def draw(d):
            if spacing is None:
                d.text((self.s(xy[0]), self.s(xy[1])), txt, font=font(px), fill=255, anchor=anchor)
                return
            f = font(px)
            widths = [f.getlength(ch) for ch in txt]
            total = sum(widths) + self.s(spacing) * (len(txt) - 1)
            x = self.s(xy[0]) - total / 2
            for ch, w in zip(txt, widths):
                d.text((x, self.s(xy[1])), ch, font=f, fill=255, anchor="lm")
                x += w + self.s(spacing)
        self.ink(color, draw)

    def screw(self, xy, r):
        x, y, R = self.s(xy[0]), self.s(xy[1]), self.s(r)
        shadow = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(shadow).ellipse([x - R, y - R + SS * 1.5, x + R, y + R + SS * 2.5], fill=150)
        shadow = shadow.filter(ImageFilter.GaussianBlur(SS * 1.8))
        self.img = Image.composite(Image.new("RGB", self.img.size, (12, 12, 13)), self.img, shadow)
        d = ImageDraw.Draw(self.img)
        d.ellipse([x - R, y - R, x + R, y + R], fill=(36, 36, 39))
        head = R * 0.74
        d.ellipse([x - head, y - head, x + head, y + head], fill=(9, 9, 10))
        d.arc([x - head * 0.8, y - head * 0.8, x + head * 0.8, y + head * 0.8], 200, 290,
              fill=(46, 46, 50), width=max(1, int(SS * 0.8)))

    def hub(self, xy, r):
        """Matte black needle cap."""
        x, y, R = self.s(xy[0]), self.s(xy[1]), self.s(r)
        shadow = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(shadow).ellipse([x - R, y - R + SS * 2, x + R, y + R + SS * 4], fill=170)
        shadow = shadow.filter(ImageFilter.GaussianBlur(SS * 3))
        self.img = Image.composite(Image.new("RGB", self.img.size, (10, 10, 11)), self.img, shadow)
        cap = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(cap).ellipse([x - R, y - R, x + R, y + R], fill=255)
        shine = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(shine).ellipse([x - R * 0.7, y - R * 0.8, x + R * 0.2, y - R * 0.05], fill=90)
        shine = ImageChops.multiply(shine.filter(ImageFilter.GaussianBlur(R * 0.3)), cap)
        self.img = Image.composite(Image.new("RGB", self.img.size, (12, 12, 13)), self.img, cap)
        self.img = Image.composite(Image.new("RGB", self.img.size, (44, 44, 48)), self.img, shine)

    def drum_window(self, box, cells, white_last):
        """OEM rolling counter: one recessed window of narrow drums."""
        x0, y0, x1, y1 = box
        d = ImageDraw.Draw(self.img)
        d.rounded_rectangle([self.s(x0 - 4), self.s(y0 - 4), self.s(x1 + 4), self.s(y1 + 4)],
                            radius=self.s(4), fill=(70, 70, 75))
        d.rounded_rectangle([self.s(x0 - 2.5), self.s(y0 - 2.5), self.s(x1 + 2.5), self.s(y1 + 2.5)],
                            radius=self.s(3), fill=(6, 6, 7))
        width = (x1 - x0) / cells
        h = int(self.s(y1 - y0))
        # each drum is a cylinder: dark at the top and bottom, a soft highlight above centre
        curve = np.array([1 - math.sin(math.pi * (i + 0.5) / h) ** 0.9 for i in range(h)], np.float32)
        for i in range(cells):
            left, right = int(self.s(x0 + i * width)), int(self.s(x0 + (i + 1) * width))
            fill = (196, 196, 190) if white_last and i == cells - 1 else (14, 14, 15)
            d.rectangle([left, int(self.s(y0)), right, int(self.s(y0)) + h], fill=fill)
            shade = gray(np.repeat((curve * 210)[:, None], right - left, axis=1))
            region = self.img.crop((left, int(self.s(y0)), right, int(self.s(y0)) + h))
            region = Image.composite(Image.new("RGB", region.size, (0, 0, 0)), region, shade)
            self.img.paste(region, (left, int(self.s(y0))))
            d = ImageDraw.Draw(self.img)
            if i:  # thin gap between drums
                d.line([left, int(self.s(y0)), left, int(self.s(y0)) + h], fill=(0, 0, 0),
                       width=max(1, int(SS * 0.9)))
        return width

    def lens_glare(self):
        S = self.S
        glare = Image.new("L", (S, S), 0)
        ImageDraw.Draw(glare).ellipse([-S * 0.25, -S * 0.62, S * 1.05, S * 0.32], fill=255)
        cut = Image.new("L", (S, S), 0)
        ImageDraw.Draw(cut).ellipse([-S * 0.18, -S * 0.5, S * 1.15, S * 0.40], fill=255)
        glare = ImageChops.subtract(glare, cut).filter(ImageFilter.GaussianBlur(S * 0.03))
        self.img = Image.composite(Image.new("RGB", (S, S), (255, 255, 255)), self.img,
                                   glare.point(lambda v: int(v * 0.06)))

    def save(self, folder, name):
        if self.t["texture"] != "woven":  # the Classic face has no glare
            self.lens_glare()
        out = self.img.resize((self.out, self.out), Image.LANCZOS)
        out.save(os.path.join(folder, out_name(name)))
        return out


def out_name(name):
    return RENDER.get("names", {}).get(name, name)


def swapped():
    return RENDER.get("swap", False)


def tach_counters(f):
    """Trip above the hub, odometer below, on the tach (normal layout)."""
    if not swapped():
        f.drum_window(ODO_BOX, ODO_CELLS, True)
        f.drum_window(TRIP_BOX, 4, True)


def speedo_counters(f):
    """The same windows on the speedo when it is the centre screen; boxes
    are in 800 px, the speedo is designed at 480."""
    if swapped():
        k = 480 / 800
        cells = f.t.get("odo_cells", ODO_CELLS)
        f.drum_window(tuple(v * k for v in ODO_BOX), cells, cells == ODO_CELLS)
        f.drum_window(tuple(v * k for v in TRIP_BOX), 4, True)


KMH_INK = (168, 170, 178)  # the light inner km/h print
SOFT_INK = (196, 198, 202)  # quieter print (MAINTENANCE REQUIRED)
KMH_TRIMS = ("EX", "RD1")  # the US EX speedo carries it


def kmh_scale(f, t, deg, top_mph):
    """Inner km/h scale in light print, as on the EX and Si: a small square
    mark every 20 km/h with its number just inside, and km/h under the top.
    deg maps mph to the face angle; the radii are a US EX photo's."""
    if t["name"] not in KMH_TRIMS:
        return
    c = (240, 240)
    kmh = 20
    while kmh * 0.621371 <= top_mph:
        a = deg(kmh * 0.621371)
        x, y = polar(c, 146, a)

        def mark(d, x=x, y=y):
            h = f.s(2.2)
            d.rectangle([f.s(x) - h, f.s(y) - h, f.s(x) + h, f.s(y) + h], fill=255)
        f.ink(KMH_INK, mark, soften=0.2)
        f.numeral(str(kmh), 9.5, a, c, 138, 0, KMH_INK, 0.74 if kmh < 100 else 0.66)
        kmh += 20
    f.stamp(KMH_INK, f.glyph("km/h", 9.5, 0.95), (240, 140))


def speedo_labels(f, t, mph_text):
    """MPH under the odometer (or under the hub without counters), and on
    the EX the MAINTENANCE REQUIRED print below it with room for its lamp
    in front, as on the US EX. Positions are in 800 px when swapped."""
    if not swapped():
        mph_text(316)
        return
    k = 480 / 800
    mph_text(MPH_Y * k)
    if t["style"] != "ex":
        return
    cap = MAINTENANCE_CAP * k
    natural = f.glyph("MAINTENANCE", cap).width / f.s(1)
    squeeze = MAINTENANCE_WIDTH * k / natural
    text_w = MAINTENANCE_WIDTH * k
    lamp_w, gap = LAMP_SIZE[0] * k, 10 * k
    left = 240 - (lamp_w + gap + text_w) / 2
    text_x = left + lamp_w + gap + text_w / 2
    for word, y in zip(("MAINTENANCE", "REQUIRED"), MAINTENANCE_Y):
        f.stamp(SOFT_INK, f.glyph(word, cap, squeeze, thin=LIGHT), (text_x, y * k))
    lamp_x0 = left / k
    print("maintenance lamp (800 px): x0 %.0f y0 %.0f size %d x %d" % (
        lamp_x0, sum(MAINTENANCE_Y) / 2 - LAMP_SIZE[1] / 2, *LAMP_SIZE))


def needle(img, c, length, tail, deg, width, color):
    """Tapered needle over the hub (preview only)."""
    big = img.resize((int(img.width * SS), int(img.height * SS)), Image.BICUBIC)
    cc = (c[0] * SS, c[1] * SS)
    tip, back = polar(cc, length * SS, deg), polar(cc, -tail * SS, deg)
    side = width * SS / 2
    pts = [polar(back, side, deg - 90), polar(tip, side * 0.3, deg - 90),
           polar(tip, side * 0.3, deg + 90), polar(back, side, deg + 90)]
    shadow = Image.new("L", big.size, 0)
    ImageDraw.Draw(shadow).polygon([(p[0] + 6 * SS, p[1] + 8 * SS) for p in pts], fill=140)
    shadow = shadow.filter(ImageFilter.GaussianBlur(6 * SS))
    big = Image.composite(Image.new("RGB", big.size, (10, 10, 12)), big, shadow)
    ImageDraw.Draw(big).polygon(pts, fill=color)
    return big.resize(img.size, Image.LANCZOS)


def drum_digits(img, box, text, white_last, px, rolling):
    """Digits on the drums, the last one caught mid-roll (preview only)."""
    x0, y0, x1, y1 = box
    width = (x1 - x0) / len(text)
    scale = 4
    for i, ch in enumerate(text):
        cell = (int(x0 + i * width) + 1, y0, int(x0 + (i + 1) * width), y1)
        w, h = (cell[2] - cell[0]) * scale, (cell[3] - cell[1]) * scale
        white = white_last and i == len(text) - 1
        # numbers sit a little over a digit apart on the drum, so the window
        # shows parts of the neighbours while the drum turns
        pitch = int(h * 0.72)
        wide = int(w / 0.74)  # Microgramma is extended: draw wide, then squeeze
        strip = Image.new("L", (wide, pitch * 5), 0)
        d = ImageDraw.Draw(strip)
        f = ImageFont.truetype(MICRO, int(px * 1.08 * scale))
        digit = int(ch)
        for k in range(5):
            d.text((wide / 2, pitch * k + pitch / 2), str((digit + k - 2) % 10), font=f, fill=255, anchor="mm")
        turn = int(pitch * rolling) if i == len(text) - 1 else (i % 3 - 1) * scale
        offset = 2 * pitch + pitch // 2 - h // 2 + turn
        mask = strip.crop((0, offset, wide, offset + h)).resize((cell[2] - cell[0], cell[3] - cell[1]), Image.LANCZOS)
        # the drum's curve darkens digits toward the window edges
        fade = gray(np.array([[255 * max(0.45, math.sin(math.pi * (yy + 0.5) / mask.height) ** 0.8)]
                              for yy in range(mask.height)], np.float32).repeat(mask.width, axis=1))
        mask = ImageChops.multiply(mask, fade)
        color = (20, 20, 22) if white else (234, 234, 228)
        region = img.crop(cell)
        img.paste(Image.composite(Image.new("RGB", region.size, color), region, mask), cell[:2])
    return img


# The US EX: a thick band at the rim, every tick the same width and lying
# on the band, exactly its depth. The speedo's band runs on past 120 mph.
EX_BAND_IN = 380      # tach band, 399 to here (800 px)
EX_SPEEDO_BAND = (239, 226)
EX_SPEEDO_TOP_DEG = 110  # where 120 mph sits; the band still ends at 128


def red_dots(f, t, rpm0, rpm1, deg):
    """The RD1's redline halftone: red dots on a staggered grid inside the
    band from rpm0 to rpm1, full size by the band and shrinking away toward
    the hub and at the low-rpm end."""
    r_out, r_in, pitch = EX_BAND_IN - 4, EX_BAND_IN - 128, 9.0
    a0, a1 = deg(rpm0), deg(rpm1)

    def dots(d):
        y = 400 - r_out - pitch
        row = 0
        while y < 400 + r_out:
            x = 400 + (pitch / 2 if row % 2 else 0)
            while x < 400 + r_out:
                r = math.hypot(x - 400, y - 400)
                a = math.degrees(math.atan2(x - 400, 400 - y))
                if r_in <= r <= r_out and a0 <= a <= a1:
                    fade = min(1.0, (r - r_in) / (0.45 * (r_out - r_in)), (a - a0) / 6.0)
                    size = 2.4 * fade
                    if size > 0.5:
                        d.ellipse([f.s(x - size), f.s(y - size), f.s(x + size), f.s(y + size)], fill=255)
                x += pitch
            y += pitch * 0.87
            row += 1
    f.ink(t["red"], dots, soften=0.2)


def tachometer(t, folder, layout):
    f = Face(800, t)
    c, top = f.c, t["tach_max"] * 1000
    a_red = angle(t["red_from"], top, TACH_SWEEP)
    f.band(c, 399, EX_BAND_IN, TACH_SWEEP[0], a_red, t["band"])
    f.band(c, 399, EX_BAND_IN, a_red, TACH_SWEEP[1], t["red"])
    for rpm in range(0, top + 1, 500):
        f.tick(c, 399, EX_BAND_IN, angle(rpm, top, TACH_SWEEP), 5, t["ink"])
    if t.get("red_dots"):
        red_dots(f, t, *t["red_dots"], lambda rpm: angle(rpm, top, TACH_SWEEP))
    numeral = 72 if t["tach_max"] < 10 else 62
    for n in range(1, t["tach_max"]):
        deg = angle(n * 1000, top, TACH_SWEEP)
        f.numeral(str(n), numeral * 0.66, deg, (400, 400), EX_BAND_IN, 10, t["ink"],
                  0.74 if n < 10 else 0.62, face=t.get("numeral_face"))
    # the 0 and the last numeral tuck under the ends of the band
    f.numeral("0", numeral * 0.66, TACH_SWEEP[0] - SI_ZERO_PAST, (400, 400),
              EX_BAND_IN, 0, t["ink"], face=t.get("numeral_face"))
    f.numeral(str(t["tach_max"]), numeral * 0.66, TACH_SWEEP[1] + SI_ZERO_PAST, (400, 400),
              EX_BAND_IN, 0, t["ink"], 0.74 if t["tach_max"] < 10 else 0.62,
              face=t.get("numeral_face"))
    f.stamp(t["ink"], f.glyph("x1000r/min", 22 * 400 / 372, 0.95), (400, 222))
    tach_counters(f)
    for x in (296, 504):
        f.screw((x, 410), 8)
    f.hub((400, 400), 44)
    out = f.save(folder, "tach_800.png")
    layout["tach"] = dict(center=[400, 400], sweep_deg=list(TACH_SWEEP), range=[0, top],
                          red_from=t["red_from"], needle_length=390, needle_tail=80,
                          odometer_box=list(ODO_BOX), odometer_cells=ODO_CELLS,
                          trip_box=list(TRIP_BOX), trip_cells=4)
    tach_preview(out, t, folder, top, TACH_SWEEP)


def tach_preview(out, t, folder, top, sweep):
    k = out.width / 800
    preview = out.copy()
    if not swapped():
        preview = drum_digits(preview, ODO_BOX, "1416128", True, 35, 0.5)
        preview = drum_digits(preview, TRIP_BOX, "0127", True, 29, 0.5)
    preview = needle(preview, (400 * k, 400 * k), 390 * k, 80 * k, angle(3000, top, sweep), 20 * k,
                     t["needle"])
    preview.save(os.path.join(folder, out_name("tach_800_preview.png")))


def speedo_preview(out, t, folder, length, tail, deg, width):
    k = out.width / 480
    preview = out.copy()
    if swapped():
        cells = t.get("odo_cells", ODO_CELLS)
        preview = drum_digits(preview, ODO_BOX, "1416128"[:cells], cells == ODO_CELLS, 40, 0.5)
        preview = drum_digits(preview, TRIP_BOX, "0127", True, 40, 0.5)
    preview = needle(preview, (240 * k, 240 * k), length * k, tail * k, deg, width * k, t["needle"])
    preview.save(os.path.join(folder, out_name("speedo_480_preview.png")))


def speedometer(t, folder, layout):
    f = Face(480, t)
    c, top = f.c, t["speedo_max"]
    ex = t["style"] == "ex"
    sweep = (SPEEDO_SWEEP[0], EX_SPEEDO_TOP_DEG) if ex else SPEEDO_SWEEP
    if ex:
        f.band(c, *EX_SPEEDO_BAND, SPEEDO_SWEEP[0], SPEEDO_SWEEP[1], t["band"])
        per_mph = (sweep[1] - sweep[0]) / top
        mph = 0
        while sweep[0] + mph * per_mph <= SPEEDO_SWEEP[1] + 0.5:
            f.tick(c, *EX_SPEEDO_BAND, angle(mph, top, sweep), 3, t["ink"])
            mph += 5
        rim, lengths = EX_SPEEDO_BAND[1], (0, 0, 0)
    else:
        rim, lengths = 241, (31, 23, 14)
    for mph in range(0, top + 1, 5) if not ex else ():
        deg = angle(mph, top, sweep)
        if mph % 20 == 0:
            f.tick(c, rim, rim - lengths[0], deg, 4, t["ink"])
        elif mph % 10 == 0:
            f.tick(c, rim, rim - lengths[1], deg, 3, t["ink"])
        else:
            f.tick(c, rim, rim - lengths[2], deg, 2.2, t["ink"])
    # The EX prints its mph numbers a little smaller than the Spoon.
    numeral = (30 if ex else 34) if top <= 140 else 30
    r_num = rim - lengths[0]
    for mph in range(20 if ex else 0, top + 1, 20):
        f.numeral(str(mph), numeral * 0.66, angle(mph, top, sweep), (240, 240), r_num,
                  6 if ex else 4, t["ink"], 0.74 if mph < 100 else 0.64, face=t.get("numeral_face"))
    if ex:  # the 0 tucks under the start of the band
        f.numeral("0", numeral * 0.66, SPEEDO_SWEEP[0] - SI_ZERO_PAST, (240, 240),
                  EX_SPEEDO_BAND[1], 0, t["ink"], face=t.get("numeral_face"))
    kmh_scale(f, t, lambda v: angle(v, top, sweep), top)
    speedo_counters(f)
    def mph(y):
        if t["style"] == "ex":  # plain sans, or the trim's own (RD1: bold italic)
            face = t.get("numeral_face", SANS)
            cap = (14 if swapped() else 12) * (1.2 if "numeral_face" in t else 1.0)
            f.stamp(t["ink"], f.glyph("mph", cap, 1.0, t.get("numeral_italic", 0.0), face=face), (240, y))
        else:
            f.text((240, y), "MPH", 20, t["ink"])
    speedo_labels(f, t, mph)
    if t.get("badge"):
        badge(f, t["badge"], (240, 392))
    for x in (165, 315):
        f.screw((x, 240), 7)
    f.hub((240, 240), 36)
    out = f.save(folder, "speedo_480.png")
    layout["speedo"] = dict(center=[240, 240], sweep_deg=list(sweep), range=[0, top],
                            needle_length=234, needle_tail=50)
    speedo_preview(out, t, folder, 234, 50, angle(45, top, sweep), 13)


def fuel_temp(t, folder, layout):
    f = Face(480, t)
    fuel_c, temp_c = (62, 240), (418, 240)  # 120 px between the scales
    fuel_sweep, temp_sweep = (34, 146), (-34, -146)
    r_out, r_in = 124, 113
    warn = t["red"]
    for hub, sweep, low_red in ((fuel_c, fuel_sweep, True), (temp_c, temp_sweep, False)):
        a0, a1 = sorted(sweep)
        hub_ss = (f.s(hub[0]), f.s(hub[1]))
        if t["style"] == "si":
            si_comb(f, hub_ss, r_out, sweep, low_red)
            continue
        if t["band"]:
            f.band(hub_ss, r_out, r_in, a0, a1, t["band"])
            # A thin white edge outside the band, the minor dashes' width.
            f.band(hub_ss, r_out + 3, r_out, a0, a1, t["ink"])
        else:  # classic: a thin printed arc under the ticks
            f.band(hub_ss, r_out, r_out - 3, a0, a1, t["ink"])
        for i in range(5):
            deg = sweep[0] + (sweep[1] - sweep[0]) * i / 4
            red = (low_red and i == 4) or (not low_red and i == 0)
            f.tick(hub_ss, r_out + 3, r_in - (14 if i % 2 == 0 else 3), deg, 4.5 if i % 2 == 0 else 3,
                   warn if red else t["ink"])
    # F/E and H/C inside the arcs, level with the arc's top and bottom ends.
    def end_letter(hub, deg, inward):
        x, y = polar(hub, r_out, deg)
        return (x + inward * 24, y)
    for xy, letter in ((end_letter(fuel_c, fuel_sweep[0], -1), "F"), (end_letter(fuel_c, fuel_sweep[1], -1), "E"),
                       (end_letter(temp_c, temp_sweep[0], 1), "H"), (end_letter(temp_c, temp_sweep[1], 1), "C")):
        if t["style"] in ("classic", "si"):
            f.stamp(t["ink"], f.glyph(letter, 20, 0.8), xy)
        else:
            f.text(xy, letter, 28, t["ink"])

    # The warning-lamp symbols Honda prints on the EK cluster (ISO 7000
    # fuel and engine coolant temperature), each level with its hub at the
    # middle of the arc, as far in from the arc as before.
    icon_y = fuel_c[1]

    def pump(d):
        s = f.s(1.05)
        x, y = f.s(126) - 14 * s, f.s(icon_y) - 19 * s     # top left of a 30 x 38 icon
        d.rounded_rectangle([x, y, x + 20 * s, y + 34 * s], radius=3 * s, fill=255)   # body
        d.rectangle([x + 4 * s, y + 4 * s, x + 16 * s, y + 13 * s], fill=0)          # gauge window
        d.rectangle([x - 2 * s, y + 34 * s, x + 22 * s, y + 38 * s], fill=255)        # base
        w = int(3 * s)                                                                # hose and nozzle
        d.line([x + 20 * s, y + 25 * s, x + 25 * s, y + 25 * s, x + 27 * s, y + 22 * s,
                x + 27 * s, y + 8 * s], fill=255, width=w, joint="curve")
        d.line([x + 27 * s, y + 9 * s, x + 23 * s, y + 4 * s], fill=255, width=w)
        d.line([x + 23 * s, y + 4 * s, x + 20 * s, y + 4 * s], fill=255, width=int(2.4 * s))

    def coolant(d):
        s = f.s(1.05)
        x, y = f.s(366), f.s(icon_y) - 21 * s              # top of the stem
        d.rounded_rectangle([x - 3 * s, y, x + 3 * s, y + 26 * s], radius=3 * s, fill=255)  # stem
        d.ellipse([x - 6.5 * s, y + 22 * s, x + 6.5 * s, y + 35 * s], fill=255)             # bulb
        for k, length in ((4, 9), (10, 6), (16, 9)):                                         # scale
            d.line([x + 5 * s, y + k * s, x + (5 + length) * s, y + k * s], fill=255, width=int(2.4 * s))
        for row, yy in enumerate((y + 33 * s, y + 40 * s)):                                  # liquid
            for side in (-1, 1):
                start = 9 if row == 0 else 0           # the top wave stops short of the bulb
                pts = [(x + side * (start + i) * s, yy + math.sin((start + i) / 2.6) * 1.8 * s)
                       for i in range(0, 19 - start)]
                d.line(pts, fill=255, width=int(2.4 * s), joint="curve")
    if t["style"] == "spoon":  # the Spoon cluster labels its gauges in words
        f.text((128, icon_y), "FUEL", 17, t["ink"])
        f.text((352, icon_y), "W/T", 17, t["ink"])
    else:
        f.ink(t["ink"], pump)
        f.ink(t["ink"], coolant)
    if t.get("badge") == "si":  # the Si logo at the top, between the scales
        logo_file(f, "si", (240, 84), 84, SI_RED)
    for hub, dx in ((fuel_c, 22), (temp_c, -22)):
        f.screw((hub[0] + dx, hub[1] - 50), 5)
        f.screw((hub[0] + dx, hub[1] + 50), 5)
    f.hub(fuel_c, 17)
    f.hub(temp_c, 17)
    out = f.save(folder, "fueltemp_480.png")
    layout["fuel"] = dict(center=list(fuel_c), sweep_deg=list(fuel_sweep), range=[0, 100],
                          needle_length=128, needle_tail=24)
    layout["temp"] = dict(center=list(temp_c), sweep_deg=list(temp_sweep), range=[0, 100],
                          needle_length=128, needle_tail=24)
    p = needle(out, fuel_c, 128, 24, fuel_sweep[0] + (fuel_sweep[1] - fuel_sweep[0]) * 0.25, 9, t["needle"])
    p = needle(p, temp_c, 128, 24, temp_sweep[0] + (temp_sweep[1] - temp_sweep[0]) * 0.5, 9, t["needle"])
    p.save(os.path.join(folder, "fueltemp_480_preview.png"))


CLASSIC_SWEEP = (-130, 130)


def classic_tach(t, folder, layout):
    """The Classic theme's EK SiR tach, stretched to the trim's range."""
    f = Face(800, t)
    c, top = f.c, t["tach_max"] * 1000
    k = 400 / 372  # Classic design units -> px
    red_k = t["red_from"] / 1000
    end_k = t["tach_max"] + 0.25  # the red band runs a little past the last numeral
    deg = lambda rpm_k: CLASSIC_SWEEP[0] + (CLASSIC_SWEEP[1] - CLASSIC_SWEEP[0]) * rpm_k / t["tach_max"]
    R = 350 * k
    for i in range(t["tach_max"] * 4 + 1):
        rpm_k = i / 4
        if rpm_k >= red_k:
            continue
        if i % 4 == 0:
            f.tick(c, R, R - 34 * k, deg(rpm_k), 9.5 * k, t["ink"])
        else:
            f.tick(c, R, R - 22 * k, deg(rpm_k), 5 * k, t["ink"])
    # segmented red band with dark separators every 250 rpm, a white end cap
    f.band(c, R, R - 22 * k, deg(red_k), deg(end_k), t["red"])
    for i in range(int(red_k * 4) + 1, int(end_k * 4)):
        f.tick(c, R + 2 * k, R - 24 * k, deg(i / 4), 2.6 * k, t["face"][1])
    f.tick(c, R, R - 34 * k, deg(red_k), 9.5 * k, t["red"])
    f.tick(c, R + k, R - 23 * k, deg(end_k) + 0.9, 5 * k, t["ink"])
    # hatched red zone inside the band: the Classic wedge's size, from the redline
    hatch = Image.new("L", f.img.size, 0)
    hd = ImageDraw.Draw(hatch)
    steps = 120
    if "hatch_k" in t:  # a trim's own block, in thousands of rpm
        a0, a1 = deg(t["hatch_k"][0]), deg(t["hatch_k"][1])
    else:
        a0 = deg(red_k - 0.22)
        a1 = a0 + (CLASSIC_SWEEP[1] - CLASSIC_SWEEP[0]) * 1.58 / 9  # Classic: 1.58k of a 9k sweep
    outer = [polar(c, f.s(238 * k), a0 + (a1 - a0) * i / steps) for i in range(steps + 1)]
    inner = [polar(c, f.s(178 * k), a1 - (a1 - a0) * i / steps) for i in range(steps + 1)]
    hd.polygon(outer + inner, fill=255)
    stripes = Image.new("L", f.img.size, 0)
    sd = ImageDraw.Draw(stripes)
    S, pitch, slope = f.S, f.s(22 * k), math.tan(math.radians(-17))
    y = -S
    while y < 2 * S:
        sd.polygon([(0, y), (S, y + slope * S), (S, y + slope * S + pitch * 0.58), (0, y + pitch * 0.58)], fill=255)
        y += pitch
    f.ink(t["red"], lambda d: None, soften=0)
    mask = ImageChops.multiply(hatch, stripes).filter(ImageFilter.GaussianBlur(SS * 0.35))
    f.img = Image.composite(Image.new("RGB", f.img.size, t["red"]), f.img, mask)
    # numerals: two-digit ones squeezed a little more so they keep the spacing
    for n in range(t["tach_max"] + 1):
        f.numeral(str(n), 38 * k, deg(n), (400, 400), R - 34 * k, 22 * k,
                  t["red"] if n >= red_k else t["ink"], 0.74 if n < 10 else 0.6)
    f.stamp(t["ink"], f.glyph("x1000r/min", 22 * k, 0.95), (400, 230))
    tach_counters(f)
    for x in (296, 504):
        f.screw((x, 404), 7)
    f.hub((400, 400), 46)
    out = f.save(folder, "tach_800.png")
    layout["tach"] = dict(center=[400, 400], sweep_deg=list(CLASSIC_SWEEP), range=[0, top],
                          red_from=t["red_from"], needle_length=364, needle_tail=44,
                          odometer_box=list(ODO_BOX), odometer_cells=ODO_CELLS,
                          trip_box=list(TRIP_BOX), trip_cells=4)
    tach_preview(out, t, folder, top, CLASSIC_SWEEP)


def logo_file(f, kind, xy, width, tint=None):
    """Pastes src/logos/<kind>.png (its own colours, or tint) centred on xy;
    False if absent."""
    path = os.path.join(LOGOS, kind + ".png")
    if not os.path.exists(path):
        return False
    logo = Image.open(path).convert("RGBA")
    if tint:
        solid = Image.new("RGBA", logo.size, tint + (255,))
        solid.putalpha(logo.getchannel("A"))
        logo = solid
    logo = logo.crop(logo.getbbox())
    w = int(f.s(width))
    logo = logo.resize((w, max(1, int(logo.height * w / logo.width))), Image.LANCZOS)
    f.img.paste(logo, (int(f.s(xy[0]) - logo.width / 2), int(f.s(xy[1]) - logo.height / 2)), logo)
    return True


def badge(f, kind, xy):
    """The trim's badge: its logo file, else the lettering recreated in print."""
    if logo_file(f, kind, xy, {"si": 58, "type_r": 112, "spoon": 118, "mugen": 104}[kind]):
        return
    x, y = xy
    if kind == "si":  # EM1 badge: bold italic S in silver, the i in red
        s_mask = f.glyph("S", 30, 0.92, 0.22, BLACK)
        i_mask = f.glyph("i", 30, 0.92, 0.22, BLACK)
        w = (s_mask.width + i_mask.width) / SS + 2
        f.stamp((214, 216, 222), s_mask, (x - w / 2 + s_mask.width / SS / 2, y))
        f.stamp(CLASSIC_RED, i_mask, (x + w / 2 - i_mask.width / SS / 2, y))
    elif kind == "type_r":  # TYPE in white, R in red, a red bar beneath
        type_mask = f.glyph("TYPE", 20, 0.9, 0.18, BLACK)
        r_mask = f.glyph("R", 24, 0.9, 0.18, BLACK)
        w = (type_mask.width + r_mask.width) / SS + 6
        f.stamp(CLASSIC_WHITE, type_mask, (x - w / 2 + type_mask.width / SS / 2, y))
        f.stamp(CLASSIC_RED, r_mask, (x + w / 2 - r_mask.width / SS / 2, y - 1))
        f.ink(CLASSIC_RED, lambda d: d.polygon([(f.s(x - w / 2 + 4), f.s(y + 15)), (f.s(x + w / 2 + 2), f.s(y + 15)),
                                                (f.s(x + w / 2), f.s(y + 18)), (f.s(x - w / 2 + 2), f.s(y + 18))], fill=255))
    elif kind == "mugen":  # 無限 in bold, MUGEN small beneath, in the face's ink
        kanji = ImageFont.truetype("C:/Windows/Fonts/YuGothB.ttc", int(f.s(34)))
        size = (int(f.s(96)), int(f.s(46)))
        m = Image.new("L", size, 0)
        ImageDraw.Draw(m).text((size[0] / 2, size[1] / 2), "無限", font=kanji, fill=255, anchor="mm")
        m = m.transform(m.size, Image.AFFINE, (1, 0.18, -size[1] * 0.09, 0, 1, 0), Image.BICUBIC)
        f.stamp(f.t["ink"], m, (x, y - 6))
        f.stamp(f.t["ink"], f.glyph("MUGEN", 10, 1.0, 0.1, BLACK), (x, y + 20))
    elif kind == "spoon":  # SPOON wordmark, long underline, small SPORTS
        word = f.glyph("SPOON", 20, 1.0, 0.0, BLACK)
        ww = word.width / SS
        f.stamp(CLASSIC_WHITE, word, (x, y - 4))
        f.ink((250, 196, 0), lambda d: d.rectangle([f.s(x - ww / 2), f.s(y + 9), f.s(x + ww / 2 + 6), f.s(y + 11)], fill=255))
        f.stamp(CLASSIC_WHITE, f.glyph("SPORTS", 6, 1.0, 0.0, BLACK), (x + ww / 2 - 12, y + 17))


def classic_speedo(t, folder, layout):
    """The Classic theme's speedo (mph only), to the trim's top speed."""
    f = Face(480, t)
    c, top = f.c, t["speedo_max"]
    k = 240 / 372
    R = 350 * k
    deg = lambda mph: CLASSIC_SWEEP[0] + (CLASSIC_SWEEP[1] - CLASSIC_SWEEP[0]) * mph / top
    for v in range(0, top + 1, 5):
        if v % 20 == 0:
            f.tick(c, R, R - 34 * k, deg(v), 9.5 * k, t["ink"])
        elif v % 10 == 0:
            f.tick(c, R, R - 22 * k, deg(v), 5 * k, t["ink"])
        else:
            f.tick(c, R, R - 14 * k, deg(v), 3.2 * k, t["ink"])
    for v in range(0, top + 1, 20):
        f.numeral(str(v), 34 * k, deg(v), (240, 240), R - 34 * k, 12 * k, t["ink"], 0.74 if v < 100 else 0.66)
    kmh_scale(f, t, deg, top)
    speedo_counters(f)
    speedo_labels(f, t, lambda y: f.stamp(t["ink"], f.glyph("mph", 26 * k, 0.95), (240, y)))
    badge(f, t["badge"], (240, 402))
    f.hub((240, 240), 30)
    out = f.save(folder, "speedo_480.png")
    layout["speedo"] = dict(center=[240, 240], sweep_deg=list(CLASSIC_SWEEP), range=[0, top],
                            needle_length=218, needle_tail=30)
    speedo_preview(out, t, folder, 218, 30, deg(45), 12)


def arc_text(f, txt, radius, center_deg, px, color, spacing=1.0):
    """Text along an arc above the hub, reading left to right."""
    fnt = ImageFont.truetype(MICRO, int(px * SS * 0.8))
    widths = [fnt.getlength(ch) / SS * 0.85 + spacing for ch in txt]
    total = sum(widths)
    deg_per_px = 180 / (math.pi * radius)
    start = center_deg - total * deg_per_px / 2
    for ch, w in zip(txt, widths):
        mid = start + w / 2 * deg_per_px
        if ch.strip():
            size = int(f.s(px) * 2)
            m = Image.new("L", (size, size), 0)
            ImageDraw.Draw(m).text((size / 2, size / 2), ch, font=fnt, fill=255, anchor="mm")
            m = m.rotate(-mid, resample=Image.BICUBIC)
            f.stamp(color, m, polar((400, 400), radius, mid))
        start += w * deg_per_px


def spoon_tach(t, folder, layout):
    """The Spoon Sports tach: white EK numerals, orange hatch and a red wedge."""
    f = Face(800, t)
    c, top = f.c, t["tach_max"] * 1000
    deg = lambda rpm: angle(rpm, top, TACH_SWEEP)
    for rpm in range(0, top + 1, 250):
        if rpm % 1000 == 0:
            f.tick(c, 398, 352, deg(rpm), 5.5, t["ink"])
        elif rpm % 500 == 0:
            f.tick(c, 398, 366, deg(rpm), 4, t["ink"])
        else:
            f.tick(c, 398, 378, deg(rpm), 2.6, t["ink"])
    # From the Spoon cluster: a black and yellow hazard-striped block between
    # 8 and 9, a gap, then a red band from 9,000 to 11,000, inside the numerals
    def ring(r_out, r_in, rpm0, rpm1):
        m = Image.new("L", f.img.size, 0)
        steps, a0, a1 = 80, deg(rpm0), deg(rpm1)
        ImageDraw.Draw(m).polygon(
            [polar(c, f.s(r_out), a0 + (a1 - a0) * i / steps) for i in range(steps + 1)] +
            [polar(c, f.s(r_in), a1 - (a1 - a0) * i / steps) for i in range(steps + 1)], fill=255)
        return m
    block = ring(262, 206, 8100, 8850)
    f.img = Image.composite(Image.new("RGB", f.img.size, (14, 14, 16)), f.img,
                            block.filter(ImageFilter.GaussianBlur(SS * 0.35)))
    stripes = Image.new("L", f.img.size, 0)
    sd = ImageDraw.Draw(stripes)
    S, pitch = f.S, f.s(21)
    y = -S
    while y < 2 * S:  # stripes rising to the right, as on the face
        sd.polygon([(0, y), (S, y - S), (S, y - S + pitch * 0.6), (0, y + pitch * 0.6)], fill=255)
        y += pitch
    mask = ImageChops.multiply(block, stripes).filter(ImageFilter.GaussianBlur(SS * 0.35))
    f.img = Image.composite(Image.new("RGB", f.img.size, t["hatch"]), f.img, mask)
    f.img = Image.composite(Image.new("RGB", f.img.size, t["red"]), f.img,
                            ring(262, 196, 9000, 11000).filter(ImageFilter.GaussianBlur(SS * 0.35)))
    for n in range(t["tach_max"] + 1):
        f.numeral(str(n), 38, deg(n * 1000), (400, 400), 352, 18, t["ink"], 0.74 if n < 10 else 0.62)
    arc_text(f, "x1000r/min SPOON SPORTS", 278, -6, 20, t["accent"], spacing=4.5)
    tach_counters(f)
    for x in (296, 504):
        f.screw((x, 404), 8)
    f.hub((400, 400), 44)
    out = f.save(folder, "tach_800.png")
    layout["tach"] = dict(center=[400, 400], sweep_deg=list(TACH_SWEEP), range=[0, top],
                          red_from=t["red_from"], needle_length=390, needle_tail=80,
                          odometer_box=list(ODO_BOX), odometer_cells=ODO_CELLS,
                          trip_box=list(TRIP_BOX), trip_cells=4)
    tach_preview(out, t, folder, top, TACH_SWEEP)



def si_comb(f, hub_ss, r_out, sweep, low_red):
    """The Si fuel/temperature scale: a comb of short dashes, no arc line.
    Long thick dashes at the ends, medium ones at the quarters, the empty /
    hot end in red."""
    steps = 20
    for i in range(steps + 1):
        deg = sweep[0] + (sweep[1] - sweep[0]) * i / steps
        red = (low_red and i == steps) or (not low_red and i == 0)
        if i in (0, steps):
            length, width = 17, 4.5
        elif i % 5 == 0:
            length, width = 12, 3
        else:
            length, width = 8, 2
        f.tick(hub_ss, r_out, r_out - length, deg, width, f.t["red"] if red else f.t["ink"])


# Si speedo print, measured from photos of a US Si and scaled to the 240 px
# face radius (the swapped layout scales it to 800 px).
SI_KMH_INK = (172, 174, 180)  # the km/h print is greyer than the mph
SI_ZERO_PAST = 7  # degrees the 0 numerals sit past their tick
SI_KMH_LABEL = (184, 338)
SI_MPH_LABEL = (158, 380)
SI_MAINTENANCE_Y = (418, 432)
SI_MAINTENANCE_CAP = 8
SI_MAINTENANCE_WIDTH = 104
SI_LAMP_SIZE = (12, 9)  # at 800 px; drawn (and lit) by the firmware


def si_speedo(t, folder, layout):
    """The US Si speedo: 0 to 140 mph, a tick every 2 mph, the km/h ring in
    white inside, mph beside the 0, MAINTENANCE REQUIRED at the bottom."""
    f = Face(480, t)
    c, top = f.c, t["speedo_max"]
    deg = lambda mph: angle(mph, top, SPEEDO_SWEEP)
    for mph in range(0, top + 1, 2):
        if mph % 20 == 0:
            f.tick(c, 241, 222, deg(mph), 5, t["ink"])
        elif mph % 10 == 0:
            f.tick(c, 241, 227, deg(mph), 3.2, t["ink"])
        else:
            f.tick(c, 241, 233, deg(mph), 1.8, t["ink"])
    for mph in range(20, top + 1, 20):
        f.numeral(str(mph), 38 * 0.66, deg(mph), (240, 240), 222, 3, t["ink"],
                  0.74 if mph < 100 else 0.64)
    f.numeral("0", 38 * 0.66, deg(0) - SI_ZERO_PAST, (240, 240), 228, 0, t["ink"])
    # km/h: numbers outside, a round dot inside each, every 20 from 0
    kmh = 0
    while kmh * 0.621371 <= top:
        a = deg(kmh * 0.621371)
        x, y = polar((240, 240), 120, a)
        f.ink(SI_KMH_INK, lambda d, x=x, y=y: d.ellipse(
            [f.s(x - 1.8), f.s(y - 1.8), f.s(x + 1.8), f.s(y + 1.8)], fill=255), soften=0.2)
        f.numeral(str(kmh), 8.5, a, (240, 240), 150, 0, SI_KMH_INK, 0.74 if kmh < 100 else 0.66)
        kmh += 20
    f.stamp(SI_KMH_INK, f.glyph("km/h", 9.5, 0.95), SI_KMH_LABEL)
    f.stamp(t["ink"], f.glyph("mph", 14, 0.95), SI_MPH_LABEL)
    speedo_counters(f)
    natural = f.glyph("MAINTENANCE", SI_MAINTENANCE_CAP).width / f.s(1)
    squeeze = SI_MAINTENANCE_WIDTH / natural
    for word, y in zip(("MAINTENANCE", "REQUIRED"), SI_MAINTENANCE_Y):
        f.stamp(t["ink"], f.glyph(word, SI_MAINTENANCE_CAP, squeeze, thin=LIGHT), (240, y))
    # the lamp sits left of REQUIRED, under the start of MAINTENANCE
    required = f.glyph("REQUIRED", SI_MAINTENANCE_CAP, squeeze).width / f.s(1)
    k = 800 / 480
    lamp_x = (240 - required / 2 - 6) * k - SI_LAMP_SIZE[0]
    lamp_y = SI_MAINTENANCE_Y[1] * k - SI_LAMP_SIZE[1] / 2
    if swapped():
        print("Si maintenance lamp (800 px): x0 %.0f y0 %.0f size %d x %d" % (
            lamp_x, lamp_y, *SI_LAMP_SIZE))
    for x in (167, 313):
        f.screw((x, 237), 7)
    f.hub((240, 240), 36)
    out = f.save(folder, "speedo_480.png")
    layout["speedo"] = dict(center=[240, 240], sweep_deg=list(SPEEDO_SWEEP), range=[0, top],
                            needle_length=234, needle_tail=50)
    speedo_preview(out, t, folder, 234, 50, deg(45), 13)


def kmh_speedo(t, folder, layout):
    """A km/h speedo on the Si layout (the Mugen): a tick every 5 km/h to the
    top, numbers every 20, km/h over the trip window, the badge below."""
    f = Face(480, t)
    c, top = f.c, t["speedo_max"]
    deg = lambda kmh: angle(kmh, top, SPEEDO_SWEEP)
    for kmh in range(0, top + 1, 5):
        if kmh % 20 == 0:
            f.tick(c, 241, 222, deg(kmh), 5, t["ink"])
        elif kmh % 10 == 0:
            f.tick(c, 241, 227, deg(kmh), 3.2, t["ink"])
        else:
            f.tick(c, 241, 233, deg(kmh), 1.8, t["ink"])
    for kmh in range(20, top + 1, 20):
        f.numeral(str(kmh), 38 * 0.62, deg(kmh), (240, 240), 222, 3, t["ink"],
                  0.74 if kmh < 100 else 0.6)
    f.numeral("0", 38 * 0.62, deg(0) - SI_ZERO_PAST, (240, 240), 228, 0, t["ink"])
    # over the trip window (240 x 161 in 480 px), as on the Mugen face
    f.stamp(t["ink"], f.glyph("km/h", 15, 0.95), (240, 146))
    speedo_counters(f)
    badge(f, t["badge"], (240, 386))
    for x in (167, 313):
        f.screw((x, 237), 7)
    f.hub((240, 240), 36)
    out = f.save(folder, "speedo_480.png")
    # The firmware's range is in mph: 240 km/h is 149.1 mph.
    layout["speedo"] = dict(center=[240, 240], sweep_deg=list(SPEEDO_SWEEP), range=[0, top], unit="km/h",
                            range_mph=[0, round(top * 0.621371, 1)], needle_length=234, needle_tail=50)
    speedo_preview(out, t, folder, 234, 50, deg(72), 13)


def speedo_for(t):
    """The speedo drawing for a trim's style."""
    if t.get("speedo_kmh"):
        return kmh_speedo
    return {"classic": classic_speedo, "si": si_speedo}.get(t["style"], speedometer)


def si_tach(t, folder, layout):
    """The US Si tach: 0 to 9, a tick every 250 rpm, a thin solid red arc at
    the rim from the redline, a hatched red zone inside it, 8 and 9 in red."""
    f = Face(800, t)
    c, top = f.c, t["tach_max"] * 1000
    deg = lambda rpm: angle(rpm, top, TACH_SWEEP)
    red, band_end = t["red_from"], t.get("band_end", top + 600)
    for rpm in range(0, red, 100):
        if rpm % 1000 == 0:
            f.tick(c, 401, 374, deg(rpm), 7, t["ink"])
        elif rpm % 500 == 0:
            f.tick(c, 401, 380, deg(rpm), 3.4, t["ink"])
        else:
            f.tick(c, 401, 387, deg(rpm), 2.2, t["ink"])
    # Wide red band at the rim from the redline to past the last numeral,
    # cut by thin dark lines every 500 rpm.
    f.band(c, 401, 374, deg(red), deg(band_end), t["red"])
    for rpm in range(red + 500, band_end, 500):
        f.tick(c, 403, 372, deg(rpm), 2.4, t["face"][1])
    # Hatched zone just inside the 8 and 9: a full-width arc from a little
    # above the redline down to 9,500.
    hatch = Image.new("L", f.img.size, 0)
    r_out, r_in, steps = 278, 172, 60
    rpm0, rpm1 = t.get("hatch_rpm", (red - 250, red + 1500))
    outer = [polar((400, 400), r_out, deg(rpm0 + (rpm1 - rpm0) * i / steps)) for i in range(steps + 1)]
    inner = [polar((400, 400), r_in, deg(rpm1 - (rpm1 - rpm0) * i / steps)) for i in range(steps + 1)]
    ImageDraw.Draw(hatch).polygon([(f.s(x), f.s(y)) for x, y in outer + inner], fill=255)
    stripes = Image.new("L", f.img.size, 0)
    sd = ImageDraw.Draw(stripes)
    S, pitch, rise = f.S, f.s(27), math.tan(math.radians(22))
    y = -S
    while y < 2 * S:  # shallow stripes rising to the right, as on the face
        sd.polygon([(0, y), (S, y - S * rise), (S, y - S * rise + pitch * 0.55), (0, y + pitch * 0.55)],
                   fill=255)
        y += pitch
    mask = ImageChops.multiply(hatch, stripes).filter(ImageFilter.GaussianBlur(SS * 0.35))
    f.img = Image.composite(Image.new("RGB", f.img.size, t["red"]), f.img, mask)
    for n in range(1, t["tach_max"] + 1):
        f.numeral(str(n), 76 * 0.66, deg(n * 1000), (400, 400), 374, 12,
                  t["red"] if n * 1000 >= red else t["ink"], 0.74)
    f.numeral("0", 76 * 0.66, deg(0) - SI_ZERO_PAST, (400, 400), 384, 0, t["ink"])
    # x1000r/min above the hub; higher when the trip window is under it
    f.stamp(t["ink"], f.glyph("x1000r/min", 22 * 400 / 372, 0.95),
            (400, 242 if swapped() else 222))
    tach_counters(f)
    for x in (296, 504):
        f.screw((x, 404), 8)
    f.hub((400, 400), 48)
    out = f.save(folder, "tach_800.png")
    layout["tach"] = dict(center=[400, 400], sweep_deg=list(TACH_SWEEP), range=[0, top],
                          red_from=red, needle_length=390, needle_tail=80,
                          odometer_box=list(ODO_BOX), odometer_cells=ODO_CELLS,
                          trip_box=list(TRIP_BOX), trip_cells=4)
    tach_preview(out, t, folder, top, TACH_SWEEP)


def build_swapped(t, folder):
    """Speedo at 800 for the centre, tach at 480 for the left."""
    global SS
    tach_fn = {"classic": classic_tach, "spoon": spoon_tach, "si": si_tach}.get(t["style"], tachometer)
    speedo_fn = speedo_for(t)
    passes = (
        (800, 480, tach_fn, {"tach_800.png": "tach_480.png",
                             "tach_800_preview.png": "tach_480_preview.png"}),
        (480, 800, speedo_fn, {"speedo_480.png": "speedo_800.png",
                               "speedo_480_preview.png": "speedo_800_preview.png"}),
    )
    for design, out, draw, names in passes:
        SS = 3 * out / design
        RENDER.update(out=out, ratio=design / out, names=names, swap=True)
        try:
            draw(t, folder, {})
        finally:
            RENDER.clear()
            SS = 3


def build(key):
    t = TRIMS[key]
    folder = os.path.join(ROOT, key)
    os.makedirs(folder, exist_ok=True)
    layout = {"note": "angles in degrees clockwise from 12 o'clock", "trim": t["name"],
              "needle_rgb": "%02X%02X%02X" % t["needle"]}
    if t["style"] == "classic":
        classic_tach(t, folder, layout)
        classic_speedo(t, folder, layout)
    elif t["style"] == "spoon":
        spoon_tach(t, folder, layout)
        speedometer(t, folder, layout)
    elif t["style"] == "si":
        si_tach(t, folder, layout)
        speedo_for(t)(t, folder, layout)
    else:
        tachometer(t, folder, layout)
        speedometer(t, folder, layout)
    fuel_temp(t, folder, layout)
    build_swapped(t, folder)
    with open(os.path.join(folder, "layout.json"), "w") as handle:
        json.dump(layout, handle, indent=2)
    print("Civic EK", t["name"], "->", folder)


if __name__ == "__main__":
    random.seed(1)
    for key in sys.argv[1:] or list(TRIMS):
        build(key)
