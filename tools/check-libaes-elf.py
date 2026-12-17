#!/usr/bin/env python3
"""Verify that native AES implementations and source bindings have separate owners."""
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def symbols(path, dynamic=False):
    command = ["readelf", "--wide", "--dyn-syms" if dynamic else "--syms", str(path)]
    result = {}
    for line in subprocess.check_output(command, text=True).splitlines():
        fields = line.split()
        if len(fields) >= 8 and fields[0].rstrip(":").isdigit():
            name = fields[7].split("@")[0]
            result[name] = {"size": int(fields[2]), "type": fields[3],
                            "bind": fields[4], "section": fields[6]}
    return result


def require_dependencies(path, expected):
    dynamic = subprocess.check_output(["readelf", "--wide", "--dynamic", str(path)], text=True)
    needed = set(re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]$", dynamic, re.MULTILINE))
    assert expected <= needed, (path, "missing DT_NEEDED libraries", expected - needed)
    assert not any(name.startswith(("libstdc++", "libsupc++", "libc++")) for name in needed), (path, needed)


def check_mutable_state(library):
    relro = []
    for line in subprocess.check_output(["readelf", "--wide", "--program-headers", str(library)], text=True).splitlines():
        fields = line.split()
        if fields and fields[0] == "GNU_RELRO":
            start = int(fields[2], 16)
            # Match the native loader: only complete 4 KiB pages seal.
            relro.append((start & ~4095, (start + int(fields[5], 16)) & ~4095))
    writable = {}
    for line in subprocess.check_output(["readelf", "--wide", "--section-headers", str(library)], text=True).splitlines():
        match = re.match(r"\s*\[\s*(\d+)\]\s+(\S+)\s+\S+\s+([0-9a-fA-F]+)\s+[0-9a-fA-F]+\s+([0-9a-fA-F]+)\s+\S+\s+(\S+)", line)
        if not match:
            continue
        section, name, address, size, flags = match.groups()
        address, size = int(address, 16), int(size, 16)
        if not size or "A" not in flags:
            continue
        if "T" in flags or ("W" in flags and not any(low <= address and address + size <= high for low, high in relro)):
            writable[section] = name
    offenders = {name: writable[value["section"]] for name, value in symbols(library).items() if value["section"] in writable}
    assert not writable, ("libaes mutable state outside RELRO (including TLS)", writable, offenders)


def check(library, archive, clients):
    check_mutable_state(library)
    require_dependencies(library, {"libvdi.so"})
    expected = set(re.findall(r"\bmt_\w+\b", (ROOT / "lib/aes/exports.map").read_text()))
    dynamic = symbols(library, True)
    assert not any(name.startswith(("__cxa_", "__gxx_", "_Unwind_")) for name in dynamic), dynamic
    public = {name for name, value in dynamic.items()
              if value["section"] != "UND" and value["bind"] in {"GLOBAL", "WEAK"}}
    public_entries = expected | {"aes", "aes_prg"}
    assert public == public_entries, ("libaes export ownership", public - public_entries, public_entries - public)
    state = {"aes_global", "gl_apid", "gl_ap_version"}
    assert not state & dynamic.keys(), "libaes must neither define nor import binding data"
    definitions = set()
    for line in subprocess.check_output(["nm", "-g", "--defined-only", str(archive)], text=True).splitlines():
        fields = line.split()
        if len(fields) == 3:
            definitions.add(fields[2])
    native_only = {
        "mt_appl_abandon_68k", "mt_appl_init_68k", "mt_appl_peer_endpoint", "mt_appl_private_fd_68k",
        "mt_evnt_prepare_68k", "mt_graf_surface_handle", "mt_graf_xor_begin", "mt_graf_xor_end",
        "mt_fslx_68k_direct", "mt_fslx_enable_68k", "mt_fnts_68k_direct", "mt_fnts_enable_68k",
        "mt_fnts_create", "mt_fnts_delete", "mt_fnts_open", "mt_fnts_close",
        "mt_fnts_get_no_styles", "mt_fnts_get_style", "mt_fnts_get_name", "mt_fnts_get_info",
        "mt_fnts_add", "mt_fnts_remove", "mt_fnts_update", "mt_fnts_evnt",
        "mt_fnts_do",
        "mt_menu_item_68k_direct", "mt_menu_popup_68k_direct",
        "mt_objc_draw_68k_direct", "mt_objc_form_68k_direct", "mt_objc_layout_68k_direct",
        "mt_objc_offset_68k_direct", "mt_objc_tree_68k_direct",
        "mt_rsrc_addr_68k", "mt_rsrc_fix_68k",
        "mt_tree_address_68k", "mt_tree_install_68k_direct", "mt_userdef_68k",
        "mt_wind_draw_begin", "mt_wind_draw_end",
    }
    assert native_only <= expected, ("missing native-only exports", native_only - expected)
    bindings = {name[3:] for name in expected - native_only} | state | {"inside", "rc_constrain", "rc_equal", "rc_intersect", "rc_union"}
    assert definitions == bindings, ("GEMlib archive ownership", definitions - bindings, bindings - definitions)
    for client in clients:
        require_dependencies(client, {"libaes.so"})
        defined = symbols(client)
        for name in state:
            assert name in defined and defined[name]["section"] != "UND", (client, "missing caller-owned binding data", name)
        assert defined["aes_global"]["size"] == 32, (client, "x32 AESGLOBAL layout")
        imported = {name for name, value in symbols(client, True).items() if value["section"] == "UND"}
        assert not imported & bindings, (client, "classic binding import", imported & bindings)
    print("Native AES ELF ownership and immutable helper state: PASS")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit("usage: check-libaes-elf.py LIBAES.SO LIBGEM.A [X32-GEM-CLIENT ...]")
    check(Path(sys.argv[1]), Path(sys.argv[2]), [Path(path) for path in sys.argv[3:]])
