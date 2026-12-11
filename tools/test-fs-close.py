#!/usr/bin/env python3
"""Exercise native file-owner shutdown and sync with injected disk errors."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import kconfiglib
ROOT=Path(__file__).resolve().parents[1]
os.chdir(ROOT)
os.environ['CONFIG_']=''
with tempfile.TemporaryDirectory(prefix='ptos-close-') as directory:
    work=Path(directory)
    config=kconfiglib.Kconfig(warn_to_stderr=False)
    config.load_config('configs/virt-arm-aspace_defconfig')
    config.write_config(str(work/'config'))
    subprocess.run([sys.executable,'tools/genconfig.py','--kconfig','tools/hosted-Kconfig','--config',str(work/'config'),
                    '--header',str(work/'autoconf.h'),'--makefile',str(work/'auto.conf')],check=True)
    (work/'setjmp.h').write_text('#include <setjmp.h>\n'
        '#ifdef SETJMP_H\n#error kernel jmp_buf selected for hosted libc unwind\n#endif\n')
    cc=shlex.split(os.environ.get('HOSTCC','cc'))
    flags=cc+['-fno-builtin','-std=gnu90','-O2','-Wall','-Wextra','-Werror','-fno-pie','-no-pie',
        '-ffunction-sections','-fdata-sections','-iquote',str(work),'-iquote','include',
        '-Iinclude/arch/x86_64','-iquote','bdos','-iquote','fs']
    subprocess.run(flags+['tests/fs_close_shutdown.c','bdos/xsync.c','bdos/fsclose.c','bdos/fsopnclo.c',
        'bdos/fshand.c','bdos/fsmain.c','-Wl,--gc-sections','-o',str(work/'shutdown')],check=True)
    subprocess.run([str(work/'shutdown')],check=True)
