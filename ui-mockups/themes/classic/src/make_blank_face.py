"""
Blank classic face - the woven texture and lighting of the tach and side
screens with nothing printed on it. The firmware draws pages that are not
built from artwork (gauges, peaks, timer, pressure, air ride and climate
controls, the center's Air Ride/Climate/log views) on top of it.

Outputs:
  face_480_round.png  - side displays
  face_800_round.png  - center
"""
from PIL import Image, ImageChops, ImageDraw, ImageFilter

SS = 3
FACE_RGB = (19, 19, 21)
CELL_PX = 4  # weave cell, the same size on every screen


def blank_face(size):
    big = size * SS
    centre = big / 2
    k = size / 480  # lighting is laid out for the 480 screen

    def s(v):
        return v * SS * k

    cell = CELL_PX * SS
    tile = Image.new("L", (cell * 2, cell * 2), 128)
    td = ImageDraw.Draw(tile)
    td.rectangle([0, 0, cell - 1, cell - 1], fill=146)
    td.rectangle([cell, cell, 2 * cell - 1, 2 * cell - 1], fill=146)
    td.rectangle([cell, 0, 2 * cell - 1, cell - 1], fill=112)
    td.rectangle([0, cell, cell - 1, 2 * cell - 1], fill=112)
    for edge in (0, cell):
        td.line([(edge, 0), (edge, 2 * cell)], fill=96, width=max(1, SS // 2))
        td.line([(0, edge), (2 * cell, edge)], fill=96, width=max(1, SS // 2))
    tile = tile.filter(ImageFilter.GaussianBlur(SS * 0.45))
    tex = Image.new("L", (big, big))
    for y in range(0, big, tile.height):
        for x in range(0, big, tile.width):
            tex.paste(tile, (x, y))
    face = Image.merge("RGB", [tex.point(lambda v, c=c: max(0, min(255, c + (v - 128) * 0.24)))
                               for c in FACE_RGB])

    light = Image.new("L", face.size, 0)
    ImageDraw.Draw(light).ellipse([centre - s(180), centre - s(235), centre + s(180), centre + s(80)],
                                  fill=255)
    light = light.filter(ImageFilter.GaussianBlur(s(66)))
    face = Image.composite(ImageChops.add(face, Image.new("RGB", face.size, (12, 12, 13))), face, light)

    rim = Image.new("L", face.size, 255)
    ImageDraw.Draw(rim).ellipse([centre - s(170), centre - s(170), centre + s(170), centre + s(170)], fill=0)
    rim = rim.filter(ImageFilter.GaussianBlur(s(45))).point(lambda v: int(v * 0.18))
    face = Image.composite(Image.new("RGB", face.size, (4, 4, 5)), face, rim)
    return face.resize((size, size), Image.LANCZOS)


if __name__ == "__main__":
    blank_face(480).save("../face_480_round.png")
    blank_face(800).save("../face_800_round.png")
