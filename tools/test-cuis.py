#!/usr/bin/env python3
"""Run native CUIS ownership/failure tests and Kconfig backend constraints."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
os.chdir(ROOT)
subprocess.run([sys.executable, "tools/check-libaes-compatibility.py"], check=True)
subprocess.run([sys.executable, "tests/cuis/compatibility.py"], check=True)
os.environ["CONFIG_"] = ""
import kconfiglib

for preset in ("pc-x86_64", "virt-arm-aspace", "virt-m68k-aspace"):
    config = kconfiglib.Kconfig(warn_to_stderr=False)
    config.load_config("configs/" + preset + "_defconfig")
    config.syms["CONF_WITH_ELF_SHARED"].set_value(2)
    config.syms["CONF_WITH_LIBAES"].set_value(2)
    config.syms["CONF_WITH_XFS"].set_value(0)
    assert config.syms["CONF_WITH_XFS"].str_value == "y"
    assert config.syms["CONF_WITH_LIBAES"].str_value == "y"
    assert config.syms["CONF_WITH_CUIS"].str_value == "y"
    assert config.syms["CONF_WITH_FPOLL_TIME64"].str_value == "y"
    assert config.syms["CONF_WITH_MULTITHREADING"].str_value == "y"
    config.syms["CONF_WITH_ELF_SHARED"].set_value(0)
    assert config.syms["CONF_WITH_LIBAES"].str_value == "n"
    assert config.syms["CONF_WITH_CUIS"].str_value == ("n" if preset == "pc-x86_64" else "y")
    # The native process profile of the MMU presets does not depend on CUIS.
    assert config.syms["CONF_WITH_MULTITHREADING"].str_value == "y"

# Native scheduling is required independently of either AES.
for preset in ("pc-x86_64", "pc-x86_64-eager", "virt-arm-aspace", "virt-m68k-aspace"):
    config = kconfiglib.Kconfig(warn_to_stderr=False)
    config.load_config("configs/" + preset + "_defconfig")
    config.syms["CONF_WITH_MULTITHREADING"].set_value(0)
    assert config.syms["CONF_WITH_MULTITHREADING"].str_value == "y"
    assert config.syms["CONF_WITH_CUIS"].str_value == ("y" if preset.startswith("virt-") else "n")
    assert config.syms["CONF_WITH_LIBAES"].str_value == "n"

# The external GEM desktop/resources must survive removal of both kernel
# AES implementations. Shared options retain their normal desktop defaults.
config = kconfiglib.Kconfig(warn_to_stderr=False)
config.load_config("configs/pc-x86_64-desktop-tests_defconfig")
config.syms["CONF_WITH_ELF_SHARED"].set_value(2)
config.syms["CONF_WITH_LIBAES"].set_value(2)
for name in ("CONF_WITH_READ_INF",
             "CONF_WITH_WINDOW_ICONS", "CONF_WITH_BACKGROUNDS", "CONF_WITH_COLOUR_ICONS",
             "CONF_WITH_3D_OBJECTS", "CONF_WITH_PORTABLE_RSC_LOAD", "CONF_WITH_X32_DESKTOP_TEST"):
    assert config.syms[name].str_value == "y", name
assert all(name not in config.syms for name in
           ("AES_STACK_SIZE", "CONF_WITH_LOADABLE_CURSORS", "CONF_WITH_LEGACY_RSC_LOAD"))
config.syms["CONF_EXTERNAL_DESK"].set_value(0)
config.syms["CONF_EXTERNAL_DESK"].set_value(2)
assert config.syms["CONF_EXTERNAL_DESK"].str_value == "y"
config.syms["CONF_WITH_CDIS_SURFACES"].set_value(0)
assert config.syms["CONF_EXTERNAL_DESK"].str_value == "n"
assert config.syms["CONF_EXTERNAL_DESK"].str_value == "n"
config.syms["CONF_WITH_LIBAES"].set_value(0)
assert config.syms["CONF_EXTERNAL_DESK"].str_value == "n"
assert config.syms["CONF_WITH_READ_INF"].str_value == "n"

config = kconfiglib.Kconfig(warn_to_stderr=False)
config.load_config("configs/pc-x86_64-desktop_defconfig")
for name in ("CONF_WITH_CUIS", "CONF_EXTERNAL_DESK", "CONF_WITH_CDIS_SURFACES"):
    assert config.syms[name].str_value == "y", name
assert config.syms["CONF_WITH_X86_64_MEMTEST"].str_value == "n"

# CUIS can run independently of libaes on native truecolor targets.
for preset in ("virt-arm-aspace", "virt-m68k-aspace"):
    config = kconfiglib.Kconfig(warn_to_stderr=False)
    config.load_config("configs/" + preset + "_defconfig")
    for name in ("CONF_WITH_MMAP", "CONF_WITH_CDIS_SURFACES", "CONF_WITH_CUIS"):
        config.syms[name].set_value(2)
        assert config.syms[name].str_value == "y", (preset, name)
    assert config.syms["CONF_WITH_LIBAES"].str_value == "n", preset
    config.syms["CONF_WITH_CDIS_SURFACES"].set_value(0)
    assert config.syms["CONF_WITH_CUIS"].str_value == "n", preset

# Master's 32-bit address-space presets must not enable kernel AES; they
# retain the external CLI until libaes is ported to those architectures.
for preset in ("virt-arm-aspace", "virt-m68k-aspace", "falcon-aspace", "amiga-aspace"):
    config = kconfiglib.Kconfig(warn_to_stderr=False)
    config.load_config("configs/" + preset + "_defconfig")
    for name in ("CONF_WITH_PROCESS_ASPACES", "CONF_WITH_USER_ASPACE", "CONF_WITH_CLI"):
        assert config.syms[name].str_value == "y", (preset, name)
    assert config.syms["CONF_WITH_LIBAES"].str_value == "n", preset

with tempfile.TemporaryDirectory(prefix="ptos-cuis-") as temp:
    work = Path(temp)
    (work / "legacy.config").write_text(Path("configs/pc-x86_64_defconfig").read_text() +
                                        Path("tools/hosted-legacy-profile.config").read_text())
    subprocess.run([sys.executable, "tools/genconfig.py", "--kconfig", "tools/hosted-Kconfig",
                    "--config", str(work / "legacy.config"), "--header",
                    str(work / "autoconf.h"), "--makefile", str(work / "auto.conf")],
                   check=True)
    # Host fixtures implement the SDK calls and use the 32-bit GEMDOS wire layout.
    (work / "mint").mkdir()
    (work / "mint" / "mintbind.h").write_text(
        '#include "emutos.h"\n#include "directory.h"\ntypedef GEMDOS_XATTR XATTR;\n'
        '#define st_attr attr\nlong Dopendir(const char *, short);\nlong Dclosedir(long);\n'
        'long Dxreaddir(short, long, void *, XATTR *, long *);\n')
    bindings = work / "gemlib" / "libgem.a"
    subprocess.run(["make", "-C", "lib/gemlib", "BACKEND=ptos", "ARCH=x32", "PTOS_FLAGS_x32=",
                    "PTOS_INCLUDE=" + str(ROOT / "include"), "PTOS_BUILD=" + str(bindings.parent),
                    "CC=" + os.environ.get("HOSTCC", "cc")], check=True)

    object_tree = str(work / "object-tree.o")
    subprocess.run(shlex.split(os.environ.get("HOSTCXX", "c++")) +
                   ["-std=gnu++17", "-Wall", "-Wextra", "-Werror", "-fno-exceptions",
                    "-fno-rtti", "-ffunction-sections", "-fdata-sections", "-Iinclude",
                    "-c", "lib/aes/object_tree.cpp",
                    "-o", object_tree], check=True)

    resource_fix = str(work / "resource-fix.o")
    subprocess.run(shlex.split(os.environ.get("HOSTCXX", "c++")) +
                   ["-std=gnu++17", "-Wall", "-Wextra", "-Werror", "-fno-exceptions",
                    "-fno-rtti", "-Iinclude", "-c", "aes/shared/gemrcfix.cpp",
                    "-o", resource_fix], check=True)

    resource_parser = str(work / "resource-parser.o")
    subprocess.run(shlex.split(os.environ.get("HOSTCC", "cc")) +
                   ["-std=gnu90", "-ffunction-sections", "-fdata-sections", "-DLIBAES_CONTEXTS",
                    "-I" + temp, "-Iinclude", "-Iaes", "-Iaes/shared", "-Ilib/aes", "-Ilib/ldso",
                    '-DAES_RSC_BINDINGS="resource_bindings.h"', "-c", "aes/shared/rsload_portable.c",
                    "-o", resource_parser], check=True)

    subprocess.run(shlex.split(os.environ.get("HOSTCXX", "c++")) +
                   ["-std=gnu++17", "-Wall", "-Wextra", "-Werror", "-Iinclude",
                    resource_fix, resource_parser, "tests/cuis/classic_rcfix.cpp", "-Wl,--gc-sections",
                    "-o", str(work / "classic-rcfix")], check=True)
    subprocess.run([str(work / "classic-rcfix")], check=True)

    def compile_native(command):
        if "lib/aes/objects.c" in command:
            command.append(object_tree)
        if any("_BINDINGS=" in str(arg) for arg in command) or any(str(arg).startswith("lib/aes/") and str(arg).endswith(".c") for arg in command):
            command += ["-DLIBAES_CONTEXTS"]
        if any(str(arg).startswith("lib/aes/") and str(arg).endswith(".c") for arg in command):
            command += ["-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", str(bindings)]
        if "lib/aes/desktop.c" in command:
            if "tests/cuis/application.c" in command:
                command += ["-DTEST_WITH_WINDOW_BACKING"]
            if "lib/aes/draw.c" in command:
                command += ["-DTEST_WITH_AES_DRAW"]
            command += ["tests/cuis/headless_vdi_stub.c"]
        subprocess.run(command, check=True)

    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-DLIBAES_CONTEXTS", "-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "tests/cuis/format_context.c", "util/string.c", "util/doprintf.c",
                "-o", str(work / "format-context")]
    compile_native(command)
    subprocess.run([str(work / "format-context")], check=True)
    subprocess.run([sys.executable, "tools/test-libaes-state.py"], check=True)

    geometry = shlex.split(os.environ.get("HOSTCC", "cc"))
    geometry += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-I" + temp,
                 "-Iinclude", "-Iaes", "-Iaes/shared", "tests/cuis/graph_geometry.c",
                 "aes/shared/gemgraphutil.c", "-o", str(work / "graph-geometry")]
    subprocess.run(geometry, check=True)
    subprocess.run([str(work / "graph-geometry")], check=True)
    for order in (0, 1):
        command = shlex.split(os.environ.get("HOSTCC", "cc"))
        command += ["-std=gnu90", "-Wall", "-Wextra", "-Werror", "-I" + temp, "-Iinclude",
                    "-Iaes/shared", "-DVDI_HEADER_FIRST=" + str(order), "tests/cuis/header_compat.c", "-o", str(work / "headers")]
        compile_native(command)
        subprocess.run([str(work / "headers")], check=True)
    subprocess.run(shlex.split(os.environ.get("HOSTCC", "cc")) + ["-DMFORM_RSC", "tools/erd.c", "-o", str(work / "mrd")], check=True)
    subprocess.run([str(work / "mrd"), "-pmform", "aes/mform", str(work / "mforms")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-I" + temp, "-Iinclude", "-Ilib/aes", "-Iaes", "-Iaes/shared",
                "-include", "gem.h", "tests/cuis/graphics.c", "lib/aes/graphics.c", "lib/aes/gemwindows.c",
                "lib/aes/layout.c", str(work / "mforms.c"),
                "-o", str(work / "graphics")]
    compile_native(command)
    subprocess.run([str(work / "graphics")], check=True)
    session_config = work / "sessions.config"
    hosted = kconfiglib.Kconfig(warn_to_stderr=False)
    hosted.load_config("configs/pc-x86_64-desktop-tests_defconfig")
    hosted.syms["CONF_WITH_X86_64_MEMTEST"].set_value(2)
    hosted_cuis = work / "hosted-cuis"
    hosted_cuis.mkdir()
    for surfaces in (True, False):
        hosted.syms["CONF_WITH_CDIS_SURFACES"].set_value(2 if surfaces else 0)
        assert hosted.syms["CONF_WITH_CUIS"].str_value == "y"
        assert hosted.syms["CONF_WITH_CDIS_SURFACES"].str_value == ("y" if surfaces else "n")
        assert hosted.syms["CONF_WITH_AES_OPAQUE_MOVES"].str_value == ("y" if surfaces else "n")
        hosted.write_config(str(session_config))
        subprocess.run([sys.executable, "tools/genconfig.py", "--kconfig", "Kconfig",
                        "--config", str(session_config), "--header", str(hosted_cuis / "autoconf.h"),
                        "--makefile", str(hosted_cuis / "auto.conf")], check=True)
        command = shlex.split(os.environ.get("HOSTCC", "cc"))
        command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-ffunction-sections", "-fdata-sections", "-fno-builtin",
                    "-I" + str(hosted_cuis), "-Iinclude/arch/x86_64", "-Iinclude", "-Ibdos",
                    "-Iaes", "-Iaes/shared", "tests/cuis/session.c", "aes/cuis_region.c",
                    "aes/shared/gemframegeom.c", "bios/screen_mode.c"]
        if surfaces:
            command += ["bdos/cdis_compose.c", "bios/cdis_cursor.c"]
        command += ["-Wl,--gc-sections", "-o", str(work / "sessions")]
        compile_native(command)
        subprocess.run([str(work / "sessions")], check=True)
    # Compile the real loader, termination, scheduler and close wrapper. Use the
    # hosted setjmp ABI so an injected disk longjmp also works under ASan.
    rollback = work / "deferred-rollback"
    rollback.mkdir()
    native = kconfiglib.Kconfig(warn_to_stderr=False)
    native.load_config("configs/pc-x86_64_defconfig")
    native.load_config("tools/hosted-legacy-profile.config", replace=False)
    native.syms["CONF_WITH_ELF_SHARED"].set_value(2)
    native.syms["CONF_WITH_LIBAES"].set_value(2)
    native.syms["CONF_WITH_XFS"].set_value(2)
    assert native.syms["CONF_WITH_CUIS"].str_value == "y"
    # These fixtures mock physical stacks; real stack-address assertions run
    # in the QEMU memtest, not on the host process's stack.
    native.syms["CONF_WITH_X86_64_MEMTEST"].set_value(0)
    # This fixture models the ordinary native loader and deferred teardown;
    # executable interpreter dispatch has its own parser/boot fixtures.
    native.syms["CONF_WITH_BINFMT"].set_value(0)
    # Like binfmt, Pexec(200) is outside this launcher-rollback fixture.
    native.syms["CONF_WITH_EXEC_REPLACE"].set_value(0)
    native.write_config(str(rollback / "config"))
    subprocess.run([sys.executable, "tools/genconfig.py", "--kconfig", "Kconfig",
                    "--config", str(rollback / "config"), "--header",
                    str(rollback / "autoconf.h"), "--makefile", str(rollback / "auto.conf")],
                   check=True)
    (rollback / "setjmp.h").write_text("#include <setjmp.h>\n")
    # country.h includes this generated header; the keymap fixture installs
    # its own active maps and must also build before the first kernel make.
    (rollback / "i18nconf.h").write_text("/* Host fixture supplies its own keyboard maps. */\n")
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-Wno-unused-parameter", "-Wno-unused-variable", "-Wno-cast-function-type", "-Wno-clobbered",
                "-fno-pie", "-no-pie", "-ffunction-sections", "-fdata-sections",
                "-Iinclude/arch/x86_64", "-iquote", str(rollback), "-iquote", "include", "-iquote", "include/arch/x86_64", "-iquote", "bdos", "-iquote", "fs",
                "bdos/proc.c", "bdos/pgmfile.c", "bdos/kfile.c", "tests/cuis/close_model.c", "bdos/kowner.c", "tests/kowner_model.c", "-Wl,--gc-sections"]
    for test in ("deferred_rollback", "deferred_exit"):
        subprocess.run(command + ["tests/cuis/" + test + ".c", "-o", str(rollback / test)], check=True)
        subprocess.run([str(rollback / test)], check=True)
    subprocess.run([arg for arg in command if arg not in ("bdos/proc.c", "bdos/pgmfile.c", "bdos/kfile.c", "tests/cuis/close_model.c")] + ["tests/cuis/deferred_reference.c", "-o", str(rollback / "deferred_reference")], check=True)
    subprocess.run([str(rollback / "deferred_reference")], check=True)
    subprocess.run([arg for arg in command if arg not in ("bdos/proc.c", "bdos/pgmfile.c", "bdos/kfile.c", "tests/cuis/close_model.c")] + ["tests/cuis/deferred_spawn.c", "-o", str(rollback / "deferred_spawn")], check=True)
    subprocess.run([str(rollback / "deferred_spawn")], check=True)
    unwind_command = [arg for arg in command if arg not in ("bdos/proc.c", "bdos/pgmfile.c", "bdos/kfile.c", "tests/cuis/close_model.c")]
    subprocess.run(unwind_command + ["bdos/sched_lifetime.c", "tests/cuis/scheduler_publication.c", "tests/cuis/scheduler_context.S", "-o", str(rollback / "scheduler-publication")], check=True)
    subprocess.run([str(rollback / "scheduler-publication")], check=True)
    subprocess.run(unwind_command + ["tests/cuis/close_model.c", "tests/cuis/exit_unwind.c", "-o", str(rollback / "exit-unwind")], check=True)
    subprocess.run([str(rollback / "exit-unwind")], check=True)
    subprocess.run(unwind_command + ["tests/cuis/startup_unwind.c", "-o", str(rollback / "startup-unwind")], check=True)
    subprocess.run([str(rollback / "startup-unwind")], check=True)
    noncuis = work / "noncuis-cleanup"
    noncuis.mkdir()
    plain = kconfiglib.Kconfig("tools/hosted-Kconfig", warn_to_stderr=False)
    plain.load_config("configs/pc-x86_64_defconfig")
    plain.load_config("tools/hosted-legacy-profile.config", replace=False)
    assert plain.syms["CONF_WITH_PROCMEM"].str_value == "y"
    assert plain.syms["CONF_WITH_CUIS"].str_value == "n"
    plain.write_config(str(noncuis / "config"))
    subprocess.run([sys.executable, "tools/genconfig.py", "--kconfig", "tools/hosted-Kconfig",
                    "--config", str(noncuis / "config"), "--header", str(noncuis / "autoconf.h"),
                    "--makefile", str(noncuis / "auto.conf")], check=True)
    (noncuis / "setjmp.h").write_text("#include <setjmp.h>\n")
    (noncuis / "i18nconf.h").write_text("/* Host fixture. */\n")
    plain_command = [str(noncuis) if arg == str(rollback) else arg for arg in command]
    subprocess.run([arg for arg in plain_command if arg != "tests/cuis/close_model.c"] + ["bdos/fsclose.c", "bdos/fshand.c", "bdos/fsmain.c", "tests/cuis/noncuis_cleanup.c", "-o", str(noncuis / "test")], check=True)
    subprocess.run([str(noncuis / "test")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Werror", "-fno-builtin",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-iquote", str(rollback), "-iquote", "include", "-iquote", "include/arch/x86_64",
                "-iquote", "include/machine/pc-x86_64", "-iquote", "bios", "-iquote", "bdos",
                "tests/cuis/keymap.c", "-o", str(rollback / "keymap")]
    compile_native(command)
    subprocess.run([str(rollback / "keymap")], check=True)
    # Generate the desktop headers privately as well: these tests run before
    # a kernel build, and must not pick up stale generated resource headers.
    for kind, source, prefix in (("DESK_RSC", "desk/desktop", "desk_rsc"),
                                 ("ICON_RSC", "desk/icon", "icons")):
        generator = work / (prefix + "-generator")
        subprocess.run(shlex.split(os.environ.get("HOSTCC", "cc")) +
                       ["-D" + kind, "tools/erd.c", "-o", str(generator)], check=True)
        subprocess.run([str(generator), "-pdesk" if kind == "DESK_RSC" else "-picon",
                        source, str(work / prefix)], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-iquote", str(rollback), "-iquote", temp, "-iquote", "include",
                "-iquote", "desk", "-iquote", "aes", "-iquote", "aes/shared",
                "-iquote", "include/arch/x86_64", "tests/x32_desktop/refresh.c", "desk/deskrefresh.c",
                "-o", str(work / "desktop-refresh")]
    compile_native(command)
    subprocess.run([str(work / "desktop-refresh")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror",
                "-fno-builtin", "-I" + temp, "-Iinclude", "-Iaes", "-Iaes/shared",
                "-DLIBAES_OBJECT_HOST_TEST", "tests/cuis/objects.c",
                "lib/aes/objects.c", "aes/shared/gemobjtree.c", "aes/shared/gemobjbounds.c", "-o", str(work / "objects")]
    compile_native(command)
    subprocess.run([str(work / "objects")], check=True)
    subprocess.run(shlex.split(os.environ.get("HOSTCXX", "c++")) +
                   ["-std=gnu++17", "-Wall", "-Wextra", "-Werror", "-Iinclude",
                    object_tree, "tests/cuis/classic_offset.cpp",
                    "-o", str(work / "classic-offset")], check=True)
    subprocess.run([str(work / "classic-offset")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-pthread", "-I" + temp, "-Iinclude", "tests/cuis/app_context.c",
                "lib/aes/application.c", "lib/aes/session.c", "lib/aes/lifecycle.c",
                "-o", str(work / "app-context")]
    compile_native(command)
    subprocess.run([str(work / "app-context")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror",
                # Scalar GEM pointer halves require 32-bit fixture addresses.
                "-fno-pie", "-no-pie", "-fno-builtin", "-I" + temp, "-Iinclude", "-Ilib/aes", "-Iaes/shared",
                "-DAES_FRAME_TEMPLATE", "aes/shared/gemframe.c", "aes/shared/gemslidegeom.c", "tests/cuis/application.c", "lib/aes/application.c", "lib/aes/lifecycle.c", "lib/aes/children.c", "lib/aes/events.c", "lib/aes/session.c", "lib/aes/gemwindows.c", "lib/aes/window_settings.c", "lib/aes/desktop.c", "aes/shared/gemframegeom.c", "aes/shared/gemmovegeom.c", "aes/shared/gemsizegeom.c",
                "-o", str(work / "application")]
    compile_native(command)
    subprocess.run([str(work / "application")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Ilib/aes", "tests/cuis/lifecycle.c",
                "lib/aes/lifecycle.c", "-o", str(work / "lifecycle")]
    compile_native(command)
    subprocess.run([str(work / "lifecycle")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Iaes/shared", "tests/cuis/popup_track.c",
                "aes/shared/gemmenupopup.c", "lib/aes/objects.c", "aes/shared/gemobjtree.c",
                "aes/shared/gemobjbounds.c", "-DLIBAES_OBJECT_HOST_TEST", "-o", str(work / "popup-track")]
    compile_native(command)
    subprocess.run([str(work / "popup-track")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Iaes/shared", "tests/cuis/menu_bar.c",
                "aes/shared/gemmenubar.c", "-o", str(work / "menu-bar")]
    compile_native(command)
    subprocess.run([str(work / "menu-bar")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Iaes/shared", "tests/cuis/frame_geometry.c",
                "aes/shared/gemframegeom.c", "-o", str(work / "frame-geometry")]
    compile_native(command)
    subprocess.run([str(work / "frame-geometry")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Iaes/shared", "tests/cuis/move_geometry.c",
                "aes/shared/gemmovegeom.c", "aes/shared/gemsizegeom.c", "aes/shared/gemframegeom.c", "util/rectfunc.c", "-o", str(work / "move-geometry")]
    compile_native(command)
    subprocess.run([str(work / "move-geometry")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Iaes/shared", "tests/cuis/size_geometry.c",
                "aes/shared/gemsizegeom.c", "aes/shared/gemframegeom.c", "-o", str(work / "size-geometry")]
    compile_native(command)
    subprocess.run([str(work / "size-geometry")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Iaes/shared", "-DAES_FRAME_TEMPLATE", "tests/cuis/frame_tree.c",
                "aes/shared/gemframe.c", "-o", str(work / "frame-tree")]
    compile_native(command)
    subprocess.run([str(work / "frame-tree")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Iaes/shared", "-DAES_FRAME_TEMPLATE", "tests/cuis/slide_geometry.c",
                "aes/shared/gemframe.c", "aes/shared/gemslidegeom.c", "util/rectfunc.c", "-o", str(work / "slide-geometry")]
    compile_native(command)
    subprocess.run([str(work / "slide-geometry")], check=True)
    fixture = work / "GEMTEST.RSC"
    subprocess.run([sys.executable, "tools/make-cuis-resource.py", str(fixture)], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-ffunction-sections", "-fdata-sections", "-I" + temp, "-Iinclude", "-Iaes", "-Iaes/shared", "-Ilib/aes", "-Ilib/ldso",
                '-DAES_RSC_BINDINGS="resource_bindings.h"', "-Dgetauxval=aes_test_getauxval", "-Dgetenv=aes_test_getenv", "-Dsprintf=aes_resource_test_sprintf",
                "tests/cuis/resources.c", "tests/cuis/gem_resources.c", "lib/aes/resources.c", "lib/aes/startup.c", "aes/shared/rsload_portable.c",
                "aes/shared/gemrsaddr.c", resource_fix, "aes/shared/gemlayout.c", "util/string.c", "-Wl,--gc-sections", "-o", str(work / "resources")]
    compile_native(command)
    subprocess.run([str(work / "resources"), str(fixture), "aes/gem.rsc"], check=True)
    # These resource IDs/data are generated, and a clean checkout has neither
    # gem_rsc.h nor gem_rsc.c. Generate private host fixtures from the source RSC.
    subprocess.run(shlex.split(os.environ.get("HOSTCC", "cc")) +
                   ["-DGEM_RSC", "tools/erd.c", "-o", str(work / "grd")], check=True)
    subprocess.run([str(work / "grd"), "aes/gem", str(work / "gem_rsc")], check=True)
    (work / "i18nconf.h").write_text("/* Host selector uses untranslated resources. */\n")
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-fno-pie", "-no-pie", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-I" + temp, "-Iinclude", "-Iinclude/arch/x86_64", "-Iaes", "-Iaes/shared", "-Ilib/aes", "-Ilib/ldso",
                '-DAES_SHELL_BINDINGS="shell_bindings.h"', "tests/cuis/shell.c", "lib/aes/directory_alias.c", "lib/aes/shell.c", "lib/aes/startup.c", "lib/aes/lifecycle.c", "lib/aes/shell_arguments.c", "lib/aes/children.c", "lib/aes/resources.c", "lib/ldso/launch.c",
                "aes/shared/gemshquery.c", "util/optimize.c", "util/miscutil.c", "util/string.c", "util/doprintf.c",
                "-o", str(work / "shell")]
    compile_native(command)
    subprocess.run([str(work / "shell")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Iaes", "-Iaes/shared", "-Ilib/aes",
                "tests/cuis/shell_buffer.c", "lib/aes/shell_buffer.c", "-o", str(work / "shell-buffer")]
    compile_native(command)
    subprocess.run([str(work / "shell-buffer")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Ilib/aes",
                "tests/cuis/shell_metadata.c", "lib/aes/shell_metadata.c", "-o", str(work / "shell-metadata")]
    compile_native(command)
    subprocess.run([str(work / "shell-metadata")], check=True)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + temp, "-Iinclude", "-Iinclude/arch/x86_64", "-Iaes", "-Iaes/shared", "-Ilib/aes",
                "-DAES_RESOURCE_FSEL", "-DAES_RESOURCE_STRINGS_LOCAL", '-DAES_FSEL_BINDINGS="fsel_bindings.h"',
                '-DAES_EDIT_BINDINGS="edit_bindings.h"', "tests/cuis/file_selector.c", "lib/aes/directory_alias.c", "lib/aes/fsel.c",
                "aes/shared/gemfslib.c", str(work / "gem_rsc.c"), "aes/shared/gemlayout.c",
                "aes/shared/gemobjtree.c", "aes/shared/gemobjbounds.c", "aes/shared/gemobjwalk.c", "aes/shared/gemedit.c",
                "util/rectfunc.c", "util/doprintf.c", "util/optimize.c", "util/miscutil.c", "util/string.c", "-ffunction-sections", "-fdata-sections",
                "-Wl,--gc-sections", "-o", str(work / "file-selector")]
    compile_native(command)
    subprocess.run([str(work / "file-selector")], check=True)
    shared_draw = []
    for name in ("gemrender", "gemrender_graphics", "gemgraphutil", "gemicon", "gemcicon", "gemobjbounds"):
        target = str(work / (name + ".o"))
        command = shlex.split(os.environ.get("HOSTCC", "cc"))
        command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                    "-I" + temp, "-Iinclude", "-Ilib/aes", "-Iaes", "-Iaes/shared",
                    '-DAES_RENDER_BINDINGS="render_bindings.h"',
                    "-ffunction-sections", "-fdata-sections", "-c", "aes/shared/" + name + ".c", "-o", target]
        compile_native(command)
        shared_draw.append(target)
    command = shlex.split(os.environ.get("HOSTCC", "cc"))
    draw_config = work / "draw-config"
    draw_config.mkdir()
    legacy_header = (work / "autoconf.h").read_text()
    disabled_preview = "#define CONF_WITH_AES_OPAQUE_MOVES 0"
    assert disabled_preview in legacy_header
    (draw_config / "autoconf.h").write_text(legacy_header.replace(
        disabled_preview, "#define CONF_WITH_AES_OPAQUE_MOVES 1"))
    command += ["-std=gnu90", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                "-I" + str(draw_config), "-I" + temp, "-Iinclude", "-Iaes", "-Iaes/shared", "-Ilib/aes", "-Ilib/ldso", "-DAES_FRAME_TEMPLATE", "tests/cuis/object_draw.c", "tests/cuis/box_animations.c",
                "tests/cuis/mono_objects.c", "tests/cuis/colour_objects.c", "tests/cuis/three_d.c", "tests/cuis/menu_items.c", "tests/cuis/popup_menu.c", "tests/cuis/gem_menubar.c", "lib/aes/menus.c", "lib/aes/popup.c", "lib/aes/menubar.c", "aes/shared/gemmenubar.c", "aes/shared/gemmenupopup.c", "aes/shared/gemmenuchange.c", "tests/cuis/gem_layout.c", "tests/cuis/form_keys.c", "tests/cuis/gem_buttons.c", "tests/cuis/gem_forms.c", "lib/aes/resources.c", "lib/aes/forms.c", "lib/aes/alerts.c", "aes/shared/gemformdo.c", "aes/shared/gemalert.c", str(work / "gem_rsc.c"), "aes/shared/gemformerror.c", "lib/aes/formbutton.c", "aes/shared/gemformbutton.c", "aes/shared/gemwatch.c", "lib/aes/formkeys.c", "aes/shared/gemformkey.c", "lib/aes/frames.c", "lib/aes/desktop.c", "aes/shared/gemslidegeom.c", "aes/shared/gemframe.c", "aes/shared/gemframegeom.c", "lib/aes/layout.c", "aes/shared/gemlayout.c", "lib/aes/draw.c", "lib/aes/windows.c", "lib/aes/animations.c", "lib/aes/tracking.c", "aes/shared/gemgrtrack.c", "aes/shared/gemmovegeom.c", "aes/shared/gemsizegeom.c", "aes/shared/gemedit.c", "aes/shared/gemformanim.c", "lib/aes/objects.c", "aes/shared/gemobjtree.c", "aes/shared/gemobjwalk.c", *shared_draw, "util/string.c", "util/string_helpers.c", "util/rectfunc.c",
                '-DOB_WALK_COORD=LONG', '-DAES_RESOURCE_FORMS_ONLY', '-DAES_RESOURCE_STRINGS_LOCAL', '-DAES_MENU_BINDINGS="menu_bindings.h"', '-DAES_MODAL_BINDINGS="modal_bindings.h"', '-DAES_ALERT_BINDINGS="alert_bindings.h"', '-DAES_ERROR_BINDINGS="error_bindings.h"', '-DAES_EDIT_BINDINGS="edit_bindings.h"', '-DAES_ANIM_BINDINGS="anim_bindings.h"', '-DAES_GRTRACK_BINDINGS="track_bindings.h"', '-DAES_FORM_BINDINGS="form_bindings.h"', '-DAES_FORMKEY_BINDINGS="formkey_bindings.h"', "-Dsprintf=aes_draw_test_sprintf", "-ffunction-sections", "-fdata-sections",
                "-Wl,--gc-sections,--wrap=ob_offset", "-o", str(work / "draw")]
    compile_native(command)
    subprocess.run([str(work / "draw")], check=True)
print("CUIS sessions/streams/events, GEM API/object contracts and Kconfig tests passed.")
