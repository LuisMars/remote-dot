# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws Remote Dot's icons and writes them as alpha masks to main/icon_masks.h.

All icons are original drawings on one 48 x 48 grid with one stroke weight. Run from the app's folder:

    env -i HOME=$HOME PATH=/usr/bin:/bin /usr/bin/python3 tools/make_icons.py

It needs Pillow. The same input gives the same file.
"""
import math
from pathlib import Path

from PIL import Image, ImageDraw

GRID = 48      # the units the drawings are in
SS = 8         # samples a pixel, each way
STROKE = 4.0   # the line, in pixels, up to 56 px; a bigger mask has a heavier one to match


class Pen:
    """Draws in grid units on a mask of `size` pixels. ink=0 rubs out."""

    def __init__(self, size):
        self.size = size
        self.k = size * SS / GRID
        self.image = Image.new("L", (size * SS, size * SS), 0)
        self.draw = ImageDraw.Draw(self.image)
        self.width = STROKE * SS * max(1, size / 56)   # in samples

    def _p(self, p):
        return (p[0] * self.k, p[1] * self.k)

    def line(self, *points, w=1.0, ink=255, closed=False):
        points = [self._p(p) for p in points]
        if closed:
            points.append(points[0])
        width = self.width * w
        r = width / 2
        for a, b in zip(points, points[1:]):
            self.draw.line([a, b], fill=ink, width=round(width))
        for x, y in points:
            self.draw.ellipse([x - r, y - r, x + r, y + r], fill=ink)

    def poly(self, *points, round_=1.0, ink=255):
        """A filled shape; its corners are rounded by a line round_ strokes wide."""
        self.draw.polygon([self._p(p) for p in points], fill=ink)
        if round_:
            self.line(*points, w=round_, ink=ink, closed=True)

    def disc(self, x, y, r, ink=255):
        cx, cy, r = x * self.k, y * self.k, r * self.k
        self.draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=ink)

    def ring(self, x, y, r, w=1.0, ink=255):
        self.arc(x, y, r, 0, 360, w=w, ink=ink)

    def arc(self, x, y, r, start, end, w=1.0, ink=255):
        """Degrees clockwise from three o'clock."""
        self.line(*arc(x, y, r, start, end), w=w, ink=ink)

    def box(self, x0, y0, x1, y1, r, w=1.0, ink=255):
        self.line(*rounded(x0, y0, x1, y1, r), w=w, ink=ink, closed=True)

    def block(self, x0, y0, x1, y1, r, ink=255):
        self.poly(*rounded(x0, y0, x1, y1, r), round_=0, ink=ink)

    def mask(self):
        return self.image.resize((self.size, self.size), Image.LANCZOS)


def arc(x, y, r, start, end, n=72):
    steps = max(2, int(n * abs(end - start) / 360))
    return [(x + r * math.cos(math.radians(start + (end - start) * i / steps)),
             y + r * math.sin(math.radians(start + (end - start) * i / steps))) for i in range(steps + 1)]


def rounded(x0, y0, x1, y1, r):
    return (arc(x1 - r, y0 + r, r, -90, 0) + arc(x1 - r, y1 - r, r, 0, 90)
            + arc(x0 + r, y1 - r, r, 90, 180) + arc(x0 + r, y0 + r, r, 180, 270))


def triangle(p, x, w=16, h=26, y=24):
    """Pointing right from x."""
    p.poly((x, y - h / 2), (x + w, y), (x, y + h / 2), round_=1.1)


# ---- the universal ones ----

def power(p):
    p.arc(24, 26, 17, -55, 235, w=1.15)
    p.line((24, 5), (24, 23), w=1.15)


def speaker(p, x=0, y=24, s=1.0):
    p.poly((x + 5 * s, y - 6 * s), (x + 12 * s, y - 6 * s), (x + 22 * s, y - 15 * s), (x + 22 * s, y + 15 * s),
           (x + 12 * s, y + 6 * s), (x + 5 * s, y + 6 * s), round_=.9)


def mute(p):
    speaker(p)
    p.line((30, 17), (43, 31), w=1.1)
    p.line((43, 17), (30, 31), w=1.1)


