#!/usr/bin/env python3
"""Time pBench's native CDIS/VDI drawing workloads on an MMU Falcon."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


WORKLOAD = {
    "VDI Text": (462, "lines"),
    "VDI Text Effects": (352, "lines"),
    "VDI Small Text": (616, "lines"),
    "VDI Graphics": (2158, "objects"),
    "Blitting": (1200, "blits"),
    "VDI Scroll": (219, "scrolls"),
    "Justified Text": (1460, "lines"),
}
ROW = re.compile(r"(.+?)\s+(\d+\.\d{3}) s\s+(\d+) (\w+)\s*")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpu", choices=("68030", "68040"), required=True)
    parser.add_argument("--rom", type=Path, default=Path("ptos512k.img"))
    parser.add_argument("--program", type=Path, default=Path("obj/libvdi/PBENCH.TOS"))
    parser.add_argument("--runtime", type=Path, default=Path("obj/ldso/runtime/GEMSYS"))
    parser.add_argument("--timeout", type=int, default=1800)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    options.output.parent.mkdir(parents=True, exist_ok=True)
    log = options.output.with_suffix(".log")
    level = "3" if options.cpu == "68030" else "4"
    fpu = "68882" if level == "3" else "internal"
    with tempfile.TemporaryDirectory(prefix="pbench-native-") as work:
        root = Path(work)
        shutil.copyfile(options.program, root / "EMUCON.TOS")
        (root / "PBENCH.CFG").write_bytes(b"-r 1\r\n")
        disk = root / "pbench.img"
        subprocess.run(["sh", "tools/mkhdisk.sh", disk, "33554432",
                        options.runtime, root / "EMUCON.TOS", root / "PBENCH.CFG"],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        command = ["hatari", "--tos", options.rom.resolve(), "--machine", "falcon",
                   "--cpulevel", level, "--memsize", "14", "--dsp", "none",
                   "--sound", "off", "--mmu", "on", "--monitor", "vga",
                   "--ide-master", disk, "--fpu", fpu, "--fpu-softfloat", "true",
                   "--conout", "2", "--fast-forward", "on", "--natfeats", "on"]
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
        with log.open("w") as stream:
            subprocess.run(command, env=env, stdout=stream, stderr=subprocess.STDOUT,
                           check=True, timeout=options.timeout)
        result = subprocess.run(["mtype", "-i", f"{disk}@@1048576", "::PBENCH.TXT"],
                                check=True, capture_output=True, text=True, timeout=30)
    options.output.write_text(f"Hatari Falcon {options.cpu}\n{result.stdout}")
    print(options.output.read_text(), end="")
    lines = result.stdout.splitlines()
    if not lines or lines[0] != "CDIS surface 640x480, 32 planes":
        raise SystemExit(f"Unexpected pBench target, see {options.output}")
    measured = {}
    for line in lines[1:]:
        row = ROW.fullmatch(line)
        if not row:
            raise SystemExit(f"Unrecognized pBench result: {line}")
        workload, elapsed, operations, unit = row.groups()
        if workload in measured or float(elapsed) <= 0:
            raise SystemExit(f"Invalid pBench result: {line}")
        measured[workload] = (int(operations), unit)
    if measured != WORKLOAD:
        raise SystemExit(f"Incomplete pBench workload, see {options.output}")
    print("pBench native VDI drawing: PASS")


if __name__ == "__main__":
    main()
