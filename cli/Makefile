#
# Makefile for EmuCON2 (standalone build)
#
# Copyright (C) 2013-2024 The EmuTOS development team.
#
# This file is distributed under the GPL, version 2 or at your
# option any later version.  See doc/license.txt for details.
#
# Builds emucon.tos, a portable command processor. Deliberately
# self-contained (its own compiler/flags, no dependency on the top-level
# Makefile or its Kconfig-driven configuration) so it stays
# "cd cli && make"-buildable on its own.
#
# ARCH selects which emucon.tos gets built -- "make" (or explicitly
# "make ARCH=m68k") builds one that runs under ANY TOS, not just this
# OS's own ROM build; "make ARCH=arm" builds one that runs under pTOS's
# own ARM ports (raspi/virt-arm) specifically, since ARM has no other
# TOS to be portable against -- pTOS invented that whole ABI itself (see
# lib/pt-libc/include/mint/arch/arm/osbind.h). Only one architecture is
# built per invocation, matching how the top-level Makefile's own
# Kconfig-driven .config always targets exactly one machine at a time.
#

include ../version.mk

TARGET = emucon.tos
ARCH ?= m68k
CLI_VECTOR_EXEC ?= $(if $(or $(filter arm,$(ARCH)),$(filter m68k-y,$(ARCH)-$(M68K_ELF))),1,0)
M68K_LRA_FLAGS = $(if $(filter m68k-y,$(ARCH)-$(BUILD_M68K_LRA)),-mlra)

# pt/libc provides the C library, GEMDOS/BIOS/XBIOS bindings, and startup
# code (crt0) for this standalone program, replacing the private trap
# wrappers and _start it used to carry in cmdasm.S -- see cmd.h and the
# regression test harness's identical pattern in the top-level Makefile.
LIBCMINI_DIR      = ../lib/pt-libc
LIBCMINI_INC      = $(LIBCMINI_DIR)/include
# Per-ARCH build directory: switching ARCH without "make clean" must not
# silently relink against a libc.a built for the other architecture.
# The top-level Makefile solves the same problem with a staleness-stamp
# file instead (LIBCMINI_STAMP); a separate directory per ARCH is enough
# here since this Makefile only ever builds one ARCH per invocation. m68k
# LRA uses a separate directory too, so toggling it cannot reuse stale code.
LIBCMINI_BUILDDIR = $(abspath pt-libc-build-$(ARCH)$(if $(M68K_LRA_FLAGS),-lra))
LIBCMINI_MAKE     = $(MAKE) -C $(LIBCMINI_DIR) BUILDDIR=$(LIBCMINI_BUILDDIR) CROSSPREFIX=$(CROSS_COMPILE)
LIBCMINI_OBJDIR   = $(LIBCMINI_BUILDDIR)/./objs
LIBCMINI_CRT0     = $(LIBCMINI_OBJDIR)/minicrt0.o
LIBCMINI_LIB      = $(LIBCMINI_BUILDDIR)/./libc.a
CLI_STARTUP       = $(LIBCMINI_CRT0)