def volume(p):
    speaker(p)
    p.arc(22, 24, 11, -45, 45)
    p.arc(22, 24, 20, -48, 48)


def home(p):
    p.line((4, 24), (24, 6), (44, 24), w=1.15)
    p.line((10, 21), (10, 42), (38, 42), (38, 21), w=1.15)
    p.line((20, 42), (20, 30), (28, 30), (28, 42))


def play(p):
    p.poly((12, 7), (41, 24), (12, 41), round_=1.2)


def pause(p):
    p.block(10, 7, 20, 41, 3)
    p.block(28, 7, 38, 41, 3)


def play_pause(p):
    triangle(p, 4, w=20, h=28)
    p.block(30, 10, 35, 38, 2)
    p.block(40, 10, 45, 38, 2)


def forward(p):
    triangle(p, 4)
    triangle(p, 27)


def rewind(p):
    for x in (21, 44):
        p.poly((x, 11), (x - 16, 24), (x, 37), round_=1.1)


def up(p):
    p.line((9, 31), (24, 16), (39, 31), w=1.5)


def down(p):
    p.line((9, 17), (24, 32), (39, 17), w=1.5)


def left(p):
    p.line((31, 9), (16, 24), (31, 39), w=1.5)


def right(p):
    p.line((17, 9), (32, 24), (17, 39), w=1.5)


def chevron(p):
    p.line((30, 9), (15, 24), (30, 39), w=1.15)


def back(p):   # the return arrow
    p.line((17, 8), (7, 18), (17, 28), w=1.15)
    p.line(*([(7, 18), (29, 18)] + arc(29, 29, 11, -90, 90) + [(18, 40)]), w=1.15)


def minus_small(p):
    p.line((10, 24), (38, 24), w=1.9)


def plus_big(p):   # a rocker's sign, the largest thing on its key
    p.line((9, 24), (39, 24), w=2.15)
    p.line((24, 9), (24, 39), w=2.15)


def minus_big(p):
    p.line((9, 24), (39, 24), w=2.15)


def plus(p):
    p.line((7, 24), (41, 24), w=1.4)
    p.line((24, 7), (24, 41), w=1.4)


# ---- the ones with a word ----

def input_(p):   # an arrow into a set
    p.line((18, 13), (18, 9), (43, 9), (43, 39), (18, 39), (18, 35))
    p.line((4, 24), (30, 24))
    p.line((22, 15), (31, 24), (22, 33))


def menu(p):
    for y in (12, 24, 36):
        p.line((7, y), (41, y), w=1.15)


def more(p):
    for x in (9, 24, 39):
        p.disc(x, 24, 5)


def swing(p):   # a small fan, turning to and fro
    p.arc(24, 30, 21, 222, 318, w=1.1)
    p.line((6, 9), (8.4, 16), (15, 14))
    p.line((42, 9), (39.6, 16), (33, 14))
    for a in (-90, 30, 150):
        t = math.radians(a)
        p.line((24, 32), (24 + 9 * math.cos(t), 32 + 9 * math.sin(t)), w=2.0)
    p.disc(24, 32, 2.2, ink=0)


def timer(p):
    p.ring(24, 27, 16)
    p.line((24, 18), (24, 27), (31, 31))
    p.line((19, 4), (29, 4))
    p.line((24, 4), (24, 10))


def flame(p):
    outline = [(25, 4), (28, 12), (36, 19), (39, 28), (37, 36), (31, 42), (24, 44), (16, 42), (11, 36), (9, 28),
               (12, 20), (16, 15), (18, 22), (22, 20), (25, 13)]
    p.line(*outline, closed=True)
    p.poly((24, 26), (30, 33), (28, 38), (24, 39), (19, 37), (19, 32), round_=.7)


def snow(p):
    for a in range(0, 180, 60):
        c, s = math.cos(math.radians(a + 90)), math.sin(math.radians(a + 90))
        p.line((24 - 20 * c, 24 - 20 * s), (24 + 20 * c, 24 + 20 * s), w=.9)
    for a in range(0, 360, 60):
        t = math.radians(a + 90)
        at = (24 + 13 * math.cos(t), 24 + 13 * math.sin(t))
        for side in (-50, 50):
            u = t + math.radians(side)
            p.line(at, (at[0] + 6.5 * math.cos(u), at[1] + 6.5 * math.sin(u)), w=.8)


