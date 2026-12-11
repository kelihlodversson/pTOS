#!/usr/bin/env python3
"""Verify that a private clone inherits captured lazy reservation authority."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import kconfiglib

ROOT = Path(__file__).resolve().parents[1]
os.chdir(ROOT)
os.environ['CONFIG_'] = ''
with tempfile.TemporaryDirectory(prefix='ptos-phase6-') as directory:
    work = Path(directory)
    (work/'setjmp.h').write_text('#include <setjmp.h>\n#ifdef SETJMP_H\n#error kernel jmp_buf selected\n#endif\n')
    cc = shlex.split(os.environ.get('HOSTCC', 'cc'))
    flags = cc + ['-fno-builtin', '-std=gnu90', '-O2', '-Wall', '-Wextra', '-Werror',
                  '-fno-pie', '-no-pie', '-ffunction-sections', '-fdata-sections',
                  '-iquote', str(work), '-iquote', 'include', '-Iinclude/arch/x86_64',
                  '-idirafter', 'include', '-iquote', 'bdos', '-iquote', 'fs']
    config = kconfiglib.Kconfig(warn_to_stderr=False)
    config.load_config('configs/pc-x86_64_defconfig')
    for symbol in ('CONF_WITH_ELF_SHARED', 'CONF_WITH_USER_CALLBACKS', 'CONF_WITH_MMAP'):
        config.syms[symbol].set_value(0)
    for symbol in ('CONF_WITH_X86_64_MEMTEST', 'CONF_WITH_PRIVATE_CLONE_TEST'):
        config.syms[symbol].set_value(2)
    config.write_config(str(work/'config'))
    subprocess.run([sys.executable, 'tools/genconfig.py',
                    '--config', str(work/'config'), '--header', str(work/'autoconf.h'),
                    '--makefile', str(work/'auto.conf')], check=True)
    output = work/'lazy'
    subprocess.run(flags + ['tests/fork_lazy_control.c', 'bdos/kaspace.c',
                   'bdos/kowner.c', 'tests/kowner_model.c', '-Wl,--gc-sections',
                   '-o', str(output)], check=True)
    subprocess.run([str(output)], check=True)
    print('Phase6 lazy production contract: PASS (host model)', flush=True)
