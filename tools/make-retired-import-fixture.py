#!/usr/bin/env python3
"""Mark the x32 hello ELF with the retired private import segment."""

import struct
import sys
from pathlib import Path


def main():
    image = bytearray(Path(sys.argv[1]).read_bytes())
    if image[:6] != b"\x7fELF\x01\x01":
        raise ValueError("expected a little-endian ELF32 fixture")
    table = struct.unpack_from("<I", image, 28)[0]
    entry_size, count = struct.unpack_from("<HH", image, 42)
    if entry_size != 32:
        raise ValueError("expected ELF32 program headers")
    for offset in range(table, table + entry_size * count, entry_size):
        if struct.unpack_from("<I", image, offset)[0] == 0x6474E551:  # PT_GNU_STACK
            struct.pack_into("<I", image, offset, 0x60000002)  # PT_PTOS_IMPORTS
            Path(sys.argv[2]).write_bytes(image)
            return
    raise ValueError("fixture has no PT_GNU_STACK to replace")


if __name__ == "__main__":
    main()
