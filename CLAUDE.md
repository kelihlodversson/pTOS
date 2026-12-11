# pTOS

Portable EmuTOS. The "p" stands for portable — and for the Raspberry Pi, the
first machine this port of [EmuTOS](https://github.com/emutos/emutos) (a free
implementation of the Atari TOS) targets, with the ambition of supporting
further hardware later on.

Portability is therefore the point, not a side effect: the upstream Atari,
Amiga and ColdFire targets still build, so a change to shared code has to keep
working on m68k as well as on ARM, and anything machine specific belongs behind
a configuration option or in an `arch/`/`machine/` subdirectory.

This is a freestanding OS image: no libc, no host runtime. Everything the code
needs lives in `util/` and `include/`.

## Workflow

Every change starts from a GitHub issue. If none exists for the work, create
it first.

1. Create a branch off `master` named `{type}/{issue}-{title-with-dashes}`,
   where `{type}` is the kind of work (`feature`, `bugfix`, `chore`, …) and
   `{issue}` is the issue number — e.g. `bugfix/37-fix-usb-detection`.
2. Immediately push an empty commit and open a **draft** PR from it, before
   any real work exists:
   ```sh
   git commit --allow-empty -m "Start work on #<issue>"
   git push -u origin HEAD
   gh pr create --draft --title "..." --body "Fixes #<issue>"
   ```
3. Then do the work. For anything longer than a single sitting, commit and
   push incrementally rather than holding a large diff locally.
4. When it's done, mark the PR ready for review (`gh pr ready`).

The user merges the PR themselves once they're satisfied and any review
comments are addressed — never merge or force-push a PR as part of this flow.

When checking a PR for code review results, read the review summary comment
as well as the inline threads: Copilot may put findings in the summary (for
example under "previously missed issues") without opening an inline thread
for them. Check for those explicitly.

All documentation, communication (issues, PRs, review replies, commit
messages) and code are written in English. The exceptions are i18n and
explicit translations of documentation.

### Epic branches

For larger features or refactorings that span multiple related issues, create an
epic branch named `epic/{task-id}-{title-with-dashes}`. Epic branches are
protected like `master`: all changes go through PRs.

Epic branches coordinate work on a major feature. Each sub-issue gets its own
feature/bugfix/chore branch off the epic branch (not `master`), and the
resulting PR targets the epic branch, so every sub-issue goes through full CI
and review before it is merged into the epic. When all sub-issues are resolved
and the epic branch is ready, a final PR merges it into `master`.

## Building

The build is configured the way the Linux kernel is. There is no `make rpi2`;
you pick a configuration first, then build.

```sh
make help                # list the configurations in configs/
make rpi2_defconfig      # load one
make menuconfig          # optional: adjust it
make                     # build the image named in the "is ready" line
```

Requirements are GNU Make 4.3+, Python with kconfiglib, a native C compiler,
and the packaged pTOS SDK for the target. Install the SDKs with
`bash tools/install-ptos-toolchain.sh all`: it uses the signed
`https://apt.ptos.dev` APT repository on Debian/Ubuntu and the
`kelihlodversson/ptos-toolchain` Homebrew tap on macOS.
SDK 1.0.4 or newer is required for the C++ cross-compiler. Linux CI uses `all --release` to install
checksum-verified .deb files from the GitHub Release pinned by
`tools/ptos-toolchain.sha256`; developers can use that same reproducible path.

The default prefixes are `m68k-unknown-ptos-prgelf-`,
`arm-unknown-ptos-elf-`, and `x86_64-unknown-ptos-elfx32-`. The m68k SDK
supports fastcall and PIC; the PC SDK builds both the LP64 UEFI kernel and
x32 programs. No `CROSS_COMPILE=` override is needed for PC builds. On
macOS use Homebrew's `gmake`, not Apple's old system Make.

**A missing or unsuitable toolchain is never a reason to skip a
configuration.** Follow the toolchain-install skill
(`.claude/skills/toolchain-install/SKILL.md`) before reporting a compiler
or configuration as unavailable. Use the pTOS SDK for migration validation;
legacy Kconfig toolchain choices and explicit compiler overrides remain
available for deliberate compatibility builds.

`make clean` keeps `.config`; `make distclean` removes it too. Changing
`.config` rebuilds everything, which is intended.

Built-in regression tests are enabled by default. After building a configured
kernel, `make test-hd` creates `runtests.tos` and `test-hd.img`; use the
`ptos-smoketest` skill to run the image under an emulator.

To smoke-test a build, use the `ptos-smoketest` skill
(`.claude/skills/ptos-smoketest/SKILL.md`). It has the verified QEMU
invocations for the raspi1 (QEMU machine `raspi1ap`), raspi2 (QEMU machine
`raspi2b`), virt-arm and virt-m68k machines and the Hatari
invocations for the Atari m68k targets, with pass signals and emulator
gotchas (unreliable Hatari debugger breakpoints, the Falcon IDE 31 s boot
wait). Minimal raspi1 smoke test, for reference:

