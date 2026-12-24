# SPDX-License-Identifier: GPL-3.0-or-later
"""Renders Remote Dot's icons to alpha masks in main/icon_masks.h.

The drawings are Phosphor's (MIT, tools/phosphor/LICENSE).
Run from the app's folder:

    env -i HOME=$HOME PATH=/usr/bin:/bin /usr/bin/python3 tools/make_icons.py

It needs Pillow and Inkscape, and no network. The same files and versions give the same header. Building
the app needs neither.
"""
import subprocess
import tempfile
from pathlib import Path

from PIL import Image

TOOLS = Path(__file__).resolve().parent

# name: (file, sizes, scale, extra stroke). The scale evens out how heavy the drawings look at one box size;
# the stroke, in the drawing's 256 units, thickens one.
KEY = (48,)       # alone on a key
KIND = (96, 64)   # a remote's tile: one or two on Home, or more


def fill(name, sizes=KEY, scale=1.08):
    return (f"phosphor/{name}-fill.svg", sizes, scale, 0)


def bold(name, sizes=KEY, scale=1.08, stroke=0):
    return (f"phosphor/{name}-bold.svg", sizes, scale, stroke)


ICONS = {
    # alone on a key
    "power": bold("power", scale=1.05),
    "mute": fill("speaker-x", scale=1.05),
    "home": fill("house", scale=1.02),
    "play": fill("play", scale=.98),
    "pause": fill("pause", scale=.95),
    "play_pause": fill("play-pause", scale=1.02),
    "rewind": fill("rewind", scale=.94),
    "forward": fill("fast-forward", scale=.94),
    "up": bold("caret-up", (48, 32)),
    "down": bold("caret-down", (48, 32)),
    "left": bold("caret-left", (48, 32)),
    "right": bold("caret-right", (48, 32)),
    "timer": fill("timer", scale=1.05),
    "more": bold("dots-three", scale=1.15),
    # named buttons with a well-known name
    "subtitles": fill("subtitles"),
    "info": fill("info", scale=1.05),
    "settings": fill("gear-six"),
    "search": bold("magnifying-glass"),
    "record": fill("record", scale=1.05),
    "stop": fill("stop", scale=.95),
    "next": fill("skip-forward", scale=1.0),
    "previous": fill("skip-back", scale=1.0),
    "eject": fill("eject", scale=1.0),
    "plus": bold("plus"),
    # a rocker: its signs, and the small one between them
    "plus_sign": bold("plus", (44,), 1.147, 23),
    "minus_sign": bold("minus", (44,), 1.147, 23),
    "speaker": fill("speaker-high", (40,), 1.05),
    "fan_sign": fill("fan", (40,), 1.0),
    "sun": fill("sun", (40,), 1.05),
    # remotes
    "tv": bold("monitor", KIND, 1.08),
    "soundbar": fill("speaker-hifi", KIND, 1.0),
    "fan": fill("fan", KIND, 1.05),
    "bulb": fill("lightbulb", KIND, 1.08),
    "other": fill("squares-four", KIND, 1.0),
    # the app's own
    "tag": fill("tag", (96,), 1.0),           # beside "Hold a tag to the upper back"
    "palette": fill("palette", (40,)),
    "backspace": fill("backspace", (40,)),
    "chevron": bold("caret-left", (30,), 1.2),
    "check": bold("check", (30,), 1.2),
}


def render(source, size, scale, stroke, folder):
    """The alpha of the drawing, scaled about its middle, in a square of `size` pixels."""
    svg = (TOOLS / source).read_text()
    box = 256 / scale
    paint = f'fill="#fff" stroke="#fff" stroke-width="{stroke}" stroke-linejoin="round"' if stroke else 'fill="#fff"'
    svg = svg.replace('viewBox="0 0 256 256"', f'viewBox="{128 - box / 2} {128 - box / 2} {box} {box}"', 1)
    svg = svg.replace('fill="currentColor"', paint, 1)
    drawing, png = folder / "icon.svg", folder / "icon.png"
    drawing.write_text(svg)
    subprocess.run(["inkscape", str(drawing), "--export-type=png", f"--export-filename={png}",
                    f"--export-width={size}", f"--export-height={size}"], check=True, capture_output=True)
    with Image.open(png) as image:
        return image.convert("RGBA").getchannel("A").tobytes()


def main():
    out = ["// SPDX-License-Identifier: GPL-3.0-or-later AND MIT",
           "// Made by tools/make_icons.py from the files named beside each mask; change those, or the script.",
           "// The Phosphor drawings are MIT: tools/phosphor/LICENSE. Alpha masks, coloured when drawn.",
           "#pragma once", "", '#include "lvgl.h"', ""]
    with tempfile.TemporaryDirectory() as folder:
        for icon, (source, sizes, scale, stroke) in ICONS.items():
            for size in sizes:
                data = render(source, size, scale, stroke, Path(folder))
                name = f"{icon}_{size}"
                out.append(f"// source: {source}")
                out.append(f"static const uint8_t {name}_px[] = {{")
                for i in range(0, len(data), 40):
                    out.append(",".join(str(b) for b in data[i:i + 40]) + ",")
                out.append("};")
                out.append(f"static const lv_image_dsc_t {name} = {{.header = {{.magic = LV_IMAGE_HEADER_MAGIC, "
                           f".cf = LV_COLOR_FORMAT_A8, .w = {size}, .h = {size}, .stride = {size}}},\n"
                           f"    .data_size = sizeof {name}_px, .data = {name}_px}};")
    (TOOLS.parent / "main/icon_masks.h").write_text("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
