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
    flags = shlex.split(os.environ.get("HOSTCC", "cc")) + [
        "-O2", "-std=gnu90", "-fno-builtin", "-Wall", "-Wextra", "-Werror",
        "-fno-pie", "-no-pie", "-iquote", str(work), "-iquote", "include",
        "-Iinclude/arch/x86_64", "-idirafter", "include", "-iquote", "bdos", "-iquote", "fs"]
    subprocess.run(flags + ["fs/xfs_bio.c", "tests/xfs_bio.c", "-o", str(work / "probe")],
                   check=True)
    subprocess.run([str(work / "probe"), str(source), str(writable)], check=True)
    if hashlib.sha256(source.read_bytes()).digest() != checksum:
        raise SystemExit("read-only ext2 image changed")