def sun(p):
    p.ring(24, 24, 9)
    for a in range(0, 360, 45):
        c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
        p.line((24 + 16 * c, 24 + 16 * s), (24 + 20 * c, 24 + 20 * s))


def bulb_glass(p, dy=0):
    neck = [(18, 33 + dy), (18, 30 + dy)]
    p.line(*(neck[::-1] + [(18, 33 + dy), (30, 33 + dy), (30, 30 + dy)] + arc(24, 21 + dy, 11, 56, -236)), closed=True)
    p.line((19, 39 + dy), (29, 39 + dy))
    p.line((21, 44 + dy), (27, 44 + dy), w=.9)


def bulb(p):
    bulb_glass(p)


def on(p):   # a lamp that shines: full, with rays
    bulb_glass(p, 1)
    p.disc(24, 22, 11)
    for a in (180, 225, 270, 315, 360):
        c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
        p.line((24 + 16 * c, 22 + 16 * s), (24 + 20 * c, 22 + 20 * s))


def off(p):   # and one that does not: empty, and struck out
    bulb_glass(p)
    p.line((7, 6), (41, 40), w=2.6, ink=0)
    p.line((8, 7), (40, 39), w=1.15)


def ok(p):
    p.ring(24, 24, 19)
    p.line((15, 24), (21, 31), (33, 17), w=1.15)


def ch(p):   # a set with its aerial
    p.box(5, 17, 43, 42, 5)
    p.line((14, 5), (24, 16), (34, 5))


def bass(p):   # a loudspeaker cabinet
    p.box(9, 4, 39, 44, 5)
    p.disc(24, 13, 3.5)
    p.ring(24, 30, 8)
    p.disc(24, 30, 2.5)


def speed(p):   # a gauge
    p.arc(24, 29, 19, 180, 360)
    p.line((5, 29), (8, 38))
    p.line((43, 29), (40, 38))
    p.line((24, 29), (33, 19), w=1.1)
    p.disc(24, 29, 4.5)


def steps(p, n):
    for i in range(3):
        x0, top = 5 + i * 14, 28 - i * 11
        p.block(x0, top, x0 + 10, 43, 2.5, ink=255 if i < n else 110)


def speed1(p):
    steps(p, 1)


def speed2(p):
    steps(p, 2)


def speed3(p):
    steps(p, 3)


# ---- named buttons ----

def subtitles(p):
    p.box(4, 9, 44, 39, 6)
    p.line((11, 24), (19, 24))
    p.line((27, 24), (37, 24))
    p.line((11, 32), (27, 32))
    p.line((35, 32), (37, 32))


def guide(p):   # the programme grid
    p.box(5, 7, 43, 41, 5)
    p.line((5, 18), (43, 18))
    p.line((16, 18), (16, 41), w=.9)
    p.line((16, 29.5), (43, 29.5), w=.9)
    p.line((31, 29.5), (31, 41), w=.9)


def info(p):
    p.ring(24, 24, 19)
    p.disc(24, 15, 3.2)
    p.line((24, 23), (24, 34), w=1.25)


def settings(p):
    for a in range(0, 360, 45):
        c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
        p.line((24 + 12 * c, 24 + 12 * s), (24 + 19 * c, 24 + 19 * s), w=1.7)
    p.disc(24, 24, 15)
    p.disc(24, 24, 6.5, ink=0)


def moon(p, x=0, y=0, r=18):
    p.disc(24 + x, 24 + y, r)
    p.disc(24 + x + r * .55, 24 + y - r * .45, r * .82, ink=0)


def sleep(p):   # a moon and a z
    moon(p, -4, 4, 18)
    p.line((29, 7), (42, 7), (29, 20), (42, 20))


def night(p):   # a moon and stars
    moon(p, -3, 2, 19)
    for x, y, r in ((35, 12, 7), (41, 27, 4.5)):
        p.line((x - r, y), (x + r, y), w=.7)
        p.line((x, y - r), (x, y + r), w=.7)


def search(p):
    p.ring(20, 20, 13, w=1.15)
    p.line((30, 30), (41, 41), w=1.6)