ifeq ($(ARCH),arm)
CROSS_COMPILE ?= arm-unknown-ptos-elf-
CC = $(CROSS_COMPILE)gcc
LIBCMINI_DEFCONFIG = ptos_arm_defconfig
# Matches pt/libc's own ARM_ABI_CFLAGS (lib/pt-libc/Makefile): the
# baseline FPU every Raspberry Pi target's own (vfp/neon-vfpv4/
# neon-fp-armv8) is call-ABI-compatible with, so the two link correctly
# regardless of which Pi this eventually runs on. No -march override,
# for the same reason: the toolchain's own default is what pt/libc
# itself was built with.
ARCH_CFLAGS = -mfloat-abi=hard -mfpu=vfp
# ARM programs run under pTOS's own ELF loader (bios/elfld.c), which
# needs a relocatable image, not stripped -nostdlib a.out -- matches the
# top-level Makefile's runtests.tos link line (TEST_LDFLAGS).
LDFLAGS = -Wl,-q -Wl,-Ttext=0 -Wl,-e_start
# cmdasm.S is m68k assembly (the Line-A trap, which doesn't exist on
# ARM at all). cmdgetwh.c provides
# getwh()/getht() instead, via Ssystem(S_CONSOLE_DIM, ...).
OBJECTS = cmdmain.o cmdedit.o cmdexec.o cmdint.o cmdparse.o cmdutil.o cmdgetwh.o cmdpty.o version.o
ifeq ($(CLI_VECTOR_EXEC),1)
CLI_STARTUP = armcrt.o
endif
else ifeq ($(ARCH),m68k)
CROSS_COMPILE ?= m68k-unknown-ptos-prgelf-
CC = $(CROSS_COMPILE)gcc
M68K_PRG_FLAGS ?= -mmintelf
LIBCMINI_DEFCONFIG = mintelf_defconfig
# Must not add -mshort: pt/libc's own mintelf_defconfig build uses the
# toolchain's default (non -mshort) multilib, so this program has to
# match it or every call across the boundary into pt/libc (strlen(),
# Bconin(), ...) would use a mismatched calling convention for plain int.
# BUILD_M68K_LRA=y is passed by the top-level build, or selected explicitly
# for a standalone build. Keep pt/libc's ABI and this program's flags.
ARCH_CFLAGS = -Wa,--register-prefix-optional $(M68K_LRA_FLAGS)
LIBCMINI_MAKE += ARCH_CFLAGS="$(M68K_LRA_FLAGS)"
# The SDK and bare ELF toolchain can build a native ELF shell.
# The standalone m68k build keeps the classic PRG format by default.
ifeq ($(M68K_ELF),y)
LDFLAGS = -Wl,-q -Wl,-Ttext=0 -Wl,-e_start
else
LDFLAGS = $(M68K_PRG_FLAGS) -s
endif
# CLI_SSYSTEM=1: for a kernel with an address space for every process
# (CONF_WITH_USER_ASPACE), which a program cannot read the system variables or
# the cookie jar of, nor call Supexec() or the Line-A: it asks Ssystem(), as the
# ARM one does.
CLI_SSYSTEM ?= 0
ifeq ($(CLI_SSYSTEM),1)
ifeq ($(M68K_ELF),y)
# ELF on a private-address-space kernel starts at argc, with the basepage in auxv.
LIBCMINI_CRT0 = $(LIBCMINI_OBJDIR)/elfcrt0.o
endif
CLI_DEFS = -DCLI_FORCE_SSYSTEM
endif
OBJECTS = cmdmain.o cmdedit.o cmdexec.o cmdint.o cmdparse.o cmdutil.o version.o
ifeq ($(CLI_SSYSTEM),1)
OBJECTS += cmdpty.o
endif
# Native pTOS ELF uses the console query even in a flat address space.
ifneq ($(filter 1,$(CLI_SSYSTEM))$(filter y,$(M68K_ELF)),)
OBJECTS += cmdgetwh.o
else
OBJECTS += cmdasm.o
endif
else
# Falling through to m68k on a typo'd ARCH (e.g. "am") would still build
# something, just silently the wrong thing -- into its own
# pt-libc-build-$(ARCH) directory, so it wouldn't even collide with a
# real build to make the mistake obvious.
$(error ARCH must be 'arm' or 'm68k', not '$(ARCH)')
endif

# LIBCMINI_INC first: ../include carries pTOS's own string.h (needed only
# for the couple of headers pt/libc doesn't have, e.g. version.h,
# scancode.h), which would otherwise shadow pt/libc's <string.h> since
# both provide one.
CPPFLAGS = -I$(LIBCMINI_INC) -I../include -DUSE_STATIC_INLINES=0 \
           -DCLI_VECTOR_EXEC=$(CLI_VECTOR_EXEC) $(CLI_DEFS)
