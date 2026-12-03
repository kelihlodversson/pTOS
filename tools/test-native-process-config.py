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
for preset in presets:
    config = load(preset)
    on = lambda name: enabled(config, name)
    assert on('CONF_WITH_USER_ASPACE'), preset
    assert on('CONF_WITH_CLI') and on('CONF_WITH_ELF_LOADER'), preset
    assert 'CONF_WITH_AES' not in config.syms and 'CONF_EXTERNAL_CLI' not in config.syms
    if not on('ARCH_X86_64'):
        assert on('CONF_WITH_PROCESS_ASPACES') and on('CONF_WITH_HIGHER_HALF'), preset
    if on('ARCH_ARM'):
        assert on('CONF_WITH_ARM_PMMU'), preset
    if on('MACHINE_VIRT_M68K'):
        assert on('CONF_REQUIRE_PMMU'), preset
    native = on('CONF_WITH_USER_ASPACE') and (not on('ARCH_ARM') or on('CPU_ARMV7'))
    exec_replace = native and (on('CONF_WITH_ELF_LOADER') or
                               (on('ARCH_M68K_CLASSIC') and on('CONF_WITH_PRG_LOADER')))
    can_fork = on('ARCH_X86_64') or on('CPU_ARMV7') or (
        on('ARCH_M68K_CLASSIC') and not on('CONF_WITH_MFASTCALL') and
        not on('CONF_M68K_ROM_WINDOW'))
    can_preempt = on('ARCH_X86_64') or on('CPU_ARMV7') or (
        on('ARCH_M68K_CLASSIC') and not on('CONF_WITH_MFASTCALL') and
        (on('MACHINE_VIRT_M68K') or on('CONF_M68K_ROM_WINDOW_040')))
    try:
        expect(config, MULTITHREADING=native, PROCESS_FILES=native,
               EXEC_REPLACE=exec_replace, FORK=exec_replace and can_fork,
               PREEMPTION=native and can_preempt, IRQ_RESTART=native and can_preempt,
               PRIVATE_CLONE=exec_replace and can_fork)
    except AssertionError as error:
        raise AssertionError(preset.name, *error.args) from error

# User settings and old saved choices cannot configure a supported kernel flat.
for preset in presets:
    config = load(preset)
    for symbol in ('CONF_WITH_ARM_PMMU', 'CONF_REQUIRE_PMMU', 'CONF_ATARI_HIGHER_HALF',
                   'CONF_AMIGA_HIGHER_HALF', 'CONF_WITH_PROCESS_ASPACES', 'CONF_WITH_USER_ASPACE'):
        config.syms[symbol].set_value(0)
    assert enabled(config, 'CONF_WITH_USER_ASPACE'), preset
    if not enabled(config, 'ARCH_X86_64'):
        assert enabled(config, 'CONF_WITH_HIGHER_HALF'), preset

# Building or updating a saved ColdFire config must not select the Atari ROM.
with tempfile.TemporaryDirectory() as temp:
    tmp = Path(temp)
    old = tmp / 'config'
    old.write_text('MACHINE_FIREBEE=y\nTARGET_SREC=y\n')
    files = [tmp / 'autoconf.h', tmp / 'auto.conf']
    for command in ([sys.executable, 'tools/genconfig.py', '--config', str(old),
                     '--header', str(files[0]), '--makefile', str(files[1])],
                    ['make', 'PYTHON=' + sys.executable, 'KCONFIG_CONFIG=' + str(old),
                     'olddefconfig']):
        result = subprocess.run(command, capture_output=True, text=True)
        assert result.returncode and 'MACHINE_FIREBEE' in result.stderr, result
        assert 'MACHINE_FIREBEE=y' in old.read_text() and not any(p.exists() for p in files)

config = load('configs/virt-m68k-aspace_defconfig')
# The disk shell can run with either m68k loader by itself.
config.syms['CONF_WITH_PRG_LOADER'].set_value(0)
assert enabled(config, 'CONF_WITH_CLI')
config.syms['CONF_WITH_PRG_LOADER'].set_value(2)
config.syms['CONF_WITH_ELF_LOADER'].set_value(0)
config.syms['CONF_WITH_CLI'].set_value(2)
assert enabled(config, 'CONF_WITH_CLI')
expect(config, ELF_LOADER=False, PRG_LOADER=True, EXEC_REPLACE=True,
       FORK=True, PREEMPTION=True)
config.syms['CONF_WITH_PRG_LOADER'].set_value(0)
config.syms['CONF_WITH_EXEC_REPLACEMENT_TEST'].set_value(2)
expect(config, CLI=False, EXEC_REPLACE=False, FORK=False, EXEC_REPLACEMENT_TEST=False)
config.syms['CONF_WITH_PRG_LOADER'].set_value(2)
config.syms['CONF_WITH_EXEC_REPLACE'].set_value(0)
config.syms['CONF_WITH_PRIVATE_CLONE_TEST'].set_value(2)
expect(config, PRIVATE_CLONE=True, FORK=False, EXEC_REPLACEMENT_TEST=False)
config.syms['CONF_WITH_PREEMPTION'].set_value(0)
config.syms['CONF_WITH_IRQ_RESTART_TEST'].set_value(2)
expect(config, PREEMPTION=False, IRQ_RESTART_TEST=True, IRQ_RESTART=True)
config.syms['CONF_WITH_MULTITHREADING'].set_value(0)
expect(config, MULTITHREADING=False, PROCESS_FILES=False, PRIVATE_CLONE=False,
       EXEC_REPLACE=False, FORK=False, PREEMPTION=False, IRQ_RESTART=False)

for preset in ('falcon-aspace040', 'amiga-aspace040'):
    config = load(f'configs/{preset}_defconfig')
    config.syms['CONF_WITH_MFASTCALL'].set_value(0)
    expect(config, MULTITHREADING=True, PREEMPTION=True, PRIVATE_CLONE=False, FORK=False)
    config.syms['CONF_WITH_MFASTCALL'].set_value(2)
    expect(config, MULTITHREADING=True, PREEMPTION=False, PRIVATE_CLONE=False, FORK=False)

print(f'{len(presets)} defconfigs and native policy, loader, eager/ROM and refusal variants: PASS')