def record(p):
    p.ring(24, 24, 19)
    p.disc(24, 24, 10.5)


def stop(p):
    p.block(10, 10, 38, 38, 4)


def next_(p):
    triangle(p, 9, w=20, h=28)
    p.block(34, 10, 40, 38, 2)


def previous(p):
    p.block(8, 10, 14, 38, 2)
    p.poly((39, 10), (19, 24), (39, 38), round_=1.1)


def eject(p):
    p.poly((24, 8), (41, 28), (7, 28), round_=1.1)
    p.block(5, 35, 43, 42, 2)


def dot(p):   # the edge around a coloured key's disc
    p.ring(24, 24, 20, w=.6)


def bluetooth(p):   # a small device and its radio waves; not the trademark
    p.box(6, 8, 24, 40, 5)
    p.disc(15, 33, 2.5)
    p.arc(24, 24, 9, -48, 48)
    p.arc(24, 24, 18, -48, 48)


def usb(p):   # a memory stick; not the trademark
    p.box(13, 19, 35, 44, 5)
    p.box(17, 5, 31, 19, 1)
    p.disc(21.5, 11, 2)
    p.disc(26.5, 11, 2)


def hdmi(p):   # the socket
    p.line((4, 14), (44, 14), (44, 25), (37, 34), (11, 34), (4, 25), closed=True)
    p.line((14, 22), (34, 22), w=1.2)


def picture(p):
    p.box(5, 8, 43, 40, 5)
    p.disc(16, 18, 4)
    p.line((10, 35), (20, 27), (25, 31), (33, 21), (39, 29))


def sound(p):   # a note
    p.disc(13, 37, 7)
    p.disc(33, 33, 7)
    p.line((18, 37), (18, 11), (38, 6), (38, 33))
    p.line((18, 18), (38, 13))


def eco(p):   # a leaf
    p.line(*([(10, 38), (8, 28), (11, 18), (20, 11), (30, 9), (41, 7), (41, 19), (38, 29), (31, 37), (20, 40)]),
           closed=True)
    p.line((6, 44), (13, 36), (30, 19))


def dry(p):   # a drop
    p.line(*([(24, 5)] + arc(24, 30, 13, -28, 208)), closed=True)
    p.arc(24, 30, 6.5, 95, 165, w=.8)


def lock(p):
    p.block(9, 21, 39, 43, 5)
    p.line(*([(15, 22)] + arc(24, 15, 9, 180, 360) + [(33, 22)]), w=1.15)
    p.disc(24, 30, 3.5, ink=0)
    p.line((24, 31), (24, 35), w=.8, ink=0)


def tag_(p):   # a label with its hole, for NFC tags; not the trademark
    p.line((6, 8), (24, 6), (43, 25), (25, 43), (7, 24), closed=True)
    p.ring(15.5, 16, 3.5, w=.9)


# ---- kinds of remote ----

def tv(p):
    p.box(4, 7, 44, 34, 5)
    p.line((15, 42), (33, 42))
    p.line((24, 34), (24, 42))


def soundbar(p):   # the long low speaker under a screen
    p.box(11, 7, 37, 23, 3, w=.8)
    p.box(3, 31, 45, 42, 5.5)
    for x in (11, 19.7, 28.3, 37):
        p.disc(x, 36.5, 2.2)


def fan(p):   # three swept blades
    def at(r, a):
        return (24 + r * math.cos(a), 24 + r * math.sin(a))
    edge = []
    for i in range(720):
        a = math.tau * i / 720
        reach = 0
        for r in [21 - .25 * j for j in range(60)]:
            if abs(math.cos(1.5 * (a - .55 * r / 21))) ** .7 * 21 >= r:
                reach = r
                break
        edge.append(at(max(reach, 6), a))
    p.poly(*edge, round_=.3)
    p.disc(24, 24, 8, ink=0)
    p.disc(24, 24, 4.5)


def other(p):
    for x in (6, 27):
        for y in (6, 27):
            p.box(x + 1, y + 1, x + 14, y + 14, 4)


# ---- the app's own ----

def pencil(p):
    p.line((8, 40), (11, 29), (32, 8), (40, 16), (19, 37), closed=True)
    p.line((27, 13), (35, 21))


