# SPDX-License-Identifier: GPL-3.0-or-later
"""Only the glass and physical buttons live here. LVGL renders the actual app."""
from ctypes import CDLL, byref, c_int, c_void_p, string_at
from pathlib import Path
import sys
import time

device = CDLL(str(Path(__file__).resolve().parents[1] / "build-sim/device.so"))
device.tick.restype = c_void_p
device.touch.restype = device.device_start.restype = None
device.device_size.restype = device.listen_key.restype = device.next_skin.restype = None
device.tag_key.restype = device.key.restype = device.short_times.restype = device.pick_up.restype = None
width, height = c_int(), c_int()
device.device_size(byref(width), byref(height))
W, H = width.value, height.value
device.device_start()
# The Key values of remote.h.
keys = {"Up": 0, "Down": 1, "Left": 2, "Right": 3, "Return": 4, "space": 4, "BackSpace": 5}


def image(ms):
    data = device.tick(ms)
    if data:
        return f"P6\n{W} {H}\n255\n".encode() + string_at(data, W * H * 3)


if "--smoke" in sys.argv:
    assert image(40)
    for _ in range(5):
        image(40)
    device.touch(W // 2, H // 2, 1)
    device.touch(W // 2, H // 2, 0)
    for name in keys:
        device.key(keys[name], True)
        device.key(keys[name], False)
    for number in (1, 2, 3):
        device.listen_key(number)
    device.next_skin()
    device.tag_key(True)
    device.tag_key(False)
    image(40)
    device.short_times()
    for _ in range(200):
        image(40)
    device.pick_up()
    image(40)
    print("Desktop renderer, touch and keyboard simulation passed")
    sys.exit()

import tkinter as tk

try:
    root = tk.Tk()
except tk.TclError as exc:
    sys.exit(f"Cannot open the simulator window ({exc}). Run from a desktop terminal or use --smoke.")
root.title("Remote Dot   /   Simulator")
root.resizable(False, False)
root.configure(bg="black")
screen = tk.Label(root, bg="black", borderwidth=0, highlightthickness=0)
screen.grid(row=0, column=0, padx=(18, 8), pady=16)
screen.bind("<ButtonPress-1>", lambda e: device.touch(e.x, e.y, 1))
screen.bind("<B1-Motion>", lambda e: device.touch(e.x, e.y, 1))
screen.bind("<ButtonRelease-1>", lambda e: device.touch(e.x, e.y, 0))

releases = {}


def press(name):
    # X11 repeats a held key as release and press pairs; drop both.
    if name in releases:
        root.after_cancel(releases.pop(name))
    elif name not in held:
        held.add(name)
        device.key(keys[name], True)


def release(name):
    def done():
        releases.pop(name, None)
        held.discard(name)
        device.key(keys[name], False)

    releases[name] = root.after(30, done)


held = set()


def key_down(event):
    if event.keysym in keys:
        press(event.keysym)
    elif event.keysym in ("1", "2", "3"):
        device.listen_key(int(event.keysym))
    elif event.keysym in ("s", "S"):
        device.next_skin()
    elif event.keysym in ("t", "T", "y", "Y"):
        device.tag_key(event.keysym in ("t", "T"))
    elif event.keysym in ("d", "D"):
        device.short_times()
    elif event.keysym in ("m", "M"):
        device.pick_up()


root.bind("<KeyPress>", key_down)
root.bind("<KeyRelease>", lambda e: release(e.keysym) if e.keysym in keys else None)
root.bind("<Escape>", lambda e: root.destroy())
# Held sideways, every physical control is to the right of the screen.
controls = tk.Canvas(root, width=200, height=H, bg="black", highlightthickness=0)
controls.grid(row=0, column=1, padx=(0, 18))


def button(x, y, label, key, color="#242b32", radius=23):
    controls.create_oval(x-radius, y-radius, x+radius, y+radius, fill=color, outline="", tags=key)
    controls.create_text(x, y, text=label, font=("sans", 16, "bold"), fill="white", tags=key)
    controls.tag_bind(key, "<ButtonPress-1>", lambda event: press(key))
    controls.tag_bind(key, "<ButtonRelease-1>", lambda event: release(key))


button(58, 90, "A", "Return", "#1466d7", 30)
button(142, 90, "B", "BackSpace", "#bc3933", 30)
button(100, 190, "↑", "Up")
button(100, 280, "↓", "Down")
button(55, 235, "←", "Left")
button(145, 235, "→", "Right")
tk.Label(root, text="Arrows, Space (blue) and Backspace (red). 1, 2, 3 are remote presses while listening. S changes skin, T and Y touch a known and a new tag.\nD speeds up screen saving, M picks the Dot up.",
         bg="black", fg="#adb9c2", font=("sans", 10)).grid(row=1, column=0, columnspan=2, pady=(0, 16))
last = time.monotonic()


def update():
    global last
    now = time.monotonic()
    data = image(max(1, int(1000 * (now-last))))
    last = now
    if data:
        screen.photo = tk.PhotoImage(data=data, format="PPM")
        screen.configure(image=screen.photo)
    root.after(16, update)


update()
root.mainloop()
