#!/usr/bin/env python3
"""Production SFT close ownership and bounded recovery; disk I/O is injected."""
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
    config=kconfiglib.Kconfig("tools/hosted-Kconfig", warn_to_stderr=False)
    config.load_config('configs/virt-arm-aspace_defconfig')
    config.load_config('tools/hosted-legacy-profile.config', replace=False)
    config.syms['CONF_WITH_XFS'].set_value(2)
    config.write_config(str(work/'config'))
    subprocess.run([sys.executable,'tools/genconfig.py','--kconfig','tools/hosted-Kconfig','--config',str(work/'config'),
                    '--header',str(work/'autoconf.h'),'--makefile',str(work/'auto.conf')],check=True)
    (work/'setjmp.h').write_text('#include <setjmp.h>\n'
        '#ifdef SETJMP_H\n#error kernel jmp_buf selected for hosted libc unwind\n#endif\n')
    cc=shlex.split(os.environ.get('HOSTCC','cc'))
    flags=cc+['-fno-builtin','-std=gnu90','-O2','-Wall','-Wextra','-Werror','-fno-pie','-no-pie',
        '-ffunction-sections','-fdata-sections','-iquote',str(work),'-iquote','include',
        '-Iinclude/arch/x86_64','-iquote','bdos','-iquote','fs']
    subprocess.run(flags+['tests/fs_close.c','bdos/fsclose.c','bdos/fsopnclo.c','bdos/fshand.c','bdos/fsmain.c','-Wl,--gc-sections','-o',str(work/'close')],check=True)
    subprocess.run([str(work/'close')],check=True)

    reference = flags+['tests/fs_reference.c','bdos/fsclose.c','bdos/fsopnclo.c',
        'bdos/fshand.c','bdos/fsmain.c','fs/xfs_namespace.c','fs/volumefs.c','fs/vfat_name.c','fs/xfs.c','tests/xfs_host_services.c','fs/vfs_encoding.c','bdos/fcbname.c','-Wl,--gc-sections','-o',str(work/'reference')]
    subprocess.run(reference,check=True)
    subprocess.run([str(work/'reference')],check=True)

    config.syms['CONF_WITH_MULTITHREADING'].set_value(2)
    config.write_config(str(work/'config'))
    subprocess.run([sys.executable,'tools/genconfig.py','--kconfig','tools/hosted-Kconfig','--config',str(work/'config'),
                    '--header',str(work/'autoconf.h'),'--makefile',str(work/'auto.conf')],check=True)
    subprocess.run(reference,check=True)
    subprocess.run([str(work/'reference')],check=True)

    subprocess.run(flags+['tests/fs_close_rights.c','bdos/fsclose.c','bdos/fsopnclo.c',
        'bdos/fshand.c','bdos/fsmain.c','-Wl,--gc-sections','-o',str(work/'rights')],check=True)
    subprocess.run([str(work/'rights')],check=True)

    subprocess.run(flags+['tests/fs_close_shutdown.c','bdos/xsync.c','bdos/fsclose.c','bdos/fsopnclo.c',
        'bdos/fshand.c','bdos/fsmain.c','-Wl,--gc-sections','-o',str(work/'shutdown')],check=True)
    subprocess.run([str(work/'shutdown')],check=True)