def trash(p):
    p.line((7, 12), (41, 12))
    p.line((18, 12), (19, 6), (29, 6), (30, 12))
    p.line((11, 12), (13, 42), (35, 42), (37, 12))
    p.line((20, 20), (20, 34), w=.9)
    p.line((28, 20), (28, 34), w=.9)


def keyboard(p):
    p.box(3, 11, 45, 37, 5)
    for x in (11, 20, 29, 37):
        p.disc(x, 19, 2.3)
    for x in (11, 37):
        p.disc(x, 29, 2.3)
    p.line((18, 29), (30, 29))


def list_(p):
    for y in (11, 24, 37):
        p.disc(8, y, 3.5)
        p.line((18, y), (42, y))


def sd(p):
    p.line((17, 5), (39, 5), (39, 43), (9, 43), (9, 13), closed=True)
    for x in (20, 26, 32):
        p.line((x, 11), (x, 19), w=.9)


def palette(p):
    p.disc(24, 24, 20)
    p.disc(37, 34, 8.5, ink=0)
    for x, y in ((14, 18), (25, 13), (35, 19), (15, 31)):
        p.disc(x, y, 3.8, ink=0)


def check(p):
    p.line((8, 25), (19, 36), (40, 13), w=1.6)


# name: the sizes it is wanted in. 48 for one that stands alone, 40 above a word, 32 beside a rocker's sign.
BOTH, ALONE, WORD = (48, 40), (48,), (40,)
KIND = (96, 64)   # a remote's tile: one or two on Home, or more
ICONS = [
    (power, BOTH), (mute, BOTH), (home, BOTH), (play, WORD), (pause, BOTH), (play_pause, BOTH), (rewind, BOTH),
    (forward, BOTH), (up, ALONE), (down, ALONE), (left, ALONE), (right, ALONE), (back, BOTH),
    (minus_small, (32,)), (plus_big, ALONE), (minus_big, ALONE), (plus, BOTH),
    (volume, (32,)), (input_, WORD), (menu, WORD), (more, WORD), (swing, WORD), (timer, WORD), (flame, WORD),
    (snow, WORD), (sun, (32,)), (on, WORD), (off, WORD), (ok, WORD), (ch, (32,)), (bass, (32,)), (speed, (32,)),
    (speed1, WORD), (speed2, WORD), (speed3, WORD),
    (subtitles, WORD), (guide, WORD), (info, WORD), (settings, WORD), (sleep, WORD), (night, WORD), (search, WORD),
    (record, WORD), (stop, WORD), (next_, WORD), (previous, WORD), (eject, WORD), (dot, WORD), (bluetooth, WORD),
    (usb, WORD), (hdmi, WORD), (picture, WORD), (sound, WORD), (eco, WORD), (dry, WORD), (lock, WORD),
    (tv, KIND), (soundbar, KIND), (fan, KIND), (bulb, KIND), (other, KIND),
    (pencil, WORD), (trash, WORD), (keyboard, WORD), (list_, WORD), (sd, WORD), (palette, WORD),
    (chevron, (30,)), (check, (30,)), (tag_, (96, 40)),
]


def main():
    out = ["// SPDX-License-Identifier: GPL-3.0-or-later",
           "// Made by tools/make_icons.py; change the drawings there. Alpha masks, coloured when drawn.",
           "#pragma once", "", '#include "lvgl.h"', ""]
    for draw, sizes in ICONS:
        for size in sizes:
            pen = Pen(size)
            draw(pen)
            data = pen.mask().tobytes()
            name = f"{draw.__name__.rstrip('_')}_{size}"
            out.append(f"static const uint8_t {name}_px[] = {{")
            for i in range(0, len(data), 40):
                out.append(",".join(str(b) for b in data[i:i + 40]) + ",")
            out.append("};")
            out.append(f"static const lv_image_dsc_t {name} = {{.header = {{.magic = LV_IMAGE_HEADER_MAGIC, "
                       f".cf = LV_COLOR_FORMAT_A8, .w = {size}, .h = {size}, .stride = {size}}},\n"
                       f"    .data_size = sizeof {name}_px, .data = {name}_px}};")
    path = Path(__file__).resolve().parents[1] / "main/icon_masks.h"
    path.write_text("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