```sh
make rpi1_defconfig && make
qemu-system-arm -M raspi1ap -bios kernel.img -d guest_errors -serial stdio
```

## How the configuration works

`.config` is the single source of truth. From it `tools/genconfig.py` generates
two files that must never be edited by hand:

- `obj/autoconf.h` — included by every source file through `include/config.h`
- `obj/auto.conf` — included by the top level `Makefile`

Symbol names are the C macro names, with no `CONFIG_` prefix. Three naming
conventions decide how a symbol reaches the code:

| Name | In C | Use it for |
| --- | --- | --- |
| `CONF_WITH_FOO`, and anything else | always defined, `0` or `1` — test with `#if` | features |
| `MACHINE_*`, `TARGET_*` | defined only when set — test with `#ifdef` | machine and image selection |
| `BUILD_*` | never emitted | build-system-only settings |

`-Wundef` is on, so `#if SOMETHING_UNDEFINED` is an error waiting to happen;
that is why plain feature options are always defined.

### Adding an option

Put it in the `Kconfig` of the directory it belongs to (`bios/Kconfig`,
`vdi/Kconfig`, …) or in one of the top level `Kconfig.machine`, `.image`,
`.i18n`, `.debug`. Give it a help text and real `depends on` clauses — a
combination that cannot work should be impossible to select, not something that
fails at compile time.

Do **not** add per-target defaults to `include/config.h`. That file now holds
only values derived from the configuration, the fixed system limits, and sanity
checks.

### Adding a source file

Add its object to the `obj-y` list in that directory's `build.mk`, Kbuild
style:

```make
obj-y += foo.o                    # always
obj-$(CONF_WITH_FOO) += foo.o     # only when the option is set
obj-$(ARCH_ARM) += foo.o          # only on ARM
```

Ordering inside `build.mk` is link order, and a few entries depend on it:
`startup.o` must stay first in `bios/`, `endvdi.o` last in `vdi/`, `endgem.o`
last in `desk/`.

### Adding a configuration

Adjust it with `make menuconfig`, run `make savedefconfig`, and copy the
resulting `./defconfig` to `configs/<name>_defconfig`.

## Layout

`bios/ bdos/ vdi/ aes/ desk/ cli/ usb/ util/` hold the OS itself; `include/` the
shared headers; `tools/` the host programs the build runs.

Each of those may have `arch/<m68k|coldfire|arm>/` and `machine/<raspi|…>/`
subdirectories. They are searched before the generic directory through `vpath`,
so `bios/arch/m68k/memory.S` and `bios/machine/raspi/memory.c` are two
implementations of the same `obj/memory.o`, chosen by the configuration. Prefer
that over `#ifdef __arm__` in a shared file.

Objects land flat in `obj/`, so **source basenames must be unique across the
whole tree** unless they are deliberately alternative implementations of the
same object.

## Code conventions

`doc/coding.txt` is the authority; the parts that bite most often:

- C90 with GNU extensions (`-std=gnu90`): declarations at the top of a block.
  The codebase overwhelmingly uses `/* */` comments; match the file you are in.
- 4 spaces, never a hard tab, in `.c`, `.h` and `.S`. Run `make gitready`
  before committing.
- **`int` is 32 bits on every target.** m68k dropped `-mshort` in #300, so
  code written upstream for a 16-bit `int` can misbehave: a `WORD` compared
  with `0xff02` never matches, so write `(WORD)0xff02`. **The pc-x86_64
  kernel is LP64:** `long` and pointers are 64 bits there, while `LONG`
  stays 32. Use the `portab.h` types — `WORD`, `LONG`, `UBYTE`, `UWORD`,
  `ULONG`, `BOOL` — for anything with a fixed width, cast between pointers
  and integers through `uintptr_t`, and pass `%ld`/`%lx` arguments as
  `long`/`unsigned long`.
- Assembler: leading underscore on symbols callable from C, CDECL conventions,
  68000-only instructions, `movem.l` never `movem.w`.
- Trace with `KDEBUG(("..."))` / `KINFO(())` from `include/kprint.h`, not with
  a private printf.

## Documentation

- `doc/install.txt` — the build system in full, and every configuration
- `doc/coding.txt` — coding style
- `doc/ci.txt` — what each check of a pull request covers, and which run on master and nightly instead
- `doc/country.txt`, `doc/nls.txt` — countries, keyboard layouts, translations
- `doc/ptos.txt` — pTOS's purpose and relationship to EmuTOS
- `doc/status.txt` — tested pTOS hardware and emulator targets
- `doc/debugging.txt` — interactive debugging under an emulator: hrdb (a
  remote-debuggable Hatari fork) and QEMU+GDB for m68k, and when to reach for
  each; see also the `ptos-smoketest` skill and `tools/rdb.py`
- `readme.md` — what this fork is about and where it is going
