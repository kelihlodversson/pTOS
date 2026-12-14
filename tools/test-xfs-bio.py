#!/usr/bin/env python3
"""Format a real ext2 volume and exercise the production FreeMiNT BIO table."""
import hashlib
import mmap
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

import kconfiglib

def check_vfat_slots(work):
    disk = work / "slots.img"
    with disk.open("wb") as image:
        image.truncate(1440 * 1024)
    subprocess.run(["mkfs.fat", "-F", "12", disk], check=True)
    empty = work / "empty"
    empty.touch()
    names = ["Ordinal broken.txt", "Checksum broken.txt", "Padding broken.txt",
             "Surrogate broken.txt", "123456789.txt", "Following good name.txt"]
    for name in names:
        subprocess.run(["mcopy", "-i", disk, empty, "::" + name], check=True)
    with disk.open("r+b") as image, mmap.mmap(image.fileno(), 0) as data:
        for i, name in enumerate(names[:4]):
            alias = name[:6].upper().encode("ascii") + b"~1TXT"
            pos = data.find(alias)
            assert pos >= 64 and pos % 32 == 0 and data[pos-64] == 0x42 and data[pos-32] == 1
            last, first = pos - 64, pos - 32
            if i == 0:
                data[first] = 3  # missing ordinal 1
            elif i == 1:
                data[first + 13] ^= 1  # disagrees with the preceding slot
            elif i == 2:
                struct.pack_into("<H", data, last + 30, 65)  # non-padding after NUL
            else:
                struct.pack_into("<H", data, first + 1, 0xdc00)  # unpaired low surrogate
    subprocess.run([work / "media", disk], check=True)


