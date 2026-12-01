#!/usr/bin/env python3
"""Boot a BIO-test kernel and verify the guest read a real ext2 volume."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("target", choices=("x32", "arm", "m68k"))
parser.add_argument("kernel", type=Path)
args = parser.parse_args()
kernel = args.kernel.resolve(strict=True)
with tempfile.TemporaryDirectory(prefix="xfs-bio-boot-") as directory:
    work = Path(directory)
    disk = work / "disk.img"
    ext2 = work / "ext2.img"
    serial = work / "boot.log"
    if args.target == "x32":
        payload = work / "EFI"
        (payload / "BOOT").mkdir(parents=True)
        shutil.copyfile(kernel, payload / "BOOT" / "BOOTX64.EFI")
        ovmf = Path(os.environ.get("OVMF_DIR", "/usr/share/OVMF"))
        shutil.copyfile(ovmf / "OVMF_VARS_4M.fd", work / "vars.fd")
        cmd = ["qemu-system-x86_64", "-machine", "pc", "-cpu", "qemu64,+pdpe1gb",
               "-m", "256", "-nic", "none", "-drive",
               f"if=pflash,readonly=on,format=raw,file={ovmf}/OVMF_CODE_4M.fd",
               "-drive", f"if=pflash,format=raw,file={work}/vars.fd",
               "-drive", f"format=raw,file={disk}"]
    else:
        payload = work / "BOOT.TXT"
        payload.touch()
        cmd = (["qemu-system-arm", "-M", "virt,highmem=off", "-cpu", "cortex-a7"]
               if args.target == "arm" else ["qemu-system-m68k", "-M", "virt", "-cpu", "m68040"])
        cmd += ["-global", "virtio-mmio.force-legacy=false", "-kernel", str(kernel), "-m", "128", "-nic", "none", "-drive",
                f"file={disk},format=raw,if=none,id=hd0", "-device", "virtio-blk-device,drive=hd0"]
    if os.environ.get("QEMU_DATA_DIR"):
        cmd += ["-L", os.environ["QEMU_DATA_DIR"]]
    cmd += ["-display", "none", "-monitor", "none", "-serial", f"file:{serial}"]
    subprocess.run(["sh", root / "tools/mkhdisk.sh", disk, str(16 << 20), payload],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    with ext2.open("wb") as file:
        file.truncate(4 << 20)
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext2", "-b", "1024", "-I", "128", ext2], check=True)
    data = ext2.read_bytes()
    expected = hashlib.sha256(data).digest()
    with disk.open("r+b") as image:
        start = image.seek(0, os.SEEK_END)
        image.write(data)
        image.seek(446 + 16)
        image.write(struct.pack("<4xB3xII", 0x83, start // 512, len(data) // 512))

    with subprocess.Popen(cmd) as qemu:
        deadline = time.monotonic() + 60
        try:
            while time.monotonic() < deadline and qemu.poll() is None:
                if serial.exists() and b"XFS BIO native ext2:" in serial.read_bytes():
                    if b"XFS BIO native ext2: PASS" in serial.read_bytes():
                        break
                    if b"XFS BIO native ext2: FAIL" in serial.read_bytes():
                        break
                time.sleep(0.1)
        finally:
            if qemu.poll() is None:
                qemu.terminate()
            qemu.wait(timeout=10)
    log = serial.read_bytes() if serial.exists() else b""
    if b"XFS BIO native ext2: PASS" not in log:
        raise SystemExit(log.decode(errors="replace") + "\nMissing native BIO pass marker")
    with disk.open("rb") as image:
        image.seek(start)
        if hashlib.sha256(image.read()).digest() != expected:
            raise SystemExit("guest modified the ext2 volume")
    print(f"{args.target}: native FreeMiNT BIO ext2 read, cache identity and image integrity: PASS")