# -fno-tree-loop-distribute-patterns: matches the kernel's own OTHERFLAGS
# (see ../Makefile) for the same reason -- GCC can silently rewrite an
# ordinary loop (e.g. cmdutil.c's convulong()) into a call to memset()/
# memcpy()/memmove() the source never actually wrote. Found the hard way
# on ARM (undefined references at link time for exactly those functions,
# from code with no explicit call to any of them) before pt/libc grew
# ARM implementations of them; kept here even now that it has, so this
# doesn't silently start depending on the optimizer's whims again the
# next time a loop shape changes.
CFLAGS = $(CPPFLAGS) -Os -Wall -Wundef -Wold-style-definition -fno-tree-loop-distribute-patterns $(ARCH_CFLAGS)

#
# NLS=1 builds a multi-language EmuCON: the messages of NLS_SOURCES are
# translated into numeric ids by tools/bug ("translate all"), the tables of
# all the languages of po/LINGUAS that "bug make -S" writes for just those
# messages are linked in (ml/cli-langs.o, about 30 KB), and the program picks
# the language named by the LANG variable of its environment at start
# (cmdnls.c).  BUG is the tool the top level Makefile builds; the generated
# files are in ml/, apart from the sources, which the kernel's own NLS rules
# translate (in place) for the language of a ROM image.
#
NLS ?= 0
NLS_SOURCES = cmdint cmdmain cmdparse cmdutil
ifeq ($(NLS),1)
BUG ?= $(abspath ../bug)
CPPFLAGS += -DCLI_NLS -I../util
OBJECTS := $(filter-out $(addsuffix .o,$(NLS_SOURCES)),$(OBJECTS)) \
           $(addprefix ml/,$(addsuffix .tr.o,$(NLS_SOURCES))) ml/cli-langs.o cmdnls.o
endif

.PHONY: default all clean

default: $(TARGET)
all: default

HEADERS = cmd.h ../include/gemerror.h
cmdpty.o: ../include/pty_abi.h ../include/mintsignal.h ../include/scancode.h \
          ../lib/pt-libc/include/mint/atari_charset.h

