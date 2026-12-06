#!/usr/bin/env python3
"""Drive opt-in GEM forms and popups through QEMU keyboard/mouse devices."""
import json
from pathlib import Path
import re
import socket
import sys
import tempfile
import time

endpoint, serial, output = sys.argv[1:4]
deadline = time.monotonic() + float(sys.argv[4])
connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
while True:
    try:
        connection.connect(endpoint)
        break
    except (FileNotFoundError, ConnectionRefusedError):
        if time.monotonic() >= deadline:
            raise SystemExit("QMP socket did not become available")
        time.sleep(0.03)
connection.settimeout(5)
stream = connection.makefile("rwb")
json.loads(stream.readline())


def command(name, arguments=None):
    stream.write((json.dumps({"execute": name, "arguments": arguments or {}}) + "\n").encode())
    stream.flush()
    while True:
        message = json.loads(stream.readline())
        if "error" in message:
            raise RuntimeError(message["error"])
        if "return" in message:
            return message["return"]


def marker(text):
    while True:
        if Path(serial).exists() and text.encode() in Path(serial).read_bytes():
            return
        if time.monotonic() >= deadline:
            raise SystemExit("Missing modal test marker: " + text)
        time.sleep(0.03)


def key(name):
    command("send-key", {"keys": [{"type": "qcode", "data": name}], "hold-time": 40})
    time.sleep(0.12)


def mouse_event(events):
    command("input-send-event", {"events": events})


def control_step(dx, dy):
    x, y = max(-127, min(127, dx)), max(-127, min(127, dy))
    mouse_event([{"type": "rel", "data": {"axis": "x", "value": x}},
                 {"type": "rel", "data": {"axis": "y", "value": y}}])
    return x, y


def control_move(dx, dy):
    while dx or dy:
        x, y = control_step(dx, dy)
        dx, dy = dx-x, dy-y
        time.sleep(0.03)


def graphics_pointer(offset):
    pattern = re.compile(rb"x32 GEM graphics pointer: (\d+) (\d+)\r?\n")
    while time.monotonic() < deadline:
        match = pattern.search(Path(serial).read_bytes(), offset)
        if match:
            return int(match[1]), int(match[2]), match.end()
        time.sleep(0.03)
    raise SystemExit("Missing guest PS/2 pointer position")


def button(down):
    mouse_event([{"type": "btn", "data": {"down": down, "button": "left"}}])
    time.sleep(0.15)


command("qmp_capabilities")
marker("x32 GEM graphics: READY")
# QMP acknowledges injection before GEM observes the relative PS/2 motion.
# Send one bounded step at a time and use the guest's sampled position.
x, y, offset = graphics_pointer(0)
while (x, y) != (300, 250):
    control_step(300-x, 250-y)
    x, y, offset = graphics_pointer(offset)
marker("x32 GEM graphics setup/cursors: PASS")
for stage in range(4):
    marker("x32 GEM graphics tracking %d: READY" % stage)
    for _ in range(16):
        control_move(-127, -127)
    control_move(50 if stage < 2 else 70, 50 if stage < 2 else 60)
    button(True)
    time.sleep(0.1)
    control_move(50 if stage == 0 else 130 if stage == 1 else 80 if stage == 2 else 0,
                 40 if stage == 0 else 80 if stage == 1 else 0 if stage == 2 else 40)
    time.sleep(0.1)
    button(False)
marker("x32 GEM graphics tracking: PASS")

marker("x32 GEM idle click: READY")
# Supply only the first press. The pending multi-click must schedule its
# own rescan and complete before the guest receives a release or any motion.
time.sleep(0.10)
button(True)
marker("x32 GEM idle click: PASS")
button(False)

for stage in range(7):
    marker("x32 GEM frame control %d: READY" % stage)
    for _ in range(16):
        control_move(-127, -127)
    control_move(210 if stage == 1 or stage >= 5 else 80 if stage >= 3 else 30,
                 160 if stage >= 5 else 40)
    button(True)
    if stage == 0:
        control_move(50, 50)  # Close: release outside cancels.
    elif stage == 1:
        control_move(-130, 50)
        time.sleep(0.1)
        control_move(130, -50)  # Full: leaving and returning reselects.
    elif stage == 3:
        marker("x32 GEM mover poll: PASS")  # Polls must finish while held.
        control_move(60, 40)  # Move: propose a new position, preserving size.
    elif stage == 4:
        control_move(60, 40)  # Poll-only clients must also receive WM_MOVED.
    elif stage >= 5:
        if stage == 5:
            marker("x32 GEM sizer poll: PASS")
        control_move(50, 40)  # Rubber size: pointer - origin + 1.
    button(False)
    if stage == 0:
        key("ret")  # Barrier after the cancelled gesture.
marker("x32 GEM frame controls: PASS")
for stage, (x, y) in enumerate(((210, 60), (210, 155), (30, 180), (190, 180))):
    marker("x32 GEM arrow %d: READY" % stage)
    for _ in range(16):
        control_move(-127, -127)
    control_move(x, y)
    button(True)
    marker("x32 GEM arrow %d: HELD" % stage)
    control_move(300-x, 240-y)
    marker("x32 GEM arrow %d: OUTSIDE" % stage)
    button(False)
