#!/usr/bin/env python3
"""Check physical x32 scanout while a native client sleeps, then computes."""
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import tempfile
import time


def command(qemu, operation, **arguments):
    qemu.stdin.write(json.dumps(dict(execute=operation, arguments=arguments)) + "\n")
    qemu.stdin.flush()
    for line in qemu.stdout:
        message = json.loads(line)
        if "error" in message:
            raise RuntimeError(message["error"])
        if "return" in message:
            return
    raise RuntimeError("QEMU closed the monitor")


def sample(qemu, path):
    command(qemu, "screendump", filename=str(path), format="ppm")
    with path.open("rb") as f:
        assert f.readline().strip() == b"P6"
        width, height = map(int, f.readline().split())
        assert width >= 100 and height >= 80 and f.readline().strip() == b"255"
        rgb = f.read()
    return tuple(rgb[3 * (y * width + x):3 * (y * width + x + 1)].hex()
                 for x, y in ((4, 4), (12, 12), (13, 13), (47, 36), (37, 29)))


def acknowledge(qemu):
    command(qemu, "input-send-event", events=[{"type": "rel", "data": {"axis": "x", "value": 4}}])


def run(work):
    boot = work / "EFI/BOOT"
    boot.mkdir(parents=True)
    shutil.copy("pc-x86_64.efi", boot / "BOOTX64.EFI")
    libraries = work / "GEMSYS/LIB/X32"
    libraries.mkdir(parents=True)
    for name in ("LD.SO", "LIBC.SO", "LIBCMPT.SO", "LIBVDI.SO", "LIBFT2.SO", "LIBAES.SO"):
        shutil.copy(Path("obj/ldso/runtime/GEMSYS/LIB/X32") / name, libraries)
    shutil.copy("obj/libvdi/vdicaps.so", libraries / "VDICAPS.SO")
    drivers = libraries / "VDI"
    drivers.mkdir()
    shutil.copy("tests/libvdi/assign.sys", drivers / "ASSIGN.SYS")
    shutil.copy("obj/libvdi/probe.so", drivers / "PROBE.SO")
    shutil.copy("obj/libvdi/probe.so", drivers / "WRONG.SO")
    module_test = work / "MODTEST.TOS"
    shutil.copy("obj/libvdi/MODTEST.TOS", module_test)
    app = work / "EMUDESK.PRG"
    shutil.copy("obj/libvdi/SCENE.TOS", app)
    disk = work / "disk.img"
    subprocess.run(["sh", "tools/mkhdisk.sh", disk, "16777216", work/"EFI", work/"GEMSYS", app, module_test],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    firmware = Path(os.environ.get("OVMF_DIR", "/usr/share/OVMF"))
    shutil.copy(firmware / "OVMF_VARS_4M.fd", work / "vars.fd")
    serial = work / "serial"
    # PROBE.SO has a 192 MiB virtual span and must load without faulting in its gaps.
    args = ["qemu-system-x86_64", "-machine", "pc", "-cpu", "qemu64,+pdpe1gb", "-m", "160",
            "-display", "none", "-nic", "none", "-monitor", "none", "-qmp", "stdio",
            "-serial", f"file:{serial}", "-drive", f"format=raw,file={disk}",
            "-drive", f"if=pflash,readonly=on,format=raw,file={firmware}/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={work}/vars.fd"]
    if os.environ.get("QEMU_DATA_DIR"):
        args += ["-L", os.environ["QEMU_DATA_DIR"]]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as qemu:
        try:
            assert "QMP" in json.loads(qemu.stdout.readline())
            command(qemu, "qmp_capabilities")
            while not serial.exists() or b"CDIS standalone window ready" not in serial.read_bytes():
                if qemu.poll() is not None or (serial.exists() and b"scene setup failed" in serial.read_bytes()):
                    raise RuntimeError(serial.read_text(errors="replace") if serial.exists() else "QEMU exited")
                time.sleep(0.05)
            for marker, expected in ((b"CDIS standalone window ready", ("c58137", "905610")),
                                     (b"CDIS standalone write ready", ("c58137", "16307a"))):
                while marker not in serial.read_bytes() or sample(qemu, work / "scanout.ppm")[:2] != expected:
                    if b"scene setup failed" in serial.read_bytes() or qemu.poll() is not None:
                        raise RuntimeError(serial.read_text(errors="replace"))
                    time.sleep(0.05)
                acknowledge(qemu)
            while sample(qemu, work / "scanout.ppm")[1] == "16307a":
                if b"scene setup failed" in serial.read_bytes() or qemu.poll() is not None:
                    raise RuntimeError(serial.read_text(errors="replace"))
                time.sleep(0.05)
            for pressed in (True, False):
                marker = b"CDIS pointer callback ready" if pressed else b"CDIS pointer callback down"
                while marker not in serial.read_bytes():
                    if b"scene setup failed" in serial.read_bytes() or qemu.poll() is not None:
                        raise RuntimeError(serial.read_text(errors="replace"))
                    time.sleep(0.05)
                events = []
                if pressed:
                    events.extend({"type": "rel", "data": {"axis": axis, "value": 4}}
                                  for axis in ("x", "y"))
                events.append({"type": "btn", "data": {"button": "left", "down": pressed}})
                command(qemu, "input-send-event", events=events)
            while b"CDIS wheel callback ready" not in serial.read_bytes():
                if b"scene setup failed" in serial.read_bytes() or qemu.poll() is not None:
                    raise RuntimeError(serial.read_text(errors="replace"))
                time.sleep(0.05)
            for button in ("wheel-up", "wheel-down"):
                command(qemu, "input-send-event", events=[{"type": "btn", "data": {
                    "button": button, "down": down}} for down in (True, False)])
                time.sleep(0.15)
            while b"CDIS VDI string input ready" not in serial.read_bytes():
                if b"scene setup failed" in serial.read_bytes() or qemu.poll() is not None:
                    raise RuntimeError(serial.read_text(errors="replace"))
                time.sleep(0.05)
            for key in ("a", "ret"):
                command(qemu, "send-key", keys=[{"type": "qcode", "data": key}])
                time.sleep(0.25)
            while True:
                log = serial.read_bytes()
                if b"scene setup failed" in log or qemu.poll() is not None:
                    raise RuntimeError(log.decode(errors="replace"))
                if b"CDIS independent GEM windows ready" in log:
                    if sample(qemu, work / "scanout.ppm")[1:] == ("ff0000", "ff0000", "0000ff", "0000ff"):
                        break
                time.sleep(0.05)
            desktop = ("123456", "b07030", "b07030", "2080e0", "2080e0")
            overlay = (desktop[0], "60e080", "4f8fcf", *desktop[3:])
            direct_write_start = None
            observed = None
            for marker, expected in (
                (b"CDIS masked background covered", ("203860", "203860")),
                (b"CDIS masked background revealed", ("ff0000", "60e080")),
                (b"CDIS mapped scene ready", overlay),
                (b"CDIS overlays retired", desktop),
                (b"", ("ff0000",) * 5),
                (b"CDIS normal console restored", desktop),
                (b"", ("00ff00",) * 5),
                (b"CDIS direct write imminent", desktop[:-1] + ("e01090",)),
            ):
                try:
                    while True:
                        log = serial.read_bytes()
                        if b"scene setup failed" in log or qemu.poll() is not None:
                            raise RuntimeError(f"Expected {marker!r} with {expected}, saw {observed}\n"
                                               + log.decode(errors="replace"))
                        if direct_write_start is None and b"CDIS direct write imminent" in log:
                            direct_write_start = time.monotonic()
                        observed = sample(qemu, work / "scanout.ppm")
                        if marker in log and observed[:len(expected)] == expected:
                            if not marker:
                                command(qemu, "send-key", keys=[{"type": "qcode", "data": "v"}])
                            elif marker != b"CDIS direct write imminent":
                                acknowledge(qemu)
                            break
                        time.sleep(0.05)
                except TimeoutError as error:
                    raise TimeoutError(f"Expected {marker!r} with {expected}, saw {observed}\n"
                                       + serial.read_text(errors="replace")) from error
            direct_write_elapsed = time.monotonic() - direct_write_start if direct_write_start is not None else None
        finally:
            qemu.terminate()
            qemu.wait()
    assert b"AES CDIS nested window redraws: PASS" in serial.read_bytes()
    assert b"CDIS routed pointer callbacks: PASS" in serial.read_bytes()
    assert b"CDIS VDI workstation input: PASS" in serial.read_bytes()
    assert b"CDIS independent GEM windows: PASS" in serial.read_bytes()
    if direct_write_elapsed is not None:
        print(f"CDIS direct write to QMP sample: {1000 * direct_write_elapsed:.0f} ms")
    print("CDIS scanout, mapped AES windows, masked and inverted overlays, console leases: PASS")


if __name__ == "__main__":
    def timeout(signum, frame):
        raise TimeoutError("Timed out waiting for expected CDIS scanout")
    signal.signal(signal.SIGALRM, timeout)
    signal.alarm(60)
    with tempfile.TemporaryDirectory(prefix="cdis-scene-") as directory:
        run(Path(directory))
