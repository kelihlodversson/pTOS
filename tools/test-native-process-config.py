#!/usr/bin/env python3
"""Check native feature defaults and refusal profiles through actual Kconfig."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import kconfiglib

root = Path(__file__).resolve().parents[1]
os.chdir(root)
os.environ['CONFIG_'] = ''

def load(preset):
    config = kconfiglib.Kconfig(warn_to_stderr=False)
    config.load_config(str(preset))
    assert not [name for name, _ in config.missing_syms if not name.startswith("#")]
    return config

def enabled(config, name):
    return config.syms[name].str_value == 'y'

def expect(config, **expected):
    for name, wanted in expected.items():
        assert enabled(config, 'CONF_WITH_' + name) == wanted, (name, wanted)
    assert not config.warnings, config.warnings

presets = sorted((root / 'configs').glob('*_defconfig'))
built_in = ('CONF_WITH_USER_ASPACE', 'CONF_WITH_PROCESS_FILES', 'CONF_WITH_XFS',
            'CONF_WITH_FPOLL_TIME64', 'CONF_WITH_FPIPE')
for preset in presets:
    config = load(preset)
    on = lambda name: enabled(config, name)
    assert not any(name in config.syms for name in built_in), preset
    assert on('CONF_WITH_CLI') and on('CONF_WITH_ELF_LOADER'), preset
    assert 'CONF_WITH_AES' not in config.syms and 'CONF_EXTERNAL_CLI' not in config.syms
    if not on('ARCH_X86_64'):
        assert on('CONF_WITH_PROCESS_ASPACES') and on('CONF_WITH_HIGHER_HALF'), preset
    if on('ARCH_ARM'):
        assert on('CONF_WITH_ARM_PMMU'), preset
    if on('MACHINE_VIRT_M68K'):
        assert on('CONF_REQUIRE_PMMU'), preset
    exec_replace = on('CONF_WITH_ELF_LOADER')
    can_fork = on('ARCH_X86_64') or on('CPU_ARMV7') or (
        on('ARCH_M68K_CLASSIC') and not on('CONF_WITH_MFASTCALL') and
        not on('CONF_M68K_ROM_WINDOW'))
    can_preempt = on('ARCH_X86_64') or on('CPU_ARMV7') or (
        on('ARCH_M68K_CLASSIC') and not on('CONF_WITH_MFASTCALL') and
        (on('MACHINE_VIRT_M68K') or on('CONF_M68K_ROM_WINDOW_040')))
    try:
        expect(config, MULTITHREADING=True,
               EXEC_REPLACE=exec_replace, FORK=exec_replace and can_fork,
               PREEMPTION=can_preempt, IRQ_RESTART=can_preempt,
               PRIVATE_CLONE=True)
    except AssertionError as error:
        raise AssertionError(preset.name, *error.args) from error

# User settings cannot disable the MMU, native scheduler or exec replacement.
for preset in presets:
    config = load(preset)
    for symbol in ('CONF_WITH_ARM_PMMU', 'CONF_REQUIRE_PMMU', 'CONF_ATARI_HIGHER_HALF',
                   'CONF_AMIGA_HIGHER_HALF', 'CONF_WITH_PROCESS_ASPACES',
                   'CONF_WITH_MULTITHREADING', 'CONF_WITH_EXEC_REPLACE'):
        config.syms[symbol].set_value(0)
    assert enabled(config, 'CONF_WITH_MULTITHREADING'), preset
    assert enabled(config, 'CONF_WITH_EXEC_REPLACE'), preset
    assert not any(node.prompt for node in config.syms['CONF_WITH_MULTITHREADING'].nodes)
    if not enabled(config, 'ARCH_X86_64'):
        assert enabled(config, 'CONF_WITH_HIGHER_HALF'), preset

with tempfile.TemporaryDirectory() as temp:
    tmp = Path(temp)
    old = tmp / 'config'
    files = [tmp / 'autoconf.h', tmp / 'auto.conf']
    generate = [sys.executable, 'tools/genconfig.py', '--config', str(old),
                '--header', str(files[0]), '--makefile', str(files[1])]
    olddefconfig = ['make', 'PYTHON=' + sys.executable, 'KCONFIG_CONFIG=' + str(old),
                    'olddefconfig']

    # The former scheduler-free configuration must link the ELF memtest helper.
    old.write_text(Path('configs/pc-x86_64_defconfig').read_text() +
                   '\n# CONF_WITH_MULTITHREADING is not set\n'
                   'CONF_WITH_ELF_SHARED=y\nCONF_WITH_X86_64_MEMTEST=y\n')
    subprocess.run(generate, check=True, capture_output=True)
    header = files[0].read_text().splitlines()
    for symbol in ('CONF_WITH_MULTITHREADING', 'CONF_WITH_ELF_SHARED', 'CONF_WITH_X86_64_MEMTEST'):
        assert f'#define {symbol} 1' in header
    subprocess.run(olddefconfig, check=True, capture_output=True)
    assert 'CONF_WITH_MULTITHREADING=y' in old.read_text().splitlines()
    for path in files:
        path.unlink()

    # Building or updating a saved ColdFire config must not select the Atari ROM.
    old.write_text('MACHINE_FIREBEE=y\nTARGET_SREC=y\n')
    for command in (generate, olddefconfig):
        result = subprocess.run(command, capture_output=True, text=True)
        assert result.returncode and 'MACHINE_FIREBEE' in result.stderr, result
        assert 'MACHINE_FIREBEE=y' in old.read_text() and not any(p.exists() for p in files)

config = load('configs/virt-m68k-aspace_defconfig')
# The native ELF loader is mandatory, including for a saved PRG-only profile.
assert not config.syms['CONF_WITH_ELF_LOADER'].nodes[0].prompt
assert 'CONF_WITH_PRG_LOADER' not in config.syms
expect(config, ELF_LOADER=True, CLI=True)
config.syms['CONF_WITH_FORK'].set_value(0)
config.syms['CONF_WITH_PRIVATE_CLONE_TEST'].set_value(2)
expect(config, PRIVATE_CLONE=True, FORK=False, EXEC_REPLACEMENT_TEST=False)
config.syms['CONF_WITH_PREEMPTION'].set_value(0)
config.syms['CONF_WITH_IRQ_RESTART_TEST'].set_value(2)
expect(config, PREEMPTION=False, IRQ_RESTART_TEST=True, IRQ_RESTART=True)

for preset in ('falcon-aspace040', 'amiga-aspace040'):
    config = load(f'configs/{preset}_defconfig')
    config.syms['CONF_WITH_MFASTCALL'].set_value(0)
    expect(config, MULTITHREADING=True, PREEMPTION=True, PRIVATE_CLONE=True, FORK=False)
    config.syms['CONF_WITH_MFASTCALL'].set_value(2)
    expect(config, MULTITHREADING=True, PREEMPTION=False, PRIVATE_CLONE=True, FORK=False)

print(f'{len(presets)} defconfigs and native policy, loader, eager/ROM and refusal variants: PASS')