marker("x32 GEM scroll arrows: PASS")
slider_points = ((40, 177), (180, 177), (207, 70), (207, 150),
                 (106, 177), (207, 108), (106, 177), (207, 108))
for stage, (x, y) in enumerate(slider_points):
    marker("x32 GEM slider %d: READY" % stage)
    for _ in range(16):
        control_move(-127, -127)
    control_move(x, y)
    button(True)
    if stage < 4:
        marker("x32 GEM slider %d: HELD" % stage)
        control_move(300-x, 240-y)
        marker("x32 GEM slider %d: OUTSIDE" % stage)
    else:
        if stage >= 6:
            marker("x32 GEM slider %d: HELD" % stage)
        if stage == 4:
            control_move(154, 0)
        elif stage == 5:
            control_move(0, -68)
        elif stage == 6:
            control_move(-100, 0)
        else:
            control_move(0, 142)
    button(False)
marker("x32 GEM sliders: PASS")
marker("x32 GEM form input: READY")
time.sleep(0.2)
for name in ("a", "2", "ret"):
    key(name)
marker("x32 GEM alert input: READY")
time.sleep(0.2)
if output:
    destination = Path(output).resolve()
    destination.parent.mkdir(parents=True, exist_ok=True)
    command("screendump", {"filename": str(destination), "format": "png"})
key("ret")
marker("x32 GEM modal forms: PASS")
for stage in range(3):
    marker("x32 GEM file selector %d: READY" % stage)
    time.sleep(0.3)
    if stage == 1:
        if output:
            command("screendump", {"filename": str(Path(output).resolve().with_name(Path(output).stem + "-selector.png")), "format": "png"})
        # The shared native 3D selector is centred on the default 1280x800 GOP mode.
        for _ in range(16):
            control_move(-127, -127)
        control_move(648, 560)
        button(True)
        button(False)
    else:
        key("ret")
marker("x32 GEM file selectors: PASS")

def move(dx, dy):
    mouse_event([{"type": "rel", "data": {"axis": "x", "value": dx}},
                 {"type": "rel", "data": {"axis": "y", "value": dy}}])


for stage, (x, y) in enumerate(((35, 55), (5, 5), (35, 35), (35, 55))):
    marker("x32 GEM popup %d: READY" % stage)
    time.sleep(0.2)
    # The PC has a relative PS/2 mouse. Clamp against the upper-left edge
    # with bounded packets before moving to the requested screen pixel.
    for _ in range(16):
        move(-127, -127)
        time.sleep(0.02)
    move(x, y)
    time.sleep(0.2)
    mouse_event([{"type": "btn", "data": {"down": True, "button": "left"}}])
    time.sleep(0.1)
    mouse_event([{"type": "btn", "data": {"down": False, "button": "left"}}])
marker("x32 GEM popup menus: PASS")
marker("x32 GEM menu bar: READY")
time.sleep(0.3)
# Home outside the titles so homing itself cannot start menu tracking.
for _ in range(16):
    move(-127, 0)
    time.sleep(0.02)
move(127, 0)
move(73, 0)
for _ in range(16):
    move(0, -127)
    time.sleep(0.02)
# Queue an application click at the future dropdown item before tracking.
move(-120, 33)
mouse_event([{"type": "btn", "data": {"down": True, "button": "left"}}])
time.sleep(0.1)
mouse_event([{"type": "btn", "data": {"down": False, "button": "left"}}])
time.sleep(0.1)
move(-50, -25)
time.sleep(0.25)
move(50, 0)
time.sleep(0.25)
move(0, 25)
time.sleep(0.2)
mouse_event([{"type": "btn", "data": {"down": True, "button": "left"}}])
time.sleep(0.1)
mouse_event([{"type": "btn", "data": {"down": False, "button": "left"}}])
marker("x32 GEM menu bar: PASS")
with tempfile.TemporaryDirectory() as capture_dir:
    sample = Path(capture_dir) / "menu.ppm"
    for stage, colour in enumerate(((0, 255, 0), (255, 0, 0)) * 2):
        marker("x32 GEM menu handoff %d: READY" % stage)
        while time.monotonic() < deadline:
            command("screendump", {"filename": str(sample)})
            magic, width, height, maximum, pixels = sample.read_bytes().split(None, 4)
            assert magic == b"P6" and int(maximum) == 255 and int(height) > 5
            offset = 3 * (5 * int(width) + 130)
            if tuple(pixels[offset:offset+3]) == colour:
                break
            time.sleep(0.06)
        else:
            raise SystemExit("Composed menu did not show the expected colour at handoff %d" % stage)
        if stage == 0:
            control_move(800, 0)
            control_move(0, -1600)
            control_move(0, 160)
        else:
            control_move(0, 1)
marker("x32 GEM menu handoff: PASS")
stream.close()
connection.close()
print("Real keyboard/mouse GEM form and popup tests passed.")