root = Path(__file__).resolve().parents[1]
os.chdir(root)
os.environ["CONFIG_"] = ""
with tempfile.TemporaryDirectory(prefix="ptos-bio-") as directory:
    work = Path(directory)
    source = work / "ext2.img"
    writable = work / "scratch.img"
    with source.open("wb") as disk:
        disk.truncate(4 * 1024 * 1024)
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext2", "-b", "1024", "-I", "128",
                    str(source)], check=True)
    checksum = hashlib.sha256(source.read_bytes()).digest()
    shutil.copyfile(source, writable)
    conf = kconfiglib.Kconfig(warn_to_stderr=False)
    conf.load_config("configs/pc-x86_64_defconfig")
    conf.write_config(str(work / "config"))
    subprocess.run([sys.executable, "tools/genconfig.py", "--kconfig", "Kconfig",
                    "--config", str(work / "config"), "--header", str(work / "autoconf.h"),
                    "--makefile", str(work / "auto.conf")], check=True)
    cc = shlex.split(os.environ.get("HOSTCC", "cc"))
    flags = cc + [
        "-O2", "-std=gnu90", "-fno-builtin", "-Wall", "-Wextra", "-Werror",
        "-fno-pie", "-no-pie", "-iquote", str(work), "-iquote", "include",
        "-Iinclude/arch/x86_64", "-idirafter", "include", "-iquote", "bdos", "-iquote", "fs"]
    subprocess.run(flags + ["fs/xfs_bio.c", "tests/xfs_bio.c", "-o", str(work / "probe")],
                   check=True)
    subprocess.run([str(work / "probe"), str(source), str(writable)], check=True)
    subprocess.run(flags + ["-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                            "tests/xfs/devfs_geometry.c", "fs/vfat_name.c",
                            "-o", str(work / "devfs")], check=True)
    subprocess.run([str(work / "devfs")], check=True)
    if hashlib.sha256(source.read_bytes()).digest() != checksum:
        raise SystemExit("read-only ext2 image changed")

    fat_flags = cc + ["-O2", "-std=gnu90", "-fno-builtin", "-Wall", "-Werror",
                      "-fno-pie", "-no-pie", "-iquote", str(work), "-iquote", "include",
                      "-Iinclude/arch/x86_64", "-iquote", "bdos", "-iquote", "bios",
                      "-iquote", "fs", "-iquote", "util"]
    subprocess.run(fat_flags + ["fs/mint_fat.c", "fs/vfat_name.c", "fs/vfs_encoding.c",
                                "fs/xfs_bio.c", "tests/xfs_fat_media.c",
                                "-o", str(work / "media")], check=True)
    check_vfat_slots(work)
    for bits, size, active_only in [(12, 1440 * 1024, False), (16, 16 << 20, False),
                                    (32, 64 << 20, False), (32, 64 << 20, True)]:
        disks = []
        for name in ("Old", "New"):
            disk = work / (name + ".img")
            with disk.open("wb") as file:
                file.truncate(size)
            subprocess.run(["mkfs.fat", "-F", str(bits), *([] if bits == 32 else ["-r", "64"]), disk], check=True)
            if name == "New":
                # Set the expected final BPB label while leaving the root unlabelled.
                # FAT32 keeps a backup boot sector; FAT12/16 have only the primary.
                with disk.open("r+b") as image:
                    boot = image.read(512)
                    primary = 71 if bits == 32 else 43
                    backup = struct.unpack_from("<H", boot, 50)[0] if bits == 32 else 0
                    sector_size = struct.unpack_from("<H", boot, 11)[0]
                    for sector in {0, backup}:
                        image.seek(sector * sector_size + primary)
                        assert image.read(11) == b"NO NAME    "
                        image.seek(-11, os.SEEK_CUR)
                        image.write(b"DISK NAME12")
            data = work / "content"
            data.write_bytes(name.lower().encode("ascii"))
            subprocess.run(["mcopy", "-i", disk, data, "::" + name + " file.txt"], check=True)
            disks.append(disk)
        if bits == 32:
            # Unknown next/free hints must cause a real allocation-table scan.
            with disks[0].open("r+b") as image:
                boot = image.read(512)
                sector_size = struct.unpack_from("<H", boot, 11)[0]
                fsinfo = struct.unpack_from("<H", boot, 48)[0]
                image.seek(sector_size * fsinfo + 488)
                image.write(struct.pack("<II", 0xffffffff, 0xffffffff))
                if active_only:
                    reserved = struct.unpack_from("<H", boot, 14)[0]
                    backup = struct.unpack_from("<H", boot, 50)[0]
                    fat_size = sector_size * struct.unpack_from("<I", boot, 36)[0]
                    fat_offset = sector_size * reserved
                    for sector in (0, backup):
                        image.seek(sector * sector_size + 40)
                        image.write(struct.pack("<H", 0x81))  # only FAT number one is active
                    # Distinguish the tables during a recount. The high nibble
                    # in an active FAT32 entry is reserved, even on a free cluster.
                    image.seek(fat_offset + 100 * 4)
                    image.write(struct.pack("<I", 0x0fffffff))
                    image.seek(fat_offset + fat_size + 100 * 4)
                    image.write(struct.pack("<I", 0xf0000000))
                    image.seek(fat_offset)
                    inactive = image.read(fat_size)
        copy = work / f"sync-{bits}.txt"
        subprocess.run([str(work / "media"), *disks, copy, str(bits)], check=True)
        if bits == 32:
            subprocess.run(["mdir", "-b", "-i", disks[0], "::ENDROOT.TXT"], check=True)
        if not active_only:
            subprocess.run(["fsck.fat", "-n", disks[0]], check=True)
        if active_only:
            with disks[0].open("rb") as image:
                image.seek(fat_offset)
                if image.read(fat_size) != inactive:
                    raise SystemExit("writeback modified the inactive FAT32 table")
        if copy.read_bytes() != (b"sync while open" if bits == 12 else b"sync while open!"):
            raise SystemExit(f"writeback retry lost open-file data on FAT{bits}")
        if subprocess.check_output(["mtype", "-i", disks[1], "::New file.txt"]) != b"new":
            raise SystemExit("a retained FAT file wrote to the replacement disk")
        subprocess.run(["fsck.fat", "-n", disks[1]], check=True)
