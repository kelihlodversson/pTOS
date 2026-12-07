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


def pixel(qemu, screenshot, x, y):
    command(qemu, "screendump", filename=str(screenshot), format="ppm")
    with screenshot.open("rb") as stream:
        assert stream.readline().strip() == b"P6"
        width, height = map(int, stream.readline().split())
        assert x < width and y < height and stream.readline().strip() == b"255"
        stream.seek(3 * (y * width + x), os.SEEK_CUR)
        return stream.read(3).hex()


def boot(arch, work):
    arm = arch == "ARM"
    machine = "virt,highmem=off" if arm else "virt"
    cpu = "cortex-a7" if arm else "m68040"
    kernel = "virt-arm.elf" if arm else "virt-m68k.elf"
    guest = work / "root"
    libraries = guest / "GEMSYS/LIB" / arch
    libraries.mkdir(parents=True)
    for name in ("LD.SO", "LIBC.SO", "LIBCMPT.SO", "LIBVDI.SO", "LIBFT2.SO"):
        shutil.copy(Path("obj/ldso/runtime/GEMSYS/LIB") / arch / name, libraries)
    shutil.copy("obj/libvdi/SCENEN.TOS", guest / "EMUCON.TOS")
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
            wait(qemu, serial, lambda log: pixel(qemu, screenshot, x, y) == "ff0000")
            command(qemu, "input-send-event", events=[{"type": "rel", "data": {"axis": "x", "value": 6}},
                                                       {"type": "btn", "data": {"button": "left", "down": True}}])
            wait(qemu, serial, lambda log: "CDIS native pointer and direct write ready" in log and
                 pixel(qemu, screenshot, x, y) == "2080e0")
            command(qemu, "input-send-event", events=[{"type": "btn", "data": {"button": "left", "down": False}}])
            command(qemu, "send-key", keys=[{"type": "qcode", "data": "a"}])
            wait(qemu, serial, lambda log: "CDIS native scene, routed input and mapping lifetime: PASS" in log
                 and pixel(qemu, screenshot, x, y) != "2080e0")
        except TimeoutError as error:
            raise TimeoutError(serial.read_text(errors="replace")) from error
        finally:
            qemu.terminate()
            qemu.wait()
    print(f"{arch} native CUIS input and VDI/CDIS scanout: PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch", choices=("ARM", "M68K"))
    args = parser.parse_args()

    def timeout(signum, frame):
        raise TimeoutError("Timed out waiting for native CDIS scanout")

    signal.signal(signal.SIGALRM, timeout)
    signal.alarm(60)
    with tempfile.TemporaryDirectory(prefix="cdis-native-") as temp:
        boot(args.arch, Path(temp))
