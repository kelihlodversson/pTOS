#!/usr/bin/env python3
"""Run native GEMDOS ext2 tests and verify the resulting image with e2fsck."""
import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def checked(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


def make_ext2(work, blocksize, inode_size):
    seed = work / "seed"
    seed.mkdir()
    (seed / "Readme").write_bytes(b"a")
    (seed / "README").write_bytes(b"b")
    (seed / "pre-existing symlink").symlink_to("Readme")
    os.link(seed / "Readme", seed / "hard link to Readme")
    volume = work / "ext2.img"
    with volume.open("wb") as image:
        image.truncate(64 << 20)
    checked("mke2fs", "-q", "-F", "-t", "ext2", "-L", "PTEXT2", "-b", str(blocksize),
            "-I", str(inode_size), "-d", seed, volume)
    return volume


def boot_command(args, work, disk, serial):
    if args.target == "x32":
        ovmf = Path(os.environ.get("OVMF_DIR", "/usr/share/OVMF"))
        variables = work / "vars.fd"
        shutil.copyfile(ovmf / "OVMF_VARS_4M.fd", variables)
        cmd = ["qemu-system-x86_64", "-M", "pc", "-cpu", "qemu64,+pdpe1gb", "-m", "256",
               "-drive", f"if=pflash,readonly=on,format=raw,file={ovmf / 'OVMF_CODE_4M.fd'}",
               "-drive", f"if=pflash,format=raw,file={variables}",
               "-drive", f"format=raw,file={disk}"]
    else:
        machine = (["qemu-system-arm", "-M", "virt,highmem=off", "-cpu", "cortex-a7"]
                   if args.target == "arm" else ["qemu-system-m68k", "-M", "virt", "-cpu", "m68040"])
        cmd = machine + ["-kernel", str(args.kernel), "-m", "128",
                         "-global", "virtio-mmio.force-legacy=false",
                         "-drive", f"file={disk},format=raw,if=none,id=hd0",
                         "-device", "virtio-blk-device,drive=hd0"]
    if os.environ.get("QEMU_DATA_DIR"):
        cmd += ["-L", os.environ["QEMU_DATA_DIR"]]
    return cmd + ["-nic", "none", "-monitor", "none", "-display", "none", "-serial", f"file:{serial}"]


def probe(args, work, blocksize, inode_size):
    volume = make_ext2(work, blocksize, inode_size)
    auto = work / "AUTO"
    auto.mkdir()
    shutil.copyfile(args.program, auto / "EXT2PROB.PRG")
    payload = [auto]
    if args.target == "x32":
        efi = work / "EFI" / "BOOT"
        efi.mkdir(parents=True)
        shutil.copyfile(args.kernel, efi / "BOOTX64.EFI")
        payload.append(efi.parent)
    disk = work / "disk.img"
    checked("sh", ROOT / "tools/mkhdisk.sh", disk, str(16 << 20), *payload)
    start = disk.stat().st_size
    with disk.open("r+b") as image:
        image.seek(start)
        with volume.open("rb") as ext2:
            shutil.copyfileobj(ext2, image)
        image.seek(462)
        image.write(struct.pack("<4xB3xII", 0x83, start // 512, volume.stat().st_size // 512))

    serial = work / "boot.log"
    with subprocess.Popen(boot_command(args, work, disk, serial)) as machine:
        try:
            machine.wait(timeout=90)
        except subprocess.TimeoutExpired:
            machine.terminate()
            machine.wait(timeout=10)
    result = serial.read_text(errors="replace") if serial.is_file() else ""
    if "Native ext2: PASS" not in result:
        raise SystemExit(result + "\nMissing native ext2 success marker")
    with disk.open("rb") as image, volume.open("wb") as ext2:
        image.seek(start)
        shutil.copyfileobj(image, ext2)
    subprocess.run(["e2fsck", "-f", "-n", volume], check=True)
    if checked("debugfs", "-R", "cat Result.txt", volume) != "result":
        raise SystemExit("The host read a different result file")
    print(f"Native ext2 {args.target}, {blocksize}-byte blocks, {inode_size}-byte inodes: PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=("arm", "m68k", "x32"))
    parser.add_argument("kernel", type=lambda path: Path(path).resolve(strict=True))
    parser.add_argument("program", type=lambda path: Path(path).resolve(strict=True))
    parser.add_argument("--blocks", choices=(1024, 2048, 4096), type=int, nargs="+", default=(1024, 2048, 4096))
    args = parser.parse_args()
    for blocksize in args.blocks:
        with tempfile.TemporaryDirectory(prefix="ptos-ext2-") as directory:
            probe(args, Path(directory), blocksize, 128 if blocksize == 1024 else 256)


if __name__ == "__main__":
    main()
