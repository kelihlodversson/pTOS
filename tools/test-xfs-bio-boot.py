#!/usr/bin/env python3
"""Verify native BIO reads and FreeMiNT FAT writes against host filesystem tools."""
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


def probe(work, bits, size, partition_type):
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
    fat = work / "vfat.img"
    with fat.open("wb") as file:
        file.truncate(size)
    subprocess.run(["mkfs.fat", "-F", str(bits), "-i", "50544F53", "-n", "PTOSXFSTEST", fat],
                   check=True)
    seed = work / "original.txt"
    seed.write_bytes(b"fixture")
    subprocess.run(["mcopy", "-i", fat, seed, "::Original Sample Café.txt"], check=True)
    data = ext2.read_bytes()
    expected = hashlib.sha256(data).digest()
    with disk.open("r+b") as image:
        start = image.seek(0, os.SEEK_END)
        image.write(data)
        fat_start = image.tell()
        with fat.open("rb") as volume:
            shutil.copyfileobj(volume, image)
        image.seek(446 + 16)
        image.write(struct.pack("<4xB3xII", 0x83, start // 512, len(data) // 512))
        image.write(struct.pack("<4xB3xII", partition_type, fat_start // 512, fat.stat().st_size // 512))

    with subprocess.Popen(cmd) as qemu:
        deadline = time.monotonic() + 60
        try:
            while time.monotonic() < deadline and qemu.poll() is None:
                if serial.exists():
                    output = serial.read_bytes()
                    if (b"native VFAT: PASS" in output or b"native VFAT: FAIL" in output or
                            b"Panic:" in output):
                        break
                time.sleep(0.1)
        finally:
            if qemu.poll() is None:
                qemu.terminate()
            qemu.wait(timeout=10)
    log = serial.read_bytes() if serial.exists() else b""
    if b"XFS BIO native ext2: PASS" not in log:
        raise SystemExit(log.decode(errors="replace") + "\nMissing native BIO pass marker")
    if b"XFS FreeMiNT native VFAT: PASS" not in log:
        raise SystemExit(log.decode(errors="replace") + "\nMissing native VFAT pass marker")
    with disk.open("rb") as image:
        image.seek(start)
        if hashlib.sha256(image.read(len(data))).digest() != expected:
            raise SystemExit("guest modified the ext2 volume")
    print(f"{args.target}: native FreeMiNT BIO ext2 read, cache identity and image integrity: PASS")
    with disk.open("rb") as image, fat.open("wb") as volume:
        image.seek(fat_start)
        shutil.copyfileobj(image, volume)
    content = subprocess.check_output(["mtype", "-i", fat, "::Fresh Sample Café 猫.txt"])
    if content != b"ptos-vfat-content":
        raise SystemExit("host observed different contents in the guest-created VFAT file")
    if subprocess.check_output(["mtype", "-i", fat, "::Retained long name.txt"]) != b"next":
        raise SystemExit("replacement file does not contain its own writes")
    removed = subprocess.run(["mdir", "-b", "-i", fat, "::Moved long name.txt"],
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if removed.returncode == 0:
        raise SystemExit("unlinked name still present after guest unmount")
    subprocess.run(["fsck.fat", "-n", fat], check=True)
    print(f"{args.target}: native FreeMiNT FAT{bits} VFAT create and independent host reopen: PASS")


for profile in [(12, 1440 * 1024, 0x01), (16, 16 << 20, 0x06), (32, 64 << 20, 0x0c)]:
    with tempfile.TemporaryDirectory(prefix="xfs-bio-boot-") as directory:
        probe(Path(directory), *profile)
