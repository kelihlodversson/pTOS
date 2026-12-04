#!/usr/bin/env python3
#
# run-hatari-tests.py - run the regression tests (runtests.tos on test-hd.img)
#                       under Hatari and say whether they passed
#
# Copyright (C) 2026 The pTOS development team.
#
# This file is distributed under the GPL, version 2 or at your
# option any later version.  See doc/license.txt for details.
#
# Usage: run-hatari-tests.py --tos IMAGE --disk test-hd.img --mode MODE
#                            [--timeout SEC]
#
#   --tos IMAGE   the pTOS ROM image (ptos512k.img, ...)
#   --disk FILE   the test disk made by "make test-hd"
#   --mode MODE   low, med or high: an STE with 4 MB (an ST for a ROM of TOS 1.4
#                 or older, the 192 KB image) in that ST screen mode;
#                 f030a: the Falcon of f030 for the image with an address
#                 space for every process (falcon-aspace, #727), which has no
#                 desktop and no VDI: the disk is the one of "make
#                 test-hd-shell", whose shell is the test harness, so the
#                 tests start by themselves, and the two blitter suites are
#                 not expected;
#                 f040a and tt040a: the same for the image with the 68040 MMU
#                 (falcon-aspace040, #728), on a Falcon and on a TT (without
#                 TT-RAM, which the 68040 tree does not map);
#                 tta: a TT with a 68030, 10 MB of ST-RAM and 32 MB of TT-RAM,
#                 32-bit addressing, for the same image and disk as f030a
#                 (#728), on ACSI, as the TT has no IDE;
#                 f030 or f040: a Falcon with a 68030 or a 68040 and 14 MB,
#                 in the screen mode pTOS starts it in (640x480, 16 colours),
#                 with the MMU emulated (--mmu on), so that the page tables
#                 pTOS builds for the caches (CONF_WITH_68030_PMMU,
#                 CONF_WITH_68040_PMMU) are walked and not just written
#   --timeout SEC give up after this long (default 600; CI passes 900)
#
# The harness prints what each test did on the console, which Hatari's
# --conout 2 sends to its standard output; the run is over when the summary
# line has been printed (the harness leaves the machine at the desktop, so
# the emulator is stopped then).  The run also stops at once, with the text, when
# the kernel panics: its handler waits for a key, and the text is on the emulated
# screen only, unless Hatari gets --natfeats on, when kprintf() (which the panic
# uses too) sends it to the log. On a TT, the runner reads the screen or, with
# ROM halt and panic addresses, the test file from the guest disk after halt.
# Exit status: 0 if every test passed, 1 if one
# failed, the kernel panicked, the run timed out or
# did not finish, 2 if text_blit or
# raster_copy skipped itself, which is a failure here: that they run on the
# machine and the screen mode is the point of this (an ST has no blitter, so
# it is not one there).
#
import argparse
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

PNG_SIG = b'\x89PNG\r\n\x1a\n'
PNG_END = b'IEND\xaeB`\x82'


def load_font():
    """The 8x16 console font of the ROM: 16 rows of 256 bytes, one per character."""
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                       '..', 'bios', 'fnt_st_8x16.c')
    with open(src) as f:
        body = f.read().split('dat_table[] =', 1)[1].split('};', 1)[0]
    data = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{2})', body))
    glyphs = {}
    for c in range(32, 127):
        glyphs[bytes(data[r * 256 + c] for r in range(16))] = chr(c)
    return glyphs


