#!/usr/bin/env python3
"""Verify native ARM or m68k CUIS input and mapped CDIS scanout in QEMU."""
import argparse
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import signal
import subprocess
import tempfile
import time

command = runpy.run_path(str(Path(__file__).with_name("test-cdis-scene.py")))["command"]


def wait(qemu, serial, condition):
    while True:
        log = serial.read_text(errors="replace") if serial.exists() else ""
        if qemu.poll() is not None or "CDIS native FAIL" in log or "panic:" in log:
            raise RuntimeError(log)
        result = condition(log)
        if result:
            return result
        time.sleep(0.05)


def pixels(qemu, screenshot, *points):
    command(qemu, "screendump", filename=str(screenshot), format="ppm")
    with screenshot.open("rb") as stream:
        assert stream.readline().strip() == b"P6"
        width, height = map(int, stream.readline().split())
        assert stream.readline().strip() == b"255"
        start = stream.tell()
        colours = []
        for x, y in points:
            assert 0 <= x < width and 0 <= y < height
            stream.seek(start + 3 * (y * width + x), os.SEEK_SET)
            colours.append(stream.read(3).hex())
        return tuple(colours)


def boot(arch, fastcall, typed_vectors, work):
    arm = arch == "ARM"
    machine = "virt,highmem=off" if arm else "virt"
    cpu = "cortex-a7" if arm else "m68040"
    kernel = "virt-arm.elf" if arm else "virt-m68k.elf"
    guest = work / "root"
    libraries = guest / "GEMSYS/LIB" / arch
    libraries.mkdir(parents=True)
    runtime = ("LIBCF.SO", "LIBCMPTF.SO", "LIBVDIF.SO", "LIBFT2F.SO") if fastcall else (
        "LIBC.SO", "LIBCMPT.SO", "LIBVDI.SO", "LIBFT2.SO")
    for name in ("LD.SO", *runtime):
        shutil.copy(Path("obj/ldso/runtime/GEMSYS/LIB") / arch / name, libraries)
    shutil.copy("obj/libvdi/SCENEF.TOS" if fastcall else "obj/libvdi/SCENEN.TOS", guest / "EMUCON.TOS")
    shutil.copy("obj/libvdi/MODTEF.TOS" if fastcall else "obj/libvdi/MODTEST.TOS", guest / "MODTEST.TOS")
    shutil.copy("obj/libvdi/vdicaps.so", libraries / "VDICAPS.SO")
    drivers = libraries / ("VDIF" if fastcall else "VDI")
    drivers.mkdir()
    shutil.copy("tests/libvdi/assign.sys", drivers / "ASSIGN.SYS")
    probe = "obj/libvdi/fast/probe.so" if fastcall else "obj/libvdi/probe.so"
    shutil.copy(probe, drivers / "PROBE.SO")
    shutil.copy(probe, drivers / "WRONG.SO")
    disk = work / "disk.img"
    subprocess.run(["sh", "tools/mkhdisk.sh", disk, "16777216", *sorted(guest.iterdir())],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    serial = work / "serial"
    qemu_args = ["qemu-system-" + ("arm" if arm else "m68k"), "-M", machine, "-cpu", cpu,
                 "-kernel", kernel, "-m", "128", "-nic", "none", "-display", "none", "-monitor", "none",
                 "-serial", f"file:{serial}", "-qmp", "stdio", "-global", "virtio-mmio.force-legacy=false",
                 "-drive", f"if=none,id=disk,format=raw,file={disk}", "-device", "virtio-blk-device,drive=disk",
                 "-device", "virtio-gpu-device", "-device", "virtio-mouse-device",
                 "-device", "virtio-keyboard-device"]
    if os.environ.get("QEMU_DATA_DIR"):
        qemu_args += ["-L", os.environ["QEMU_DATA_DIR"]]
    with subprocess.Popen(qemu_args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as qemu:
        try:
            assert "QMP" in json.loads(qemu.stdout.readline())
            command(qemu, "qmp_capabilities")
            match = wait(qemu, serial, lambda log: re.search(r"CDIS native scene ready (\d+) (\d+)", log))
            x, y = map(int, match.groups())
            screenshot = work / "scanout.ppm"
            command(qemu, "input-send-event", events=[{"type": "rel", "data": {"axis": "x", "value": 6}}])
            wait(qemu, serial, lambda log: "CDIS native motion ready" in log)
            wait(qemu, serial, lambda log:
                 pixels(qemu, screenshot, (x, y), (x + 24, y + 24)) == ("ff0000", "ff0000"))
            command(qemu, "input-send-event", events=[{"type": "btn", "data": {"button": "left", "down": True}}])
            pointer = wait(qemu, serial, lambda log:
                           re.search(r"CDIS native pointer and direct write ready (\d+) (\d+)", log))
            cursor = tuple(map(int, pointer.groups()))
            start = time.monotonic()
            wait(qemu, serial, lambda log:
                 pixels(qemu, screenshot, (x, y), cursor) == ("2080e0", "000000"))
            print(f"{arch} direct write to QMP sample: {round((time.monotonic() - start) * 1000)} ms")
            command(qemu, "input-send-event", events=[{"type": "btn", "data": {"button": "wheel-up", "down": True}},
                                                       {"type": "btn", "data": {"button": "wheel-up", "down": False}}])
            command(qemu, "input-send-event", events=[{"type": "btn", "data": {"button": "left", "down": False}}])
            wait(qemu, serial, lambda log: "CDIS native keyboard pointer check ready" in log)

            def keyboard_edges(keys, down):
                command(qemu, "input-send-event", events=[
                    {"type": "key", "data": {"key": {"type": "qcode", "data": key}, "down": down}}
                    for key in keys
                ])

            keyboard_edges(("alt", "right"), True)
            time.sleep(0.45)  # Cross the former mouse-repeat deadline.
            keyboard_edges(("insert", "home", "up", "kp_8"), True)
            time.sleep(0.1)
            keyboard_edges(("up", "kp_8", "home", "insert", "right", "alt"), False)
            wait(qemu, serial, lambda log: "CDIS native keyboard preserved pointer: PASS" in log)
            print("CDIS keyboard input and independent pointer state: PASS")
            wait(qemu, serial, lambda log: "CDIS native VDI string input ready" in log)
            command(qemu, "send-key", keys=[{"type": "qcode", "data": "a"}])
            for role, colour in (("normal", "ff0000"), ("fault", "00ff00")):
                wait(qemu, serial, lambda log:
                     pixels(qemu, screenshot, (0, 0), (x, y)) == (colour, colour))
                command(qemu, "send-key", keys=[{"type": "qcode", "data": "v"}])
                wait(qemu, serial, lambda log: f"CDIS native console-{role} restored" in log
                     and pixels(qemu, screenshot, (x, y)) == ("2080e0",))
                command(qemu, "input-send-event", events=[{"type": "rel", "data": {"axis": "x", "value": 6}}])
            print("CDIS fullscreen console takeover and restore after exit and fault: PASS")
            wait(qemu, serial, lambda log: "CDIS native scene, routed input and mapping lifetime: PASS" in log
                 and pixels(qemu, screenshot, (x, y)) != ("2080e0",))
            log = serial.read_text(errors="replace")
            if "libvdi configured module: PASS" not in log:
                raise RuntimeError(log)
            print("libvdi configured module: PASS")
            for marker in ("CDIS native callback watchdog and child cleanup: PASS",
                           "CDIS native typed timer and pointer vectors: PASS"):
                if marker in log:
                    print(marker)
                elif typed_vectors:
                    raise RuntimeError(log)
        except TimeoutError as error:
            raise TimeoutError(serial.read_text(errors="replace")) from error
        finally:
            qemu.terminate()
            qemu.wait()
    print(f"{arch}{' fastcall' if fastcall else ''} native CUIS input and VDI/CDIS scanout: PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch", choices=("ARM", "M68K"))
    parser.add_argument("--fastcall", action="store_true", help="use fastcall m68k userspace libraries")
    parser.add_argument("--typed-vectors", action="store_true", help="require typed callback results")
    args = parser.parse_args()
    if args.fastcall and args.arch != "M68K":
        parser.error("--fastcall requires M68K")

    def timeout(signum, frame):
        raise TimeoutError("Timed out waiting for native CDIS scanout")

    signal.signal(signal.SIGALRM, timeout)
    signal.alarm(60)
    with tempfile.TemporaryDirectory(prefix="cdis-native-") as temp:
        boot(args.arch, args.fastcall, args.typed_vectors, Path(temp))
