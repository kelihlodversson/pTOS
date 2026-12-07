#!/usr/bin/env python3
"""Boot an external ARM or m68k EmuDesk and exercise a native accessory."""
import argparse
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import time

command = runpy.run_path(str(Path(__file__).with_name("test-cdis-scene.py")))["command"]


def wait_serial(qemu, log, marker, retry_key=None):
    deadline = time.monotonic() + 40
    text = ""
    while qemu.poll() is None and time.monotonic() < deadline:
        text = log.read_text(errors="replace") if log.exists() else ""
        if "accessory: FAIL" in text:
            break
        if marker in text:
            return
        if retry_key:
            command(qemu, "send-key", keys=[{"type": "qcode", "data": retry_key}], **{"hold-time": 30})
        time.sleep(0.1)
    raise RuntimeError(f"Missing desktop marker {marker!r}\n{text}")


def boot(arch, work, screenshot, legacy):
    arm = arch == "ARM"
    target = "arm" if arm else "m68k"
    root = work / "root"
    libs = root / "GEMSYS/LIB" / arch
    libs.mkdir(parents=True)
    runtime = ("LD.SO", "LIBC.SO", "LIBCMPT.SO", "LIBFT2.SO", "LIBVDI.SO", "LIBAES.SO")
    if legacy:
        runtime += ("LIBCF.SO", "LIBCMPTF.SO", "LIBFT2F.SO", "LIBVDIF.SO", "LIBAESF.SO")
    for name in runtime:
        shutil.copy(Path("obj/ldso/runtime/GEMSYS/LIB") / arch / name, libs)
    shutil.copy("emudesk.prg", root / "EMUDESK.PRG")
    shutil.copy("cli/emucon.tos", root / "EMUCON.TOS")
    if legacy:
        (root / "BIN").mkdir()
        shutil.copy("obj/binfmt-root/BIN/ortho.tos", root / "BIN/ortho.tos")
        shutil.copy("configs/m68k/PTOS.INI", root / "PTOS.INI")
        shutil.copy("obj/desk/CLASSIC.ACC", root / "CLASSIC.ACC")
    else:
        shutil.copy("obj/desk/NATIVES.ACC", root / "NATIVES.ACC")
    disk, serial = work / "disk.img", work / "serial"
    subprocess.run(["sh", "tools/mkhdisk.sh", disk, "33554432", *sorted(root.iterdir())],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    args = [f"qemu-system-{target}", "-M", "virt,highmem=off" if arm else "virt",
            "-cpu", "cortex-a7" if arm else "m68040", "-kernel", f"virt-{target}.elf",
            "-m", "128", "-nic", "none", "-display", "none", "-monitor", "none",
            "-serial", f"file:{serial}", "-qmp", "stdio", "-global", "virtio-mmio.force-legacy=false",
            "-drive", f"if=none,id=disk,format=raw,file={disk}", "-device", "virtio-blk-device,drive=disk",
            "-device", "virtio-gpu-device", "-device", "virtio-mouse-device", "-device", "virtio-keyboard-device"]
    if os.environ.get("QEMU_DATA_DIR"):
        args += ["-L", os.environ["QEMU_DATA_DIR"]]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as qemu:
        try:
            assert "QMP" in json.loads(qemu.stdout.readline())
            command(qemu, "qmp_capabilities")
            if legacy:
                wait_serial(qemu, serial, "Classic OrthoTOS form ready")
                wait_serial(qemu, serial, "Classic OrthoTOS accessory: PASS", retry_key="ret")
                print("m68k external EmuDesk and classic OrthoTOS accessory: PASS")
                return
            wait_serial(qemu, serial, "Native desktop accessory ready")
            if screenshot:
                command(qemu, "screendump", filename=str(screenshot), format="ppm")
            command(qemu, "send-key", keys=[{"type": "qcode", "data": "a"}])
            wait_serial(qemu, serial, "Native desktop accessory and routed input: PASS")
            print(f"{arch} external EmuDesk, accessory redraw and routed input: PASS")
        finally:
            qemu.terminate()
            qemu.wait(timeout=10)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch", choices=("ARM", "M68K"))
    parser.add_argument("--screenshot", type=lambda path: Path(path).resolve())
    parser.add_argument("--legacy-accessory", action="store_true")
    args = parser.parse_args()
    if args.legacy_accessory and args.arch != "M68K":
        parser.error("--legacy-accessory requires M68K")
    with tempfile.TemporaryDirectory(prefix="ptos-native-desktop-") as work:
        boot(args.arch, Path(work), args.screenshot, args.legacy_accessory)