def screen_text(avi, glyphs):
    """The text of the last frame of the video Hatari is recording, or ''.

    The console output of --conout is taken from the stack of the BIOS call,
    which Hatari reads as a physical address: with the kernel in the upper half
    of a TT (32-bit addressing, no mirror of the window) it finds nothing.  What
    the harness printed is on the screen, though, in the font of the ROM.
    """
    from PIL import Image
    try:
        with open(avi, 'rb') as f:
            f.seek(0, os.SEEK_END)
            f.seek(max(0, f.tell() - 400000))
            tail = f.read()
    except OSError:
        return ''
    end = tail.rfind(PNG_END)
    start = tail.rfind(PNG_SIG, 0, end) if end >= 0 else -1
    if start < 0:
        return ''
    try:
        img = Image.open(io.BytesIO(tail[start:end + len(PNG_END)])).convert('L')
    except Exception:
        return ''
    px = img.load()
    lines = []
    for row in range(min(30, img.height // 16)):
        line = ''
        for col in range(min(80, img.width // 8)):
            key = bytes(sum((px[col * 8 + b, row * 16 + r] < 128) << (7 - b)
                            for b in range(8)) for r in range(16))
            line += glyphs.get(key, ' ' if not any(key) else '?')
        lines.append(line.rstrip())
    return '\n'.join(lines)


SUMMARY = re.compile(r'--- Summary: (\d+) passed, (\d+) failed, (\d+) total ---')
# the first line of dopanic()'s output (bios/kprint.c), which kprintf() sends to
# the log; not anchored, as the line of a test whose result is not printed yet
# ("  name... ") is still open when the panic starts
PANIC = re.compile(r'Panic: ')
MUST_RUN = ('text_blit', 'raster_copy')
PANIC_DRAIN = 4         # seconds, for the rest of a panic message to be written
PARTITION_OFFSET = 2048 * 512
HALT_EXIT = 77
PANIC_EXIT = 78


def read_test_log(image):
    result = subprocess.run(['mtype', '-i', '%s@@%d' % (image, PARTITION_OFFSET),
                            '::RUNTESTS.LOG'], capture_output=True, timeout=30)
    return result.stdout.decode(errors='replace') if result.returncode == 0 else ''


def clear_test_log(image):
    if read_test_log(image):
        subprocess.run(['mdel', '-i', '%s@@%d' % (image, PARTITION_OFFSET),
                        '::RUNTESTS.LOG'], check=True, timeout=30)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--tos', required=True)
    ap.add_argument('--disk', required=True)
    ap.add_argument('--mode', required=True,
                    choices=['low', 'med', 'high', 'f030', 'f040', 'f030a', 'tta', 'f040a', 'tt040a'])
    ap.add_argument('--require-native-preemption', action='store_true',
                    help='040 MMU only: require timer/FPU/wake/cancellation verdicts')
    ap.add_argument('--require-irq-restart', choices=('deferred', 'refused'),
                    help='require gated B2 delayed restart or observable ordinary-return refusal')
    ap.add_argument('--timeout', type=int, default=600)
    ap.add_argument('--halt', type=lambda value: int(value, 0),
                    help='source ROM halt address for guest log evidence')
    ap.add_argument('--panic', type=lambda value: int(value, 0),
                    help='source ROM dopanic address for guest log evidence')
    a = ap.parse_args()
    if a.require_native_preemption and a.mode not in ('f040a', 'tt040a'):
        ap.error('--require-native-preemption requires f040a or tt040a')

    if a.require_irq_restart and (a.require_native_preemption or a.mode not in
                                  ('f030a', 'tta', 'f040a', 'tt040a')):
        ap.error('B2 requires an independent MMU shell run')
    tt_log = a.mode == 'tt040a' and (a.require_native_preemption or
                                     a.halt is not None or a.panic is not None)
    file_evidence = bool(a.require_irq_restart) or tt_log
    if file_evidence and (a.halt is None or a.panic is None or
                          min(a.halt, a.panic) < 0x80000000 or a.halt == a.panic):
        ap.error('file evidence requires distinct higher-half source ROM --halt/--panic addresses')

    work = tempfile.mkdtemp(prefix='hatari-tests-')
    disk = os.path.join(work, 'test-hd.img')    # Hatari locks the file
    shutil.copy(a.disk, disk)
    if file_evidence:
        clear_test_log(disk)
    log = os.path.join(work, 'console.txt')
    if a.mode in ('f030', 'f040', 'f030a', 'f040a'):
        machine = 'falcon'
        cmd = ['hatari', '--tos', a.tos, '--machine', 'falcon',
               '--cpulevel', '4' if a.mode in ('f040', 'f040a') else '3',
               '--memsize', '14', '--dsp', 'none', '--sound', 'off',
               '--mmu', 'on', '--monitor', 'vga', '--ide-master', disk]
    elif a.mode in ('tta', 'tt040a'):
        machine = 'tt'
        cmd = ['hatari', '--tos', a.tos, '--machine', 'tt',
               '--cpulevel', '4' if a.mode == 'tt040a' else '3',
               '--addr24', 'off', '--memsize', '10',
               '--ttram', '32',
               '--sound', 'off', '--mmu', 'on',
               '--monitor', 'vga', '--acsi', '0=' + disk]
    else:
        # Hatari wants a ROM of TOS 1.4 or older (the 192 KB image says 1.04)
        # in a plain ST, and waits for an answer to its alert if asked for an
        # STE; the TOS version is the second word of the ROM
        with open(a.tos, 'rb') as rom:
            version = int.from_bytes(rom.read(4)[2:4], 'big')
        machine = 'st' if version <= 0x0104 else 'ste'
        cmd = ['hatari', '--tos', a.tos, '--machine', machine, '--memsize', '4',
               '--sound', 'off', '--tos-res', a.mode,
               '--monitor', 'mono' if a.mode == 'high' else 'rgb',
               '--acsi', disk]
    if a.require_native_preemption or a.require_irq_restart:
        fpu = '68882' if a.mode in ('f030a', 'tta') else 'internal'
        cmd += ['--fpu', fpu, '--fpu-softfloat', 'true']
        print(f'native IRQ emulator: {fpu} FPU, softfloat')
    cmd += ['--conout', '0' if file_evidence else '2', '--fast-forward', 'on']
    avi = os.path.join(work, 'screen.avi')
    glyphs = None
    if a.mode not in ('tta', 'tt040a'):
        cmd += ['--natfeats', 'on']         # the panic text reaches the log (below)
    if a.mode in ('tta', 'tt040a') and not file_evidence:  # legacy TT: screen evidence
        glyphs = load_font()
        # a flag up to Hatari 2.6.1, an option with a boolean after it since
        help_text = subprocess.run([cmd[0], '-h'], stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT,
                                   universal_newlines=True).stdout
        cmd += ['--avirecord'] + (['true'] if '--avirecord <bool>' in help_text else [])
        cmd += ['--avi-vcodec', 'png', '--avi-file', avi]
    if file_evidence:
        cmd += ['--natfeats', 'off'] # TT higher-half NatFeat pointers are not supported
        # The existing testlib log retains all verdicts. A screen is only a
        # rolling viewport and can lose them between polls. Quit at the real
        # ROM halt boundary, after the harness has closed its log, so Hatari
        # flushes its backing FILEs before the host reads them.
        quit_script = os.path.join(work, 'halt-quit.ini')
        init_script = os.path.join(work, 'halt-breakpoint.ini')
        panic_script = os.path.join(work, 'panic-quit.ini')
        with open(quit_script, 'w') as f:
            f.write('quit %d\n' % HALT_EXIT)
        with open(panic_script, 'w') as f:
            f.write('r\nquit %d\n' % PANIC_EXIT)
        with open(init_script, 'w') as f:
            f.write('b pc = $%x :once :quiet :file %s\n' % (a.panic, panic_script))
            f.write('b pc = $%x :once :quiet :file %s\n' % (a.halt, quit_script))
        cmd += ['--parse', init_script]
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    with open(log, 'w') as out:
        proc = subprocess.Popen(cmd, env=env, stdout=out,
                                stderr=subprocess.STDOUT)
        text = ''
        summary = None
        panic = None
        halt_failure = False
        deadline = time.time() + a.timeout
        def capture():
            if glyphs:
                return screen_text(avi, glyphs)
            with open(log, errors='replace') as f:
                return f.read()

        while time.time() < deadline and proc.poll() is None:
            time.sleep(2)
            text = capture()
            found = PANIC.search(text)
            if found:
                # the poll can have caught the marker before the rest of the
                # message, the PC and the registers: the handler then waits
                # for a key, so let the text come out, then take the report
                # from the last capture (if that one has the marker too: a
                # capture of the screen can fail and give nothing)
                time.sleep(PANIC_DRAIN)
                last = capture()
                again = PANIC.search(last)
                if again:
                    text, found = last, again
                panic = text[found.start():]
                break
            summary = SUMMARY.search(text)
            if summary and not file_evidence:
                break
        if proc.poll() is None:
            proc.kill()
        proc.wait()
        if file_evidence:
            # Emulator diagnostics cannot substitute for the test file. A
            # positive result requires the halt ACK and every fresh verdict.
            last = capture()
            if PANIC.search(last):
                panic = last
            if proc.returncode != HALT_EXIT:
                print('run-hatari-tests: ROM halt was not acknowledged (%s)' % proc.returncode,
                      file=sys.stderr)
                print(last[-6000:], file=sys.stderr)
            logged = read_test_log(disk)
            text = logged # verdicts must come from the fresh committed test file
            if proc.returncode != HALT_EXIT and not panic:
                if proc.returncode == PANIC_EXIT:
                    panic = 'kernel panic entry'
                else:
                    halt_failure = True
    if not glyphs and not panic and not file_evidence:
        with open(log, errors='replace') as f:
            text = f.read()
    shutil.rmtree(work, ignore_errors=True)

    text = text.replace('\r', '')
    print(text)
    if panic:
        print('run-hatari-tests: the kernel panicked:\n' +
              '\n'.join(panic.replace('\r', '').splitlines()[:12]),
              file=sys.stderr)
        return 1
    if halt_failure:
        return 1
    summary = SUMMARY.search(text)
    if not summary:
        print('run-hatari-tests: no summary from the test harness '
              '(timeout or crash)', file=sys.stderr)
        return 1
    if int(summary.group(2)):
        print('run-hatari-tests: %s tests failed' % summary.group(2),
              file=sys.stderr)
        return 1
    if a.require_native_preemption:
        for marker in (
            'native m68k nonzero FPIAR: PASS',
            'native timer CPU-bound PROCESS/THREAD progress without Syield: PASS',
            'native timer file-backed executable progress without Syield: PASS',
            'native timer busy USER and blocked sleeper wake: PASS',
            'native timer busy USER and mapping-owner progress/conservation: PASS',
            'native timer independent-image/root GPR/FPU patterns: PASS',
            'native timer original/alternate GPR/FPU delayed restoration: PASS',
            'native timer suspended-group cancellation and exact retirement: PASS',
        ):
            if marker not in text:
                print('run-hatari-tests: missing timer policy verdict: ' + marker, file=sys.stderr)
                return 1
    if a.require_irq_restart:
        from irq_restart_evidence import missing_irq_evidence
        errors = missing_irq_evidence(text, a.require_irq_restart)
        if 'native m68k nonzero FPIAR: PASS' not in text:
            errors.append('missing native m68k nonzero FPIAR')
        if errors:
            print('run-hatari-tests: B2 evidence: ' + '; '.join(errors), file=sys.stderr)
            return 1
    if a.mode in ('f030a', 'tta', 'f040a', 'tt040a'):       # no VDI, so no blitter suites
        return 0
    # both draw with the blitter, which a plain ST has not
    must_run = () if machine == 'st' else MUST_RUN
    skipped = [l for l in text.splitlines()
               if 'SKIP' in l and any(t in l for t in must_run)]
    if skipped:
        print('run-hatari-tests: skipped, but they have to run on this '
              'machine:\n  ' + '\n  '.join(skipped), file=sys.stderr)
        return 2
    # the suites are found by the build, so one that vanished (or was
    # renamed) would otherwise leave this green with its coverage gone: each
    # has to have printed a group line that ends in PASS
    missing = [t for t in must_run
               if not any(l.strip().startswith(t + ':') and
                          l.rstrip().endswith('PASS')
                          for l in text.splitlines())]
    if missing:
        print('run-hatari-tests: no passing result from %s'
              % ', '.join(missing), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