# The objects live in this directory whatever the ARCH, NLS and executable
# format (M68K_ELF): a stamp per combination throws away the ones of the other
# when it changes (the top level Makefile builds this for the configuration of
# the kernel, and a developer may switch between them).  A normal prerequisite,
# not an order-only one: the stamp deletes objects make may already have found
# up to date, and creating it must force them to be rebuilt.  Only objects go:
# the generated sources in ml/ do not depend on any of the three, and removing
# them while a parallel make has already looked at their times would break it.
STAMP = .arch-$(ARCH)-$(NLS)-$(if $(filter y,$(M68K_ELF)),elf,prg)$(if $(filter 1,$(CLI_SSYSTEM)),-ss)$(if $(M68K_LRA_FLAGS),-lra)$(if $(filter 1,$(CLI_VECTOR_EXEC)),-vectors)
$(OBJECTS) $(filter armcrt.o,$(CLI_STARTUP)) version.c: $(STAMP)
$(STAMP):
	-rm -f ml/*.o *.o version.c $(TARGET) .arch-*
	touch $@

ml:
	mkdir -p $@

# static pattern rules: a plain ml/%.c would also match ml/cmdmain.tr.c and
# copy the kernel's own cmdmain.tr.c (translated for ITS ids) over it
NLS_COPY = $(addprefix ml/,$(addsuffix .c,$(NLS_SOURCES)))
NLS_TR   = $(addprefix ml/,$(addsuffix .tr.c,$(NLS_SOURCES)))

$(NLS_COPY): ml/%.c: %.c | ml
	cp $< $@

# bug works from the top of the tree (po/, and the paths of the sources)
ml/cli.pot: potfiles.in $(addsuffix .c,$(NLS_SOURCES)) | ml
	cd .. && $(BUG) -f cli/potfiles.in -m cli/ml/cli.pot xgettext

ml/cli-langs.c: ml/cli.pot ../po/LINGUAS $(wildcard ../po/*.po)
	cd .. && $(BUG) -m cli/ml/cli.pot -o cli/ml/cli-langs.c -S make

$(NLS_TR): ml/%.tr.c: ml/%.c ml/cli.pot
	cd .. && $(BUG) -m cli/ml/cli.pot translate all cli/ml/$*.c

ml/%.tr.o: ml/%.tr.c $(HEADERS) | $(LIBCMINI_DIR)/Makefile
	$(CC) $(CFLAGS) -I. -c $< -o $@

ml/cli-langs.o: ml/cli-langs.c | $(LIBCMINI_DIR)/Makefile
	$(CC) $(CFLAGS) -c $< -o $@

# Order-only on $(LIBCMINI_DIR)/Makefile: the .c/.S sources #include
# pt/libc headers (via cmd.h), so without this, an uninitialized submodule
# fails compilation with a raw "No such file" from the compiler instead of
# the friendly message below -- e.g. under "make -j", where object
# compilation can otherwise race ahead of the pt/libc bootstrap chain.
%.o: %.c $(HEADERS) | $(LIBCMINI_DIR)/Makefile
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.S $(HEADERS) | $(LIBCMINI_DIR)/Makefile
	$(CC) $(CFLAGS) -c $< -o $@

.PRECIOUS: $(TARGET) $(OBJECTS)

# lib/pt-libc is a git submodule of the pTOS tree: a plain "git clone"
# without --recurse-submodules (or before "git submodule update --init")
# leaves it present but empty.
$(LIBCMINI_DIR)/Makefile:
	@echo "$@ not found -- run 'git submodule update --init' from the pTOS tree root first" >&2
	@exit 1

# Configure once per ARCH; "make clean" removes both pt-libc-build-*
# directories to force a fresh configure+build. A real (not order-only)
# prerequisite on the defconfig file itself: without it, a submodule
# bump that changes configs/$(LIBCMINI_DEFCONFIG)'s content -- without
# touching any source file -- would leave an already-built .config/
# libc.a looking up to date to Make, silently linking emucon.tos
# against a stale pt/libc configuration.
$(LIBCMINI_BUILDDIR)/.config: $(LIBCMINI_DIR)/configs/$(LIBCMINI_DEFCONFIG) | $(LIBCMINI_DIR)/Makefile
	@$(LIBCMINI_MAKE) $(LIBCMINI_DEFCONFIG)

# Only the library and the startup object emucon.tos links, not "libs startups"
# (every multilib variant the toolchain offers).
$(LIBCMINI_LIB): $(LIBCMINI_BUILDDIR)/.config $(wildcard $(LIBCMINI_DIR)/sources/*.c $(LIBCMINI_DIR)/sources/arch/$(ARCH)/*.S)
	@$(LIBCMINI_MAKE) $(LIBCMINI_LIB)

$(LIBCMINI_CRT0): $(LIBCMINI_LIB)
	@$(LIBCMINI_MAKE) $@

$(TARGET): $(CLI_STARTUP) $(OBJECTS) $(LIBCMINI_LIB)
	$(CC) -nostartfiles -nostdlib $(CLI_STARTUP) $(OBJECTS) $(LIBCMINI_LIB) -lgcc $(LDFLAGS) -o $@

clean:
	-rm -rf ml *.o version.c .arch-*
	-rm -f $(TARGET)
	-rm -rf pt-libc-build-m68k pt-libc-build-m68k-lra pt-libc-build-arm

#
# version string
#

# This temporary file is always generated
version2.c:
	@echo '/* Generated from Makefile */' > $@
	@echo 'const char version[] = "$(VERSION)";' >> $@

# If the official version file is different than the temporary one, update it
version.c: version2.c
	@if ! cmp -s $@ $< ; then \
	  echo '# Updating $@ with VERSION=$(VERSION)' ; \
	  cp $< $@ ; \
	fi ; \
	rm $<
