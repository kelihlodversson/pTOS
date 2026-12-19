#!/usr/bin/env python3
"""Run native GEMDOS ext2 tests and verify the resulting image with e2fsck."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import select
import shutil
import struct
import subprocess
import tempfile
import time
import uuid
import zlib

ROOT = Path(__file__).resolve().parents[1]
PRIVILEGE_FILES = ("PrivWrite", "PrivShrink", "PrivGrow", "PrivOpen", "PrivChown", "PrivChgrp")


def checked(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


def make_ext2(work, blocksize, inode_size, revision, program):
    seed = work / "seed"
    seed.mkdir()
    shutil.copyfile(program, seed / "CHILD.PRG")
    (seed / "CHILD.PRG").chmod(0o755)
    (seed / "Readme").write_bytes(b"a")
    (seed / "README").write_bytes(b"b")
    (seed / "pre-existing symlink").symlink_to("Readme")
    (seed / "block symlink").symlink_to("./" * 32 + "Readme")
    (seed / "Extended.txt").write_bytes(b"e")
    os.link(seed / "Readme", seed / "hard link to Readme")
    for name in ("GapWrite.dat", "GapSize.dat", "WideUid.dat", "WideGid.dat", "SyncFile.dat"):
        (seed / name).write_bytes(b"p")
    for name in PRIVILEGE_FILES:
        (seed / name).write_bytes(b"data")
    (seed / "GROUPDIR").mkdir()
    (seed / "APPENDONLY").mkdir()
    (seed / "PADDED").mkdir()
    (seed / "PADDED" / "KEEP").write_bytes(b"k")
    (seed / "RenameFile").write_bytes(b"t")
    (seed / "RenameDir").mkdir()
    (seed / "SyncPolicy").mkdir()
    # Keep the reserve within e2fsck's valid range while leaving precisely
    # one allocatable block for the rollback probe's ordinary account.
    with (seed / "filler").open("wb") as filler:
        chunk = b"x" * (1 << 20)
        for _ in range(40):
            filler.write(chunk)
    volume = work / "ext2.img"
    with volume.open("wb") as image:
        image.truncate(64 << 20)
    opts = ["-O", "none"] if not revision else []
    checked("mke2fs", "-q", "-F", "-t", "ext2", "-L", "PTEXT2", "-b", str(blocksize),
            "-I", str(inode_size), "-d", seed, *opts, volume)
    if revision:
        checked("debugfs", "-w", "-R", "ea_set /Extended.txt user.ptos fixture", volume)
    checked("debugfs", "-w", "-R", "mknod SPECIAL p", volume)
    if revision:
        checked("debugfs", "-w", "-R", "ea_set /SPECIAL user.review " + "x" * 240, volume)
    for change in ("sif /GROUPDIR mode 0042777", "sif /GROUPDIR gid 100000",
                   "sif /APPENDONLY flags 0x20", "sif /SyncFile.dat flags 0x8",
                   "sif /SyncPolicy flags 0x100c8"):
        checked("debugfs", "-w", "-R", change, volume)
    for name, changes in (("WideUid.dat", ("uid 100000", "mode 0100600")),
                          ("WideGid.dat", ("gid 100000", "mode 0100040"))):
        for change in changes:
            checked("debugfs", "-w", "-R", f"set_inode_field /{name} {change}", volume)
    for name in PRIVILEGE_FILES:
        checked("debugfs", "-w", "-R", f"set_inode_field /{name} mode 0106777", volume)
    checked("debugfs", "-w", "-R", "set_inode_field /PrivChown uid 66536", volume)
    checked("debugfs", "-w", "-R", "set_inode_field /PrivChgrp gid 66536", volume)
    for name in ("RenameFile", "RenameDir"):
        checked("debugfs", "-w", "-R", f"set_inode_field /{name} ctime @946684800", volume)
    padded_entries = (("/PADDED", 9, b"!"), ("/GapWrite.dat", 1, b"!" * 63),
                      ("/GapSize.dat", 1, b"!" * 63))
    for name, offset, padding in padded_entries:
        block, = checked("debugfs", "-R", f"blocks {name}", volume).split()
        with volume.open("r+b") as image:
            image.seek(int(block) * blocksize + offset)
            image.write(padding)
    # Give regular users one free data block so an indirect write has to
    # roll back the table allocation when it cannot allocate the leaf.
    with volume.open("r+b") as image:
        image.seek(1024 + 12)
        free, = struct.unpack("<I", image.read(4))
        image.seek(1024 + 8)
        image.write(struct.pack("<I", free - 1))
    if not revision:
        # A featureless 128-byte inode image uses the original layout.
        # e2fsprogs releases disagree on whether mke2fs exposes -r.
        with volume.open("r+b") as image:
            image.seek(1024)
            superblock = image.read(1024)
            blocks, = struct.unpack_from("<I", superblock, 4)
            first, = struct.unpack_from("<I", superblock, 20)
            groups, = struct.unpack_from("<I", superblock, 32)
            for block in range(first, blocks, groups):
                image.seek(block * blocksize + 76)
                image.write(b"\0" * 4)
    return volume


def boot_command(args, work, disk, serial, second_disk, keyboard=False):
    if args.target == "hatari":
        return [os.environ.get("HATARI", "hatari"), "--tos", str(args.kernel), "--machine", "falcon",
                "--cpulevel", "4", "--memsize", "14", "--dsp", "none", "--sound", "off",
                "--mmu", "on", "--monitor", "vga", "--ide-master", str(disk), "--conout", "2",
                "--fast-forward", "on", "--natfeats", "on", "--confirm-quit", "off", "--log-level", "warn"]
    if args.target == "x32":
        ovmf = Path(os.environ.get("OVMF_DIR", "/usr/share/OVMF"))
        variables = work / "vars.fd"
        shutil.copyfile(ovmf / "OVMF_VARS_4M.fd", variables)
        cmd = ["qemu-system-x86_64", "-M", "pc", "-cpu", "qemu64,+pdpe1gb", "-m", "256",
               "-drive", f"if=pflash,readonly=on,format=raw,file={ovmf / 'OVMF_CODE_4M.fd'}",
               "-drive", f"if=pflash,format=raw,file={variables}",
               "-drive", f"format=raw,file={disk}"]
        if second_disk:
            cmd += ["-drive", f"format=raw,file={second_disk}"]
    else:
        machine = (["qemu-system-arm", "-M", "virt,highmem=off", "-cpu", "cortex-a7"]
                   if args.target == "arm" else ["qemu-system-m68k", "-M", "virt", "-cpu", "m68040"])
        cmd = machine + ["-kernel", str(args.kernel), "-m", "128",
                         "-global", "virtio-mmio.force-legacy=false"]
        # The virt machines scan automatically assigned MMIO slots in
        # reverse order. Keep the four-partition boot disk first.
        if second_disk:
            cmd += ["-drive", f"file={second_disk},format=raw,if=none,id=hdro,readonly=on",
                    "-device", "virtio-blk-device,drive=hdro"]
        cmd += ["-drive", f"file={disk},format=raw,if=none,id=hd0",
                "-device", "virtio-blk-device,drive=hd0"]
        if keyboard:
            cmd += ["-device", "virtio-keyboard-device"]
    if os.environ.get("QEMU_DATA_DIR"):
        cmd += ["-L", os.environ["QEMU_DATA_DIR"]]
    return cmd + ["-nic", "none", "-monitor", "none", "-display", "none", "-serial", f"file:{serial}"]


def stop_machine(machine):
    if machine.poll() is not None:
        return
    machine.terminate()
    try:
        machine.wait(timeout=10)
    except subprocess.TimeoutExpired:
        machine.kill()
        machine.wait()


def probe(args, work, blocksize, inode_size, revision):
    volume = make_ext2(work, blocksize, inode_size, revision, args.program)
    immutable = bytearray(volume.read_bytes())
    struct.pack_into("<H", immutable, 1024 + 58, 2)  # EXT2_ERROR_FS forces read-only
    # All free blocks are reserved on this fixture. Dfree must report zero
    # for regular accounts, while root can still see the physical free space.
    immutable[1024 + 8:1024 + 12] = immutable[1024 + 12:1024 + 16]
    immutable[1024 + 120:1024 + 136] = b"PTEXT2RO".ljust(16, b"\0")
    unsupported = bytearray(immutable)
    struct.pack_into("<I", unsupported, 1024 + 76, 1)  # dynamic revision
    struct.pack_into("<I", unsupported, 1024 + 96, 0x40)  # extents are incompatible
    volume_size = len(immutable)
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
        image.write(immutable)
        image.write(unsupported)
        image.seek(462)
        for index in range(3):
            image.write(struct.pack("<4xB3xII", 0x83, (start + index * volume_size) // 512,
                                    volume_size // 512))

    print(f"Booting ext2 {args.target}, {blocksize}-byte blocks, revision {revision}", flush=True)
    protected = before = None
    if args.target in ("arm", "m68k"):
        protected = work / "protected.img"
        mbr = bytearray(512)
        struct.pack_into("<4xB3xII", mbr, 446, 0x83, 2048, volume_size // 512)
        mbr[510:512] = b"\x55\xaa"
        with protected.open("wb") as image, volume.open("rb") as ext2:
            image.write(mbr)
            image.seek(2048 * 512)
            shutil.copyfileobj(ext2, image)
            image.seek(2048 * 512 + 1024 + 120)
            image.write(b"PTEXT2WP".ljust(16,b"\0"))
        with protected.open("rb") as image:
            before = hashlib.file_digest(image, "sha256").digest()
    serial = work / "boot.log"
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    with serial.open("wb") as stream:
        terminal = stream if args.target == "hatari" else None
        with subprocess.Popen(boot_command(args, work, disk, serial, protected), env=env,
                              stdout=terminal, stderr=terminal) as machine:
            try:
                deadline = time.monotonic() + (180 if terminal else 60)
                while machine.poll() is None and time.monotonic() < deadline:
                    output = serial.read_bytes()
                    if b"Native ext2: FAIL" in output or (terminal and b"System halted" in output):
                        break
                    time.sleep(0.1)
            finally:
                stop_machine(machine)
    result = serial.read_text(errors="replace") if serial.is_file() else ""
    if "Native ext2: PASS" not in result:
        raise SystemExit(result + "\nMissing native ext2 success marker")
    if protected:
        if "Native ext2 hardware write protection: PASS" not in result:
            raise SystemExit(result + "\nMissing hardware write-protection success marker")
        with protected.open("rb") as image:
            if hashlib.file_digest(image, "sha256").digest() != before:
                raise SystemExit("The hardware write-protected disk was modified")
    with disk.open("rb") as image, volume.open("wb") as ext2:
        image.seek(start)
        ext2.write(image.read(volume_size))
        if image.read(volume_size) != immutable or image.read(volume_size) != unsupported:
            raise SystemExit("The read-only or unsupported partition was modified")
    with volume.open("rb") as ext2:
        ext2.seek(1024 + 58)
        if ext2.read(2) != b"\x01\x00":
            raise SystemExit("The volume was not clean after orderly shutdown")
    subprocess.run(["e2fsck", "-f", "-n", volume], check=True)
    if checked("debugfs", "-R", "cat Result.txt", volume) != "result":
        raise SystemExit("The host read a different result file")
    for name in PRIVILEGE_FILES:
        stat = checked("debugfs", "-R", f"stat /{name}", volume)
        mode = re.search(r"\bMode:\s+([0-7]+)", stat)
        if not mode or int(mode[1], 8) != 0o777:
            raise SystemExit(f"Incorrect on-disk mode after modifying {name}: {stat}")
    for name, expected in (("Sub", 0x100c8), ("Child", 0xc8), ("Alias", 0xc0)):
        stat = checked("debugfs", "-R", f"stat /SyncPolicy/{name}", volume)
        flags = re.search(r"\bFlags:\s+(0x[0-9a-f]+)", stat)
        if not flags or int(flags[1], 16) != expected:
            raise SystemExit(f"Incorrect inherited flags on {name}: {stat}")
    print(f"Native ext2 {args.target}, {blocksize}-byte blocks, {inode_size}-byte inodes, revision {revision}: PASS")


def choose_root(machine, serial, deadline):
    pending = bytearray()

    def receive():
        while b"\n" not in pending:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([machine.stdout], [], [], remaining)[0]:
                raise RuntimeError("timed out waiting for QEMU's monitor")
            data = os.read(machine.stdout.fileno(), 4096)
            if not data:
                raise RuntimeError("QEMU closed its monitor")
            pending.extend(data)
        line, _, rest = pending.partition(b"\n")
        pending[:] = rest
        return json.loads(line)

    def command(name, **arguments):
        machine.stdin.write(json.dumps({"execute": name, "arguments": arguments}) + "\n")
        machine.stdin.flush()
        while True:
            response = receive()
            if "error" in response:
                raise RuntimeError(response)
            if "return" in response:
                return

    assert "QMP" in receive()
    command("qmp_capabilities")
    while machine.poll() is None and time.monotonic() < deadline:
        output = serial.read_bytes()
        if b"Press key 'X' to use X: as root" in output:
            row, = [line for line in output.splitlines() if b"GEMDOS drives" in line]
            offered = re.sub(rb"\x1b\[[0-9;]*m", b"", row.split(b"GEMDOS drives",1)[1])
            if any(letter in offered for letter in (b"U", b"V")) or b"E" not in offered:
                raise RuntimeError(f"incorrect root drive choices: {offered!r}")
            for key in ("u", "v", "e"):
                command("send-key", keys=[{"type": "qcode", "data": key}], **{"hold-time": 40})
                time.sleep(0.15)
            return
        time.sleep(0.03)
    raise RuntimeError("the welcome screen did not show root drive choices")


def write_root_gpt(image, root_start, root_sectors, root_uuid):
    entries = bytearray(128 * 128)
    table_sectors = len(entries) // 512
    last = root_start + root_sectors - 1
    backup = last + table_sectors + 1
    for row, kind, identity, start, end in (
            (0, "c12a7328-f81f-11d2-ba4b-00a0c93ec93b", "3202a30a-5f8e-4d08-9341-77e2c7114da9", 2048, root_start - 1),
            (1, "0fc63daf-8483-4772-8e79-3d69d8477de4", root_uuid, root_start, last)):
        struct.pack_into("<16s16sQQ", entries, row * 128, uuid.UUID(kind).bytes_le,
                         uuid.UUID(identity).bytes_le, start, end)
    mbr = bytearray(512)
    struct.pack_into("<4xB3xII", mbr, 446, 0xee, 1, backup)
    mbr[510:] = b"\x55\xaa"
    image.seek(0)
    image.write(mbr)
    for here, other, table in ((1, backup, 2), (backup, 1, last + 1)):
        header = bytearray(512)
        struct.pack_into("<8sIIIIQQQQ16sQIII", header, 0, b"EFI PART", 0x10000, 92, 0, 0,
                         here, other, 34, last, uuid.UUID(int=1).bytes_le, table, 128, 128,
                         zlib.crc32(entries))
        struct.pack_into("<I", header, 16, zlib.crc32(header[:92]))
        image.seek(here * 512)
        image.write(header)
        image.seek(table * 512)
        image.write(entries)


def probe_system_root(args, work, case):
    root_uuid = "550e8400-e29b-41d4-a716-446655440000"
    absent_uuid = "550e8400-e29b-41d4-a716-446655440001"
    boot = work / "boot"
    system = work / "system"
    for tree in (boot, system):
        (tree / "AUTO").mkdir(parents=True)
        shutil.copyfile(args.program, tree / "AUTO" / "ROOTPROB.PRG")
    (boot / "BOOTONLY.DAT").write_bytes(b"b")
    (boot / "ROOTBOOT.DAT").write_bytes(b"b")
    selected = absent_uuid if case in ("missing", "fallback") else root_uuid
    fallback = "boot" if case in ("fallback", "duplicate") else "none"
    settings = f"[filesystem]\nfsroot = uuid:{selected}\nroot_fallback = {fallback}\n[fat]\nuid = 42\n"
    if case == "oversized-config":
        settings = "; padding\n" * 6554 + settings
    if case == "unreadable-config":
        (boot / "PTOS.INI").mkdir()
    else:
        (boot / "PTOS.INI").write_text(settings)
    (system / "PTOS.INI").write_text("[filesystem]\nfsroot = invalid\n")
    marker = {"esp": b"C", "unsigned-esp": b"C", "gpt": b"C", "reordered": b"E", "ordinary": b"E"}.get(case, b"D")
    (system / "ROOTBOOT.DAT").write_bytes(marker)
    (system / "SUB").mkdir()
    if args.target == "x32":
        efi = boot / "EFI" / "BOOT"
        efi.mkdir(parents=True)
        shutil.copyfile(args.kernel, efi / "BOOTX64.EFI")
    disk = work / "boot.img"
    checked("sh", ROOT / "tools/mkhdisk.sh", disk, str(16 << 20), *sorted(boot.iterdir()))
    size = 8 << 20
    volume = work / "ext2.img"
    with volume.open("wb") as image:
        image.truncate(size)
    filesystem_uuid = absent_uuid if case == "gpt" else root_uuid
    checked("mke2fs", "-q", "-F", "-t", "ext2", "-b", "1024", "-U", filesystem_uuid, "-d", system, volume)
    root = volume.read_bytes()
    image_parts = [root]
    if case == "duplicate":
        image_parts.append(root)
    elif case == "reordered":
        checked("mke2fs", "-q", "-F", "-t", "ext2", "-b", "1024", "-U", absent_uuid, volume)
        image_parts.insert(0, volume.read_bytes())
    elif case == "override":
        (system / "ROOTBOOT.DAT").write_bytes(b"E")
        checked("mke2fs", "-q", "-F", "-t", "ext2", "-b", "1024", "-U", absent_uuid, "-d", system, volume)
        image_parts.append(volume.read_bytes())
    elif case == "ordinary":
        # Firmware boots from an unsigned MBR's regular FAT partition on D:.
        # C: has a different PTOS.INI to catch a fallback to the first drive.
        distractor = work / "PTOS.INI"
        distractor.write_text("[filesystem]\nfsroot = invalid\n")
        other = work / "other.img"
        checked("sh", ROOT / "tools/mkhdisk.sh", other, str(4 << 20), distractor)
        with disk.open("r+b") as image, other.open("rb") as source:
            other_start = image.seek(0, os.SEEK_END)
            source.seek(2048 * 512)
            shutil.copyfileobj(source, image)
            root_start = image.tell()
            image.write(root)
            image.seek(446)
            image.write(struct.pack("<4xB3xII", 0x0e, other_start // 512, (root_start - other_start) // 512))
            image.write(struct.pack("<B3xB3xII", 0x80, 0x0e, 2048, other_start // 512 - 2048))
            image.write(struct.pack("<4xB3xII", 0x83, root_start // 512, size // 512))
        image_parts = []
    with disk.open("r+b") as image:
        start = image.seek(0, os.SEEK_END)
        for data in image_parts:
            image.write(data)
        image.seek(462)
        for index in range(len(image_parts)):
            image.write(struct.pack("<4xB3xII", 0x83, (start + index * size) // 512, size // 512))
        if case in ("esp", "unsigned-esp"):
            if case == "esp":
                image.seek(440)
                image.write(struct.pack("<I", 0x50544f53))
            image.seek(450)
            image.write(b"\xef")
        elif case == "gpt":
            write_root_gpt(image, start // 512, size // 512, root_uuid)
    duplicate_boot = None
    if case == "duplicate-boot":
        duplicate_boot = work / "duplicate.img"
        shutil.copyfile(disk, duplicate_boot)
    serial = work / "boot.log"
    expected = {
        "fallback": b"Native system root: fallback PASS",
        "missing": b"System root: cannot mount U:",
        "oversized-config": b"System root: cannot mount U:",
        "unreadable-config": b"System root: cannot mount U:",
        "duplicate-boot": b"System root: cannot mount U:",
        "duplicate": b"fsroot UUID is ambiguous",
        "esp": b"Native system root: drive C PASS",
        "unsigned-esp": b"Native system root: drive C PASS",
        "gpt": b"Native system root: drive C PASS",
        "reordered": b"Native system root: drive E PASS",
        "override": b"Native system root: drive E PASS",
        "ordinary": b"Native system root: drive E PASS",
    }.get(case, b"Native system root: drive D PASS")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    with serial.open("wb") as stream:
        terminal = stream if args.target == "hatari" else None
        qmp = case == "override"
        command = boot_command(args, work, disk, serial, duplicate_boot, keyboard=qmp)
        if qmp:
            command += ["-qmp", "stdio"]
        with subprocess.Popen(command, env=env, stdin=subprocess.PIPE if qmp else None,
                              stdout=subprocess.PIPE if qmp else terminal, stderr=terminal, text=qmp) as machine:
            deadline = time.monotonic() + (180 if terminal else 60)
            try:
                if qmp:
                    choose_root(machine, serial, deadline)
                while machine.poll() is None and time.monotonic() < deadline:
                    output = serial.read_bytes()
                    if expected in output or b"Native system root: FAIL" in output:
                        break
                    time.sleep(0.1)
            finally:
                stop_machine(machine)
    output = serial.read_bytes()
    detail = {"oversized-config": b"PTOS.INI: configuration discarded",
              "unreadable-config": b"PTOS.INI: cannot open boot configuration",
              "duplicate-boot": b"BOOT: cannot identify the firmware partition"}.get(case, expected)
    if expected not in output or detail not in output or b"Native system root: FAIL" in output:
        raise SystemExit(output.decode(errors="replace") + f"\nSystem root {case} failed")
    print(f"Native system root {args.target}, {case}: PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=("arm", "m68k", "x32", "hatari"))
    parser.add_argument("kernel", type=lambda path: Path(path).resolve(strict=True))
    parser.add_argument("program", type=lambda path: Path(path).resolve(strict=True))
    parser.add_argument("--blocks", choices=(1024, 2048, 4096), type=int, nargs="+", default=(1024, 2048, 4096))
    parser.add_argument("--rev0", action="store_true", help="also test the original ext2 revision")
    parser.add_argument("--root-only", action="store_true", help="test BOOT and U: system root selection")
    args = parser.parse_args()
    if args.root_only:
        cases = ["separate", "reordered", "missing", "fallback", "duplicate", "oversized-config", "unreadable-config"]
        if args.target == "x32":
            cases.extend(("esp", "unsigned-esp", "gpt", "ordinary", "duplicate-boot"))
        if args.target != "hatari":
            cases.append("override")
        for case in cases:
            with tempfile.TemporaryDirectory(prefix="ptos-system-root-") as directory:
                probe_system_root(args, Path(directory), case)
        return
    for blocksize in args.blocks:
        with tempfile.TemporaryDirectory(prefix="ptos-ext2-") as directory:
            probe(args, Path(directory), blocksize, 128 if blocksize == 1024 else 256, 1)
    if args.rev0:
        with tempfile.TemporaryDirectory(prefix="ptos-ext2-") as directory:
            probe(args, Path(directory), 1024, 128, 0)


if __name__ == "__main__":
    main()
