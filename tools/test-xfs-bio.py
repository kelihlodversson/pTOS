#!/usr/bin/env python3
"""Format a real ext2 volume and exercise the production FreeMiNT BIO table."""
import hashlib
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

import kconfiglib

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
    conf.syms["CONF_WITH_XFS"].set_value(2)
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
    if hashlib.sha256(source.read_bytes()).digest() != checksum:
        raise SystemExit("read-only ext2 image changed")

    fat_flags = cc + ["-O2", "-std=gnu90", "-fno-builtin", "-Wall", "-Werror",
                      "-fno-pie", "-no-pie", "-iquote", str(work), "-iquote", "include",
                      "-Iinclude/arch/x86_64", "-iquote", "bdos", "-iquote", "bios",
                      "-iquote", "fs", "-iquote", "util"]
    subprocess.run(fat_flags + ["fs/mint_fat.c", "fs/vfat_name.c", "fs/vfs_encoding.c",
                                "fs/xfs_bio.c", "tests/xfs_fat_media.c",
                                "-o", str(work / "media")], check=True)
    for bits, size in [(12, 1440 * 1024), (16, 16 << 20), (32, 64 << 20)]:
        disks = []
        for name in ("Old", "New"):
            disk = work / (name + ".img")
            with disk.open("wb") as file:
                file.truncate(size)
            subprocess.run(["mkfs.fat", "-F", str(bits), disk], check=True)
            data = work / "content"
            data.write_bytes(name.lower().encode("ascii"))
            subprocess.run(["mcopy", "-i", disk, data, "::" + name + " file.txt"], check=True)
            disks.append(disk)
        copy = work / f"sync-{bits}.txt"
        subprocess.run([str(work / "media"), *disks, copy, str(bits)], check=True)
        if copy.read_bytes() != (b"sync while open" if bits == 12 else b"sync while open!"):
            raise SystemExit(f"writeback retry lost open-file data on FAT{bits}")
        if subprocess.check_output(["mtype", "-i", disks[1], "::New file.txt"]) != b"new":
            raise SystemExit("a retained FAT file wrote to the replacement disk")
        subprocess.run(["fsck.fat", "-n", disks[1]], check=True)
