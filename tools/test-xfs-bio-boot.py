#!/usr/bin/env python3
"""Verify native BIO reads and FreeMiNT FAT writes against host filesystem tools."""
import argparse
import hashlib
import os
import re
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
parser.add_argument("--freemint", nargs=3, type=Path, metavar=("MINT000.PRG", "INIT.TOS", "ROM"),
                    help="also exchange both FAT16 and FAT32 media with FreeMiNT under Hatari")
args = parser.parse_args()
kernel = args.kernel.resolve(strict=True)


def boot_ptos(cmd, serial):
    serial.unlink(missing_ok=True)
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


def freemint_exchange(work, fat, partition_type, inputs):
    kernel, program, rom = inputs
    auto = work / "AUTO"
    config = work / "MINT" / "1-18-0"
    auto.mkdir()
    config.mkdir(parents=True)
    shutil.copyfile(kernel, auto / "MINT000.PRG")
    shutil.copyfile(program, work / "PROBE.TOS")
    (config / "MINT.CNF").write_text("FS_NEWFATFS=C,D\nFS_VFAT=C,D\nINIT=u:/c/PROBE.TOS\n")
    hd = work / "mint.img"
    subprocess.run(["sh", root / "tools/mkhdisk.sh", hd, str(16 << 20), auto,
                    config.parent, work / "PROBE.TOS"], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    with hd.open("r+b") as image:
        start = image.seek(0, os.SEEK_END)
        with fat.open("rb") as volume:
            shutil.copyfileobj(volume, image)
        image.seek(446 + 16)
        image.write(struct.pack("<4xB3xII", partition_type, start // 512, fat.stat().st_size // 512))
    log = work / "hatari.log"
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    cmd = [os.environ.get("HATARI", "hatari"), "--machine", "st", "--memsize", "14",
           "--tos", rom.resolve(), "--acsi", hd, "--fast-forward", "on",
           "--sound", "off", "--confirm-quit", "off", "--natfeats", "on", "--conout", "2"]
    with log.open("wb") as stream, subprocess.Popen(cmd, stdout=stream, stderr=stream, env=env) as vm:
        deadline = time.monotonic() + 90
        try:
            while time.monotonic() < deadline and vm.poll() is None:
                if b"System halted." in log.read_bytes():
                    break
                time.sleep(0.1)
        finally:
            if vm.poll() is None:
                vm.terminate()
            vm.wait(timeout=10)
    output = log.read_bytes()
    if b"Launching init: u:/c/PROBE.TOS" not in output or b"System halted." not in output:
        raise SystemExit(output.decode(errors="replace") + "\nFreeMiNT did not complete shutdown")
    with hd.open("rb") as image, fat.open("wb") as volume:
        image.seek(start)
        shutil.copyfileobj(image, volume)
    receipt = subprocess.run(["mtype", "-i", fat, "::MINTDONE.OK"], capture_output=True)
    if receipt.returncode or len(receipt.stdout) != 26:
        raise SystemExit(output.decode(errors="replace") + "\nMissing FreeMiNT alias receipt")
    subprocess.run(["fsck.fat", "-n", fat], check=True)


def seed_high_cluster(volume):
    """Make the next guest allocation exercise both cluster words in a FAT32 entry."""
    with volume.open("r+b") as image:
        boot = image.read(512)
        sector_size = struct.unpack_from("<H", boot, 11)[0]
        fsinfo, backup_boot = struct.unpack_from("<HH", boot, 48)
        for sector in (fsinfo, backup_boot + fsinfo):
            image.seek(sector * sector_size + 484)
            if image.read(4) != b"rrAa":
                raise ValueError("fixture has no FAT32 FSInfo signature")
            image.seek(sector * sector_size + 488)
            image.write(struct.pack("<II", 0xffffffff, 0x10020))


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
    if bits == 32:
        seed_high_cluster(fat)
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

    boot_ptos(cmd, serial)
    with disk.open("rb") as image:
        image.seek(start)
        if hashlib.sha256(image.read(len(data))).digest() != expected:
            raise SystemExit("guest modified the ext2 volume")
    print(f"{args.target}: native FreeMiNT BIO ext2 read, cache identity and image integrity: PASS")
    with disk.open("rb") as image, fat.open("wb") as volume:
        image.seek(fat_start)
        shutil.copyfileobj(image, volume)
    content = subprocess.check_output(["mtype", "-i", fat, "::Fresh Sample Café 猫.txt"])
    if bits == 32:
        allocation = subprocess.check_output(["mshowfat", "-i", fat, "::Fresh Sample Café 猫.txt"])
        cluster = re.search(rb"<(\d+)[->]", allocation)
        if not cluster or int(cluster[1]) <= 0xffff:
            raise SystemExit(f"guest failed to allocate a FAT32 cluster above 65535: {allocation!r}")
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

    if args.freemint and bits in (16, 32):
        freemint_exchange(work, fat, partition_type, args.freemint)
        with disk.open("r+b") as image, fat.open("rb") as volume:
            image.seek(fat_start)
            shutil.copyfileobj(volume, image)
        boot_ptos(cmd, serial)
        with disk.open("rb") as image, fat.open("wb") as volume:
            image.seek(start)
            if hashlib.sha256(image.read(len(data))).digest() != expected:
                raise SystemExit("return boot modified the ext2 volume")
            shutil.copyfileobj(image, volume)
        for name, value in [("Renamed by FreeMiNT.txt", b"A"), ("Renamed by pTOS.txt", b"C")]:
            if subprocess.check_output(["mtype", "-i", fat, "::" + name]) != value:
                raise SystemExit("incorrect round-trip contents for " + name)
        for name in ("Shared Sample One.txt", "Shared Sample Two.txt",
                     "Return Sample One.txt", "Return Sample Two.txt"):
            if subprocess.run(["mdir", "-b", "-i", fat, "::" + name], capture_output=True).returncode == 0:
                raise SystemExit("retired name survived interchange: " + name)
        subprocess.run(["fsck.fat", "-n", fat], check=True)
        print(f"{args.target}: FAT{bits} pTOS -> FreeMiNT -> pTOS long and short name exchange: PASS")


for profile in [(12, 1440 * 1024, 0x01), (16, 16 << 20, 0x06), (32, 64 << 20, 0x0c)]:
    with tempfile.TemporaryDirectory(prefix="xfs-bio-boot-") as directory:
        probe(Path(directory), *profile)
