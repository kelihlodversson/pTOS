#
# Makefile - the pTOS/EmuTOS build system
#
# Copyright (C) 2001-2017 The EmuTOS development team.
#
# This file is distributed under the GPL, version 2 or at your
# option any later version.  See doc/license.txt for details.
#
# The build is configured the same way the Linux kernel is:
#
#   make help                  list the ready-made configurations
#   make rpi2_defconfig        start from one of them
#   make menuconfig            adjust it interactively
#   make                       build the configured image
#
# Only GCC is supported, and GNU make is required.  See doc/build.txt for
# the details, including which toolchain each machine needs.
#
# C and assembler sources live in bios/, bdos/, util/, ...  Each of those
# directories has a build.mk listing its objects and a Kconfig describing
# its options.
#

# Grouped targets require GNU Make 4.3.  Apple still ships GNU Make 3.81 as
# /usr/bin/make, so reject it before make parses any grouped-target rules.
MAKE_MAJOR = $(word 1,$(subst ., ,$(MAKE_VERSION)))
MAKE_MINOR = $(word 2,$(subst ., ,$(MAKE_VERSION)))
ifneq (,$(filter 0 1 2 3,$(MAKE_MAJOR)))
$(error GNU Make 4.3 or later is required (found $(MAKE_VERSION)); use Homebrew gmake on macOS)
endif
ifeq (4,$(MAKE_MAJOR))
ifneq (,$(filter 0 1 2,$(MAKE_MINOR)))
$(error GNU Make 4.3 or later is required (found $(MAKE_VERSION)); use Homebrew gmake on macOS)
endif
endif

MAKEFLAGS = --no-print-directory

# Remove the target of any recipe that fails, so that a partially written
# image or generated file can never be mistaken for an up to date one.
.DELETE_ON_ERROR:

# Building the configured image is what "make" alone does.  This has to be
# stated explicitly, because the first rule of the makefile belongs to the
# configuration system included below.
.DEFAULT_GOAL := all

#
# EmuTOS version
#

include version.mk

#
# Configuration system: .config, obj/autoconf.h and obj/auto.conf
#

include tools/kconfig.mk

# Goals that must work without a configuration, either because they are
# what produces one, or because they do not compile anything.
UNCONFIGURED_GOALS = $(CONFIG_TARGETS) help version clean distclean \
                     charset gitready indent checkindent \
                     bugready coldfire-sources

ifeq (,$(filter $(UNCONFIGURED_GOALS),$(MAKECMDGOALS))$(filter release%,$(MAKECMDGOALS)))

# obj/auto.conf turns every enabled option into a make variable set to 'y',
# which is what the obj-$(CONF_WITH_FOO) lists in the build.mk files use.
# On the very first pass it does not exist yet: make generates it and then
# restarts itself, and BUILD_COUNTRY is what tells the two passes apart.
include $(AUTOCONF_MK)

# Simply expanded, so that "ifdef CONFIGURED" tests the result and not the
# text of the assignment.
CONFIGURED := $(if $(BUILD_COUNTRY),1)

endif

# Both can be overridden on the command line, which is how the release
# archives are built for every country in turn:
#   make atari256_defconfig && make COUNTRY=de UNIQUE=de
# UNIQUE is the country the image is restricted to, and is empty for a
# multi-language image.  It also ends up in the name of some images.
COUNTRY ?= $(BUILD_COUNTRY)
UNIQUE ?= $(if $(BUILD_UNIQUE_COUNTRY),$(COUNTRY))

# Country tables and font selection, driven by COUNTRY and UNIQUE.
include country.mk

#
# Machine and architecture
#
# ARCH may hold several values, from the most specific to the most
# generic, so that e.g. a ColdFire build picks up the ColdFire version of a
# file when there is one and the plain m68k version otherwise.
#

ARCH-$(ARCH_COLDFIRE) += coldfire
ARCH-$(ARCH_M68K) += m68k
ARCH-$(ARCH_ARM) += arm
ARCH-$(ARCH_X86_64) += x86_64
ARCH = $(ARCH-y)

MACHINE-$(MACHINE_ATARI) += atari
MACHINE-$(MACHINE_ARANYM) += atari
MACHINE-$(MACHINE_FIREBEE) += atari
MACHINE-$(MACHINE_M548X) += atari
MACHINE-$(MACHINE_AMIGA) += amiga
MACHINE-$(MACHINE_RPI) += raspi
MACHINE-$(MACHINE_VIRT_ARM) += virt-arm
MACHINE-$(MACHINE_VIRT_M68K) += virt-m68k
MACHINE-$(MACHINE_PC_X86_64) += pc-x86_64
MACHINE = $(MACHINE-y)

#
# Directories holding source code
#

# Core directories are essential for basic OS operation.
core-dirs-y = bios bdos fs util

# Optional directories may be disabled for reduced features.
optional-dirs-y = vdi
optional-dirs-$(CONF_WITH_AES) += aes desk
ifneq ($(CONF_WITH_AES),y)
ifeq ($(CONF_WITH_CUIS),y)
optional-dirs-y += aes
endif
optional-dirs-$(CONF_EXTERNAL_DESK) += desk
endif
optional-dirs-$(CONF_WITH_CLI) += cli
optional-dirs-$(CONF_WITH_USB) += usb

core_dirs = $(core-dirs-y)
optional_dirs = $(optional-dirs-y)
dirs = $(core_dirs) $(optional_dirs)

arch_subdirs = $(addprefix machine/,$(MACHINE)) $(addprefix arch/,$(ARCH))
arch_dirs = $(foreach d,$(dirs),$(addprefix $(d)/,$(arch_subdirs)))

# Prefer the relocated generated resource over an old pre-migration copy.
vpath gem_rsc.c aes/shared
vpath %.c $(arch_dirs) $(dirs) aes/shared
vpath %.S $(arch_dirs) $(dirs)

#
# Object lists
#
# Each directory contributes the objects it lists in obj-y.  The core and
# optional objects are kept apart because they are passed to the linker in
# a specific order, with the libgcc helpers in between.
#

# CORE_OBJ and OPTIONAL_OBJ are simply expanded, so that each build.mk
# contributes its own obj-y and not the one of the directory read last.
CORE_OBJ :=
OPTIONAL_OBJ :=

define collect-objects
obj-y :=
include $(1)/build.mk
$(2) += $$(addprefix obj/,$$(obj-y))
endef

$(foreach d,$(core_dirs),$(eval $(call collect-objects,$(d),CORE_OBJ)))
$(foreach d,$(optional_dirs),$(eval $(call collect-objects,$(d),OPTIONAL_OBJ)))

CORE_OBJ += obj/version.o
OBJECTS = $(CORE_OBJ) $(OPTIONAL_OBJ)

#
# Toolchain and compilation flags
#

# Name of the cross toolchain.  It follows the toolchain selected in the
# configuration; CROSS_COMPILE is only an override for a toolchain
# installed under a different name, and is left unset unless the user
# filled it in.  A command line CROSS_COMPILE= still wins over both.
CROSS_COMPILE-$(ARCH_ARM) = arm-unknown-ptos-elf-
CROSS_COMPILE-$(ARCH_X86_64) = x86_64-unknown-ptos-elfx32-
CROSS_COMPILE-$(BUILD_TOOLCHAIN_PTOS) = m68k-unknown-ptos-prgelf-
CROSS_COMPILE-$(BUILD_TOOLCHAIN_MINT) = m68k-atari-mint-
CROSS_COMPILE-$(BUILD_TOOLCHAIN_MINTELF) = m68k-atari-mintelf-
CROSS_COMPILE-$(BUILD_TOOLCHAIN_ELF) = m68k-elf-
CROSS_COMPILE ?= $(CROSS_COMPILE-y)

CC = $(CROSS_COMPILE)gcc
CPP = $(CC) -E
OBJDUMP = $(CROSS_COMPILE)objdump
OBJCOPY = $(CROSS_COMPILE)objcopy

# Keep the allocator in CPUFLAGS for the kernel, utilities, tests and LTO
# links; sub-builds with their own architecture flags receive it separately.
M68K_LRA_FLAGS = $(if $(filter yy,$(ARCH_M68K)$(BUILD_M68K_LRA)),-mlra)
ifeq ($(ARCH_M68K)$(BUILD_M68K_LRA),yy)
ifeq (,$(filter -mlra,$(CPUFLAGS)))
override CPUFLAGS += $(M68K_LRA_FLAGS)
endif
endif

# The native C compiler, used for the build tools.
NATIVECC = gcc -std=gnu90 -pedantic $(WARNFLAGS) -W -O

ifdef ARCH_ARM
MULTILIBFLAGS = $(CPUFLAGS) -fsigned-char
TOOLCHAIN_CFLAGS = -fno-reorder-functions -DELF_TOOLCHAIN
else
ifdef ARCH_X86_64
# The image still links as a relocatable PE32+ ("-Wl,-pie" at link time,
# see the x86-64 EMUTOS_IMG rule below) -- EDK II's loader loads it at a
# runtime-chosen low address, and startup.c's own
# x86_64_apply_higher_half_relocations() (#343) then walks the very same
# PE base relocation table a second time to shift everything again, up to
# the fixed higher-half link address. The object files themselves,
# though, default to -fno-pic -mcmodel=large: an absolute-addressing
# model, not ELF's PC-relative/GOT one (see #358). GCC's -fpie codegen
# for taking the address of an extern (cross-translation-unit) function
# at runtime is GOT-indirected, relying on the *linker* to either build a
# real, correctly-relocated GOT or relax the reference to a direct one --
# both ordinary, well-supported ELF static-link behaviors that ld's PE
# backend (`-m i386pep`, required for the PE32+ output UEFI needs) does
# neither correctly for: it silently produces a GOT slot that comes out
# wrong once the image moves from its as-loaded low address to the fixed
# higher half. This bit real, portable, arch-generic code
# (bios/chardev.c's chardev_init(), where GCC constant-propagates a
# `static const` function-pointer table into exactly this pattern) with
# no diagnostic at build time -- see #358 for the full writeup.
# -mcmodel=large is required alongside -fno-pic because the small/default
# code model's absolute addressing is only 32-bit (sign-extended) --
# fine for a load-time base near 0, but this image's *final* address
# after the higher-half shift (X86_64_KERNEL_VIRT_BASE upward) does not
# fit in 32 bits. Under -mcmodel=large every such reference becomes a
# full 64-bit absolute relocation instead, which both
# x86_64_apply_higher_half_relocations() and the PE loader's own initial
# relocation already handle correctly (the same relocation type every
# static data initializer in this image -- e.g. bios.c's bios_vecs[] --
# already used, PIC or not).
#
# X86_64_PIE_OVERRIDE (below) restores plain -fpie -mcmodel=small (i.e.
# undoes both of the above, in that order so the later flag in each pair
# wins) for the handful of objects that must stay genuinely position-
# independent: the ones that execute on both sides of the higher-half
# address change itself (before x86_64_relocate_higher_half() and,
# transitively, after it), where -mcmodel=large's absolute references
# would otherwise get shifted to their *final* higher-half address by
# x86_64_apply_higher_half_relocations() while the code making them is
# still running from its low, as-loaded address -- e.g. an ordinary
# function call to another such object, now compiled as an absolute
# jump target, resolving to a higher-half address that isn't mapped yet.
# This is not a hypothetical: it is exactly what happens if
# MULTILIBFLAGS's -mcmodel=large is applied uniformly, and is why this is
# a *per-object* override rather than a second, simpler MULTILIBFLAGS
# split by directory. See #358's own follow-up analysis.
#
# -mno-red-zone is required for any code that can be interrupted by an
# NMI/exception while running as a callee below its own stack pointer
# (not yet the case in this milestone, but every later x86-64 object
# shares these flags, so it goes on the whole architecture now rather
# than needing to be revisited per file). -fshort-wchar matches UEFI's
# 16-bit CHAR16 strings. -fno-ident drops the compiler-version .comment
# section: the PE linker places it below the image base and refuses to
# link ("section below image base") if it is present.
# -maccumulate-outgoing-args is required by GCC for every object built
# with this MULTILIBFLAGS, because efi.h declares every EFI-called
# function pointer (and efi_main() itself) with the ms_abi attribute: GCC
# documents -maccumulate-outgoing-args as needed for ms_abi correctness
# on x86-64, where its default sub/add-based outgoing-argument-area
# handling around calls is not guaranteed to interact correctly with a
# function using a calling convention other than the compiler's default.
# -fno-asynchronous-unwind-tables/-fno-unwind-tables: nothing in the kernel
# unwinds, and .eh_frame adds over 120 KiB to the loaded image with every
# test option enabled.
MULTILIBFLAGS = $(CPUFLAGS) -fno-pic -mcmodel=large -mno-red-zone \
                -fshort-wchar -fno-ident -maccumulate-outgoing-args \
                -fno-asynchronous-unwind-tables -fno-unwind-tables
# --param=min-pagesize=0: the TOS vectors and system variables really live
# at low constant addresses (bios/vectors.h, tosvars.h), which GCC 12 and
# later otherwise treat as the unmapped null page (-Warray-bounds).
TOOLCHAIN_CFLAGS = -ffreestanding --param=min-pagesize=0

# See the MULTILIBFLAGS comment above. All seven objects below are kept
# on plain -fpie; none of them do the cross-translation-unit function-
# pointer-assignment pattern that makes the rest of the tree need the
# -mcmodel=large fix (verified by inspection), so nothing is lost by
# leaving them as they were. Five of the seven need to stay -fpie for a
# separate reason -- they execute across the higher-half address change
# itself: bios/machine/pc-x86_64/startup.c's efi_main(), and everything
# it calls before x86_64_relocate_higher_half() --
# x86_64_build_page_tables()/x86_64_build_physmap()/x86_64_low_to_high()
# in pgtable.c, x86_64_apply_higher_half_relocations() in pe_reloc.c,
# x86_64_pmem_init()/x86_64_pmem_highest_addr() in pmem.c, and (#332)
# gop_reserved_range() in gop.c -- called from efi_main() *after*
# x86_64_apply_higher_half_relocations() has already run, unlike its own
# gop_probe() (called earlier, before that pass, so its absolute
# references still held their as-loaded low values when it ran and
# needed no override). Under plain -mcmodel=large, that same function's
# read of gop.c's own static gop_found/gop_phys_base/gop_size would
# compile to an absolute 64-bit load -- a real relocation entry, already
# rewritten to its higher-half alias by that point, dereferenced while
# still running at the low, as-loaded address with the new page tables
# not yet live (CR3 isn't switched until x86_64_relocate_higher_half(),
# the very last thing efi_main() does) -- an immediate #PF on a
# plausible-looking but entirely wrong address, caught the hard way
# before this override was added. The remaining two are along for the
# ride rather than independently required: earlycon.c, because
# earlycon_puts() is called from every one of the five above and needs
# to work correctly on both sides of the jump for that reason (even
# though it makes no address-of-a-relocatable-symbol reference of its
# own); and memory.c, whose pc_x86_64_memory_init() is actually
# post-jump-only and would be safe either way, kept here too since it is
# a small, leaf-level early-boot file in the same directory, not worth a
# separate case.
X86_64_PIE_OBJS = obj/startup.o obj/pgtable.o obj/pe_reloc.o obj/pmem.o \
                  obj/earlycon.o obj/memory.o obj/gop.o
$(X86_64_PIE_OBJS): X86_64_PIE_OVERRIDE = -fpie -mcmodel=small
else
# The kernel can never assume a real FPU is present -- processor.S detects
# one at runtime, for userland's benefit, precisely because most m68k
# targets this builds for don't have one. Every toolchain used here has
# always defaulted to -msoft-float on its own, silently, so this was never
# needed -- until Thorsten Otto's -mfastcall-patched GCC (Kconfig's
# CONF_WITH_MFASTCALL help text), which defaults the other way once -m68020
# or later is selected (-mhard-float/-m68881 enabled), freely emitting real
# FPU instructions QEMU's -cpu m68020 (no FPU) can't execute. Pass it
# explicitly so kernel codegen never depends on a toolchain's own default.
MULTILIBFLAGS = $(CPUFLAGS) -msoft-float
ifdef CONF_WITH_MFASTCALL
MULTILIBFLAGS += -mfastcall
endif
ifdef BUILD_TOOLCHAIN_IS_ELF
TOOLCHAIN_CFLAGS = -Wa,--register-prefix-optional \
                   -fno-reorder-functions -DELF_TOOLCHAIN
endif
endif
endif

# The pTOS SDK supports fastcall. Check overrides and legacy toolchains too,
# so an incompatible compiler fails before any objects are built.
ifdef CONFIGURED
ifdef CONF_WITH_MFASTCALL
ifeq (,$(shell echo 'void f(void){}' | $(CC) $(CPUFLAGS) -x c -mfastcall -c -o /dev/null - >/dev/null 2>&1 && echo y))
$(error $(CC) does not support -mfastcall. Install ptos-sdk-m68k from https://apt.ptos.dev or the ptos-m68k Homebrew formula; see .claude/skills/toolchain-install/SKILL.md)
endif
endif
endif

# EmuTOS requires C90 with some GNU extensions.
CSTANDARD = -std=gnu90

# GCC's tree-loop-distribute-patterns pass (on by default at -O2+) pattern
# matches simple counted loops against memcpy/memset/strlen-shaped idioms
# and rewrites the loop body as a call to that library function by name.
# util/string.c's strlen() is exactly such a loop, so GCC rewrote its own
# body into a call back to the symbol "strlen" -- i.e. itself -- making it
# recursive to a depth proportional to the string length instead of the
# loop actually written.  On ARM this overran the stack into adjacent BSS
# data during boot with a sufficiently long string (issue #223).  Disabling
# the pass (rather than -fno-builtin, which also drops inlining the 192/256
# KB ROM budgets depend on) removes the substitution without the code-size
# cost.  -fno-builtin-strlen is added too, belt-and-suspenders: it targets a
# different GCC mechanism (explicit-call recognition rather than loop-body
# rewriting) and is confirmed *not* sufficient by itself against this
# specific rewrite (disassembly still showed a self-call with only this
# flag set), but costs nothing to keep alongside the pass-disabling flag in
# case a future compiler version narrows what the pass flag covers.
OTHERFLAGS = -fomit-frame-pointer -fno-common \
             -fno-tree-loop-distribute-patterns -fno-builtin-strlen
DEBUGFLAGS = $(if $(DEBUG_INFO),-g)

WARNFLAGS = -Wall -Wundef -Wmissing-prototypes -Wstrict-prototypes

GCCVERSION := $(shell $(CC) -dumpversion 2>/dev/null | cut -d. -f1)
# Add the warning flags that GCC v2 does not support.
ifneq (,$(GCCVERSION))
ifneq (2,$(GCCVERSION))
WARNFLAGS += -Wold-style-definition -Wtype-limits
endif
endif

# Header lookup follows the same order as vpath: the machine specific
# directory first, then the architecture, then the generic one.  obj/ is
# where the generated autoconf.h lives.
current_dir = $(filter-out .,$(word 1,$(subst /, ,$(dir $<))))
include_dirs = $(addprefix include/,$(arch_subdirs)) include obj \
               $(if $(current_dir),$(addprefix $(current_dir)/,$(arch_subdirs)) $(current_dir)) \
               $(if $(filter aes desk,$(current_dir)),aes/shared)
INC = $(addprefix -I,$(include_dirs))

# Automatic header dependency generation, one .d file per object.
DEPFLAGS = -MMD -MP

# Link-time optimization, see BUILD_LTO in Kconfig.machine; LTOFLAGS may be
# overridden to try other -flto variants.
ifdef BUILD_LTO
LTOFLAGS ?= -flto=auto
# On the ELF m68k toolchain the final LTO assembly must get the same local
# label fix as the per-file assembly; see tools/lto-as/as.
ifdef BUILD_TOOLCHAIN_IS_ELF
LTO_LDPREFIX = LTO_REAL_AS=$(CROSS_COMPILE)as
LTOFLAGS_LD = -B$(CURDIR)/tools/lto-as/
endif
# The 256 KiB Amiga process-address-space ROM needs cross-partition size
# optimization. Use one LTO partition for its final link.
ifeq ($(CONF_AMIGA_HIGHER_HALF)$(CONF_WITH_PROCESS_ASPACES),yy)
LTOFLAGS_LD += -flto-partition=one
endif
endif

# Whole-program pointer analysis lets GCC specialize the directory callbacks
# enough to keep all single-country 256 KiB ROMs within their size budget.
ifeq ($(TARGET_256)$(OPTIMIZE_SIZE)$(BUILD_LTO),yyy)
OPTFLAGS += -fipa-pta
endif

CFLAGS = $(MULTILIBFLAGS) $(TOOLCHAIN_CFLAGS) $(CSTANDARD) $(OPTFLAGS) $(LTOFLAGS) \
         $(if $(BUILD_LTO),-DPTOS_LTO_RUN_ALIAS) \
         $(DEBUGFLAGS) $(OTHERFLAGS) $(WARNFLAGS) $(INC)
CPPFLAGS = $(CFLAGS)

# Per-directory extra options; $(bios_copts) applies to bios/, and so on.
# The USB code is conceptually part of the BIOS and needs access to the
# BIOS private headers.  It also pulls in bdos/fs.h (via usb_global.h),
# which needs -Ifs below when CONF_WITH_XFS is set.
usb_copts = $(addprefix -Ibios/,$(arch_subdirs)) -Ibios -Ifs

# virtio_blk.c (bios/) needs the shared virtio-mmio transport header from
# util/.
bios_copts = -Iutil

# bdosmain.c's osif() dispatch hook needs the pluggable filesystem layer's
# public API from fs/, when CONF_WITH_XFS is set - as does every
# other bdos/ file that includes fs.h, since FTAB now embeds a XFS_DIRREF
# by value when that option is on.
bdos_copts = -Ifs

# fatfs.c (fs/) wraps the built-in FAT filesystem, so it needs bdos/'s
# private headers.  virtio_9p_xfs.c similarly wraps bios/virtio_9p.c's
# fid-level API, needing -Ibios.
fs_copts = -Ibdos -Ibios

# emutos.ld places the variables of obj/lowstram.o in low ST-RAM by object
# file name; LTO would move them into its own generated objects.
ifdef BUILD_LTO
obj/lowstram.o : CFLAGS += -fno-lto
endif

CFILE_FLAGS = $(strip $(CFLAGS) $($(current_dir)_copts) $(X86_64_PIE_OVERRIDE))
SFILE_FLAGS = $(strip $(CFLAGS) $($(current_dir)_sopts))

# Linker: relocation information and, for most targets, a raw binary.
LD = $(LTO_LDPREFIX) $(CC) $(MULTILIBFLAGS) $(OPTFLAGS) $(LTOFLAGS) $(LTOFLAGS_LD) -nostartfiles -nostdlib
LIBS = -lgcc

# FreeType, for the scalable fonts: a library of its own, linked into the
# image only (not into the test programs, which also use $(LIBS)), ahead
# of libgcc.  It is built by vdi/freetype/freetype.mk, included further down.
FREETYPE_LIB =
ifdef CONF_WITH_VDI_SCALABLE_FONTS
FREETYPE_LIB = obj/freetype-build/libfreetype.a
ifdef CONFIGURED
ifeq (,$(wildcard lib/freetype/src/base/ftinit.c))
$(error CONF_WITH_VDI_SCALABLE_FONTS needs FreeType: run "git submodule update --init lib/freetype", or disable the option in "make menuconfig")
endif
endif
endif
LDFLAGS = -Wl,-T,obj/emutospp.ld
PCREL_LDFLAGS = -Wl,--oformat=binary,-Ttext=0,--entry=0

ifdef ARCH_X86_64
# A PE32+ EFI application, not an EmuTOS-style ROM/RAM image: built by its
# own rule below from its own small object list, not from $(OBJECTS)/
# obj/emutospp.ld. LDFLAGS/PCREL_LDFLAGS above are unused for this arch.
EMUTOS_IMG = emutos.efi
else
ifdef ARCH_ARM
# The ARM linker script cannot produce a raw binary directly.
EMUTOS_IMG = emutos.elf
LDFLAGS += -Wl,-build-id=none
else
EMUTOS_IMG = emutos.img
endif
endif

ifneq (,$(or $(ARCH_ARM),$(MACHINE_VIRT_M68K)))
# Boot images deliberately share a load segment for code and data. The Pi
# uses a flat binary; virt-m68k's kernel sets its own MMU permissions. This
# affects boot images only, never userspace libraries or executable links.
LDFLAGS += $(shell $(CROSS_COMPILE)ld --help 2>/dev/null | \
                  grep -- '--no-warn-rwx-segments' >/dev/null && echo -Wl,--no-warn-rwx-segments)
endif

ifdef BUILD_TOOLCHAIN_IS_ELF
# The hand-written .S files carry no .note.GNU-stack section, which recent
# binutils (2.45 in the -mfastcall toolchain) warns about.  A ROM or RAM
# image has no stack permissions to set, so say so instead.
LDFLAGS += -Wl,-z,noexecstack
PCREL_LDFLAGS += -Wl,-z,noexecstack
endif

#
# TOCLEAN accumulates the names of the files to remove on "make clean".
# Temporary Makefile files are *.tmp.
#

ifneq (,$(findstring CYGWIN,$(shell uname)))
CORE = *.stackdump
else
CORE = core
endif

TOCLEAN = *~ */*~ $(CORE) *.tmp obj/*.tmp obj/*.o obj/*.d obj/*.h obj/*.c \
          obj/*.ld obj/auto.conf */*.dsm obj/x32/*

#
# GEN_SRC accumulates the generated source files.  They are built before
# anything else is compiled, and removed by "make clean".
#

GEN_SRC =

#
# The image to build
#
# Every image type derives its default name from the configuration; the
# IMAGE_NAME option overrides it.
#

ROM_IMAGE := $(if $(TARGET_192)$(TARGET_256)$(TARGET_512)$(TARGET_1024)$(TARGET_CART),y)

ifdef TARGET_192
ROMSIZE = 192
image-default = ptos192$(UNIQUE).img
MEMBOT_REFERENCE = TOS102
endif
ifdef TARGET_256
ROMSIZE = 256
image-default = ptos256$(UNIQUE).img
MEMBOT_REFERENCE = TOS162
endif
ifdef TARGET_512
ROMSIZE = 512
image-default = ptos512k.img
# The symbol file is useful when debugging this image under Hatari.
image-extra = $(basename $(IMAGE)).sym
MEMBOT_REFERENCE = TOS404
endif
ifdef TARGET_1024
ROMSIZE = 1024
image-default = ptos1024k.img
# The symbol file is useful when debugging this image under Hatari.
image-extra = $(basename $(IMAGE)).sym
MEMBOT_REFERENCE = TOS404
endif
ifdef TARGET_CART
ROMSIZE = 128
image-default = ptoscart.img
MEMBOT_REFERENCE = TOS102
endif
ifdef TARGET_PRG
image-default = ptos$(UNIQUE).prg
endif
ifdef TARGET_FLOPPY
image-default = ptos$(UNIQUE).st
endif
ifdef TARGET_SREC
image-default = $(if $(MACHINE_FIREBEE),ptosfb.s19,ptos-m548x-$(if $(CONF_WITH_BAS_MEMORY_MAP),bas,dbug).s19)
MEMBOT_REFERENCE = TOS404
endif
ifdef TARGET_AMIGA_ROM
image-default = ptos-amiga.rom
MEMBOT_REFERENCE = TOS162
endif
ifdef TARGET_AMIGA_KICKDISK
image-default = ptos-kickdisk.adf
MEMBOT_REFERENCE = TOS162
endif
ifdef TARGET_AMIGA_FLOPPY
image-default = ptos.adf
endif
ifdef TARGET_RPI_KERNEL
image-default = $(strip \
    $(if $(TARGET_RPI1),kernel.img) \
    $(if $(TARGET_RPI2),kernel7.img) \
    $(if $(TARGET_RPI3),kernel8-32.img) \
    $(if $(TARGET_RPI4),kernel7l.img))
MEMBOT_REFERENCE = TOS162
endif
ifdef TARGET_VIRT_ARM_KERNEL
image-default = virt-arm.elf
MEMBOT_REFERENCE = TOS162
endif
ifdef TARGET_VIRT_M68K_KERNEL
image-default = virt-m68k.elf
MEMBOT_REFERENCE = TOS162
endif
ifdef TARGET_PC_X86_64_EFI
image-default = pc-x86_64.efi
endif

IMAGE = $(if $(IMAGE_NAME),$(IMAGE_NAME),$(image-default))

#
# EmuCON as a program (CONF_EXTERNAL_CLI): cli/Makefile builds the standalone
# EmuCON, and the file goes on the boot drive next to the image (test-dir,
# test-hd.img, the Raspberry Pi archives).  The kernel starts it from the
# root directory as EMUCON.TOS (bios/bios.c).
#
ifeq ($(CONF_EXTERNAL_CLI),y)
EMUCON_TOS = cli/emucon.tos
image-extra += $(EMUCON_TOS)
else
EMUCON_TOS =
endif

# EmuDesk as a program (CONF_EXTERNAL_DESK), see desk/program.mk
ifeq ($(CONF_EXTERNAL_DESK),y)
EMUDESK_PRG = emudesk.prg
image-extra += $(EMUDESK_PRG)
else
EMUDESK_PRG =
endif

TOCLEAN += *.img *.map *.elf *.prg *.st *.s19 *.stc *.rom *.adf *.sym *.efi

#
# Production targets
#

.PHONY: all
all: $(IMAGE) $(image-extra)
	@echo "# $(IMAGE) is ready"
	@$(call report-memory)

# Userspace linker code must never become a kernel symbol-resolution service.
# Kconfig selects supported address-space backends; shared C code needs no
# architecture conditionals.  The initial milestone builds the core archive,
# not an executable interpreter (doc/elf-shared.txt).
ifeq ($(CONF_WITH_ELF_SHARED),y)
include lib/ldso/build.mk
endif
ifeq ($(CONF_WITH_LIBAES),y)
include lib/aes/build.mk
endif

# The reference values below have been gathered from major TOS versions,
# and are used to put the amount of RAM used by EmuTOS in perspective.
MEMBOT_TOS102 = 0x0000ca00
MEMBOT_TOS104 = 0x0000a84e
MEMBOT_TOS162 = 0x0000a832
MEMBOT_TOS206 = 0x0000ccb2
MEMBOT_TOS305 = 0x0000e6fc
MEMBOT_TOS404 = 0x0000f99c

MEMBOT_TOS102_NAME = TOS 1.02
MEMBOT_TOS104_NAME = TOS 1.04
MEMBOT_TOS162_NAME = TOS 1.62
MEMBOT_TOS206_NAME = TOS 2.06
MEMBOT_TOS305_NAME = TOS 3.05
MEMBOT_TOS404_NAME = TOS 4.04

define report-memory
MEMBOT=$(call SHELL_SYMADDR,__end_os_stram,emutos.map); \
$(if $(CONF_WITH_HIGHER_HALF),MEMBOT=$$(($$MEMBOT - 0x80000000));) \
echo "# RAM used: $$(($$MEMBOT)) bytes$(if $(MEMBOT_REFERENCE), ($$(($$MEMBOT - $(MEMBOT_$(MEMBOT_REFERENCE)))) bytes more than $(MEMBOT_$(MEMBOT_REFERENCE)_NAME)))"
endef

.PHONY: help
help:
	@echo "pTOS - Portable EmuTOS"
	@echo
	@echo "Configuration targets:"
	@echo "  <name>_defconfig  start from the configuration configs/<name>_defconfig"
	@echo "  menuconfig        edit the configuration interactively"
	@echo "  guiconfig         same, in a graphical window"
	@echo "  oldconfig         ask about the options added since the last run"
	@echo "  olddefconfig      accept the default value for every new option"
	@echo "  savedefconfig     write a minimal ./defconfig for the current .config"
	@echo "  allnoconfig       disable every optional feature"
	@echo
	@echo "Build targets:"
	@echo "  all               build the configured image (this is the default)"
	@echo "  clean             remove the generated files, keeping .config"
	@echo "  distclean         remove everything, including .config"
	@echo "  dsm               dsm.txt, an edited disassembly of the image"
	@echo "  *.dsm             disassembly of any .c or almost any .img file"
	@echo "  tools             build the host tools used by the build"
	@echo "  release           build the release archives into $(RELEASE_DIR)"
	@echo "  version           display the EmuTOS version"
	@echo
	@echo "Available configurations:"
	@$(foreach c,$(DEFCONFIGS),echo "  $(c)";)

# Display the EmuTOS version
.PHONY: version
version:
	@echo '$(VERSION)'

#
# Makefile functions
#

# Shell command to get the address of a symbol
FUNCTION_SHELL_GET_SYMBOL_ADDRESS = printf 0x%08x $$(awk '/^ *0x[^ ]* *$(1)( |$$)/{print $$1}' $(2))

# Function to get the address of a symbol into a Makefile variable
# $(1) = symbol name
# $(2) = map file name
MAKE_SYMADDR = $(shell $(call FUNCTION_SHELL_GET_SYMBOL_ADDRESS,$(1),$(2)))

# Function to get the address of a symbol into a shell variable.
# This is useful to make an action in the first line of a recipe,
# then to get the result on the second line.  Makefile variables in a
# recipe can't be used for that, because they are evaluated before
# executing all recipe lines (but after building prerequisites).
SHELL_SYMADDR = $$($(call FUNCTION_SHELL_GET_SYMBOL_ADDRESS,$(1),$(2)))

#
# Preprocess the linker script, to allow #include, #define, #if, etc.
#

obj/emutospp.ld: emutos.ld include/config.h tosvars.ld $(AUTOCONF_H)
	$(CPP) $(CPPFLAGS) -P -x c $< -o $@

#
# The kernel image itself.  The map file must be built at the same time,
# to enable one generic target to deal with all edited disassembly.
#

ifdef ARCH_X86_64
# Milestone 3 of the x86-64 port (#349): joins $(OBJECTS) like every other
# machine, instead of the small standalone boot object list milestones
# 1-2 (#330, #331) used while there was no trap dispatch or machine-hook
# layer yet for the shared bios/bdos/fs/util pipeline to run on.
#
# The link itself must still go through the PE32+ ("i386pep") linker
# emulation, not the ELF one $(LD) otherwise defaults to, and needs -pie
# so the linker emits the PE Base Relocation Table EDK II's loader
# requires (see the ARCH_X86_64 MULTILIBFLAGS comment above). --subsystem
# 10 marks the image as an EFI application; without it the default PE
# subsystem is a Windows console app, which UEFI firmware refuses to load.

# Linked directly with $(CROSS_COMPILE)ld, not through $(CC): gcc's driver
# adds --eh-frame-hdr whenever -fpie/-pie is in play (needed for the PE
# Base Relocation Table, see the MULTILIBFLAGS comment above), and that
# option is ELF-linker-only -- binutils' PE ("i386pep") backend rejects it
# outright ("unrecognized option '--eh-frame-hdr'"). Bypassing the gcc
# driver also means it never adds libgcc.a's own directory to the search
# path the way it would for an ordinary $(CC)-driven link, so -lgcc below
# needs an explicit -L for it, found the same way gcc itself would.
#
# The PE backend does not look up symbols in an archive's ELF index, so the
# FreeType library is linked as a whole (it only holds what is used anyway).
# Set PE relocation/NX compatibility explicitly; binutils defaults vary.
X86_64_LD = $(CROSS_COMPILE)ld
X86_64_LIBGCC_DIR = $(shell dirname $(shell $(CC) $(MULTILIBFLAGS) -print-libgcc-file-name))

$(EMUTOS_IMG): $(OBJECTS) $(FREETYPE_LIB)
	$(X86_64_LD) -m i386pep -pie --subsystem 10 -e efi_main \
	  --dynamicbase --high-entropy-va --nxcompat \
	  -L$(X86_64_LIBGCC_DIR) \
	  -Map=emutos.map -o $@ $(CORE_OBJ) $(LIBS) $(OPTIONAL_OBJ) \
	  $(if $(FREETYPE_LIB),--whole-archive $(FREETYPE_LIB) --no-whole-archive) $(LIBS)
else
$(EMUTOS_IMG): $(OBJECTS) $(FREETYPE_LIB) obj/emutospp.ld
	$(LD) $(CORE_OBJ) $(LIBS) $(OPTIONAL_OBJ) $(FREETYPE_LIB) $(LIBS) $(LDFLAGS) \
	  -Wl,-Map=emutos.map -o $@
	@# .data shares the read-only ROM region with .text (emutos.ld), so it
	@# must stay empty -- unless the image is loaded into RAM
	@if [ "$(EMUTOS_LIVES_IN_RAM)" != y ] && \
	    [ $$(($$(awk '/^\.data /{print $$3}' emutos.map))) -gt 0 ]; then \
	  echo "### Warning: The DATA segment is not empty."; \
	  echo "### Please examine emutos.map and use \"const\" where appropriate."; \
	fi
	@echo "# TEXT=$(call SHELL_SYMADDR,__text,emutos.map)"\
" STKBOT=$(call SHELL_SYMADDR,_stkbot,emutos.map)"\
" LOWSTRAM=$(call SHELL_SYMADDR,__low_stram_start,emutos.map)"\
" BSS=$(call SHELL_SYMADDR,__bss,emutos.map)"\
" MEMBOT=$(call SHELL_SYMADDR,__end_os_stram,emutos.map)"
endif

#
# Padded ROM images (192/256/512 KB and the 128 KB diagnostic cartridge)
#

ifdef ROM_IMAGE
$(IMAGE): $(EMUTOS_IMG) mkrom
	./mkrom pad $(ROMSIZE)k $< $@
ifdef TARGET_CART
	./mkrom stc $(EMUTOS_IMG) ptos.stc
endif
endif

# Hatari symbol file, useful with the 512 KB image
%.sym: $(EMUTOS_IMG) tools/map2sym.sh
	$(SHELL) tools/map2sym.sh emutos.map >$@

#
# Motorola S-record image, for the ColdFire boards
#

ifdef TARGET_SREC
$(IMAGE): $(EMUTOS_IMG)
	$(OBJCOPY) -I binary -O srec --change-addresses $(SREC_LMA) $< $@
endif

#
# Raspberry Pi kernel image
#

ifdef TARGET_RPI_KERNEL
$(IMAGE): $(EMUTOS_IMG)
	$(OBJCOPY) $< -O binary $@
endif

#
# QEMU virt (ARM) kernel image — passed to QEMU as an ELF, unchanged
#

ifdef TARGET_VIRT_ARM_KERNEL
$(IMAGE): $(EMUTOS_IMG)
	cp $< $@
endif

#
# QEMU virt (m68k) kernel image — passed to QEMU as an ELF, unchanged
#

ifdef TARGET_VIRT_M68K_KERNEL
$(IMAGE): $(EMUTOS_IMG)
	cp $< $@
endif

#
# x86-64 UEFI kernel image — a PE32+ EFI application, passed to firmware
# unchanged (copy it to \EFI\BOOT\BOOTX64.EFI on a FAT ESP to boot it)
#

ifdef TARGET_PC_X86_64_EFI
$(IMAGE): $(EMUTOS_IMG)
	cp $< $@
endif

#
# x32 psABI userspace test program (#334) -- a *separate* GCC invocation
# from the kernel's own -m64 EFI build above: ordinary -mx32 codegen
# produces an ELFCLASS32 program with genuine EM_X86_64 long-mode
# instructions (Linux's "x32" psABI, not IA-32 compatibility mode), linked
# as a plain freestanding ELF executable, not through the PE32+ ("i386pep")
# path $(EMUTOS_IMG) needs. See tests/x32_hello/x32_hello.c's own comment
# for what it does and why it needs no CRT/libc.
#

ifdef ARCH_X86_64
X32_CROSS_COMPILE ?= $(CROSS_COMPILE)
X32_CC = $(X32_CROSS_COMPILE)gcc

# -fno-asynchronous-unwind-tables/-fno-unwind-tables drop the .eh_frame
# segment gcc emits by default, -fcf-protection=none drops the
# .note.gnu.property one (Intel CET markers), and -Wl,--build-id=none
# drops the .note.gnu.build-id one -- each is otherwise its own PT_LOAD/
# PT_NOTE segment, and the loader (bdos/elfld.c) only ever maps the
# segments the image itself declares.  A program is mapped into its own
# address space (include/progimage.h): no two segments may share a page, which
# -z noseparate-code and -z max-page-size=0x1000 give (a read+execute segment
# holding the headers, text and read-only data, and a read+write one padded to
# a 4 KiB page; -Wl,-Ttext-segment=0x400000 is the link base, static, non-PIE
# ET_EXEC, the start of the image window, so that nothing is relocated).  A
# program linked for another address is moved into the window and relocated,
# which needs the relocation entries -Wl,-q (--emit-relocs) keeps in the file:
# x32reloc.elf below is one.
# -fno-pie/-no-pie force the ET_EXEC contract explicitly rather than
# relying on the host GCC's own default: a distro configured with PIE
# on by default would otherwise still produce ET_DYN here (-mx32 alone
# doesn't disable it), which elfld.c's loader does not expect
# (Copilot's review of #356 caught this).
#
# -Wl,-m,elf32_x86_64 names the linker's x32 output emulation
# explicitly. Without it the driver picks its own default emulation,
# which for a cross toolchain is "i386:x86-64" -- that combination is
# rejected with "i386:x64-32 architecture of input file ... is
# incompatible with i386:x86-64 output" even though x32 support is
# present and compiled (-mx32 is fine, and "x86_64-elf-ld -V" lists
# elf32_x86_64 among its supported emulations). Naming it here is
# harmless where the default already matches, and is what lets the
# Homebrew "x86_64-elf-" toolchain build this program; see
# doc/install.txt.
# Match the kernel's SSE baseline even when the host compiler defaults to v3.
# The interrupt/syscall paths preserve FXSAVE state, not AVX/XSAVE state.
X32_CFLAGS = -mx32 -march=x86-64 -ffreestanding -Wa,--noexecstack -fno-asynchronous-unwind-tables \
             -fno-unwind-tables -fcf-protection=none -fno-pie
X32_LDFLAGS_NOQ = -nostdlib -static -no-pie -Wl,--build-id=none,-z,noexecstack \
                  -Wl,-m,elf32_x86_64 -Wl,-z,max-page-size=0x1000 \
                  -Wl,-z,noseparate-code -Wl,-Ttext-segment=0x400000
X32_LDFLAGS = $(X32_LDFLAGS_NOQ) -Wl,-q

x32hello.elf: tests/x32_hello/x32_hello.c tests/x32_hello/x32_start.S tests/x32_probe/startup.h lib/ldso/startup.h
	$(X32_CC) $(X32_CFLAGS) $(X32_LDFLAGS) -o $@ $(filter %.c %.S,$^)

# The same program linked into the reserved system range: Pexec() has to
# move it to the default image base and use the relocations kept by -q.
x32reloc.elf: tests/x32_hello/x32_hello.c tests/x32_hello/x32_start.S tests/x32_probe/startup.h lib/ldso/startup.h
	$(X32_CC) $(X32_CFLAGS) $(X32_LDFLAGS) -Wl,-Ttext-segment=0x08000000 -o $@ $(filter %.c %.S,$^)

# ... and linked for another address without keeping the relocations (no -q):
# Pexec() must refuse it, not run it with every absolute address wrong.
x32noreloc.elf: tests/x32_hello/x32_hello.c tests/x32_hello/x32_start.S tests/x32_probe/startup.h lib/ldso/startup.h
	$(X32_CC) $(X32_CFLAGS) $(X32_LDFLAGS_NOQ) -Wl,-Ttext-segment=0x08000000 -o $@ $(filter %.c %.S,$^)

# ... and one with a 6 MiB bss, bigger than the old image window.
x32big.elf: tests/x32_hello/x32_hello.c tests/x32_hello/x32_start.S tests/x32_probe/startup.h lib/ldso/startup.h
	$(X32_CC) $(X32_CFLAGS) -DX32_BIG $(X32_LDFLAGS) -Wl,-Ttext-segment=0x20000000 -o $@ $(filter %.c %.S,$^)

.PHONY: x32test
x32test: x32hello.elf x32reloc.elf x32noreloc.elf x32big.elf

TOCLEAN += x32hello.elf x32reloc.elf x32noreloc.elf x32big.elf

#
# The built-in EmuCON (#398).  On x86-64 the command processor is not linked
# into the LP64 kernel: it is built here as a separate x32 executable from the
# same cli/*.c sources the other architectures use, in their standalone
# console mode (STANDALONE_CONSOLE) with X32_USERLAND selecting the ring-3
# variants of the few places that touch kernel memory, and the kernel
# embeds the result (cli/arch/x86_64/emucon_image.c) to launch as an ordinary
# ring-3 process.  Only the string and printf helpers are shared with the
# kernel (util/); cli/x32/ is its whole runtime: the syscall bindings, a
# _start that keeps the process-entry stack contract, and a static heap.
#
# -Wl,-Ttext-segment puts the ELF headers, not just the text, at the image
# base, so the first PT_LOAD starts there and no segment lies below it;
# noseparate-code keeps text and read-only data in that one R+X segment.
#
X32_CLI_CFLAGS = $(X32_CFLAGS) -fno-tree-loop-distribute-patterns \
                 -fno-builtin -fno-stack-protector -std=gnu90 -Os -Wall -Wundef
X32_CLI_LDFLAGS = -mx32 -nostdlib -static -no-pie -Wl,--build-id=none,-z,noexecstack \
                  -Wl,-m,elf32_x86_64 -Wl,-z,max-page-size=0x1000 \
                  -Wl,-z,noseparate-code -Wl,-Ttext-segment=0x400000 \
                  -Wl,-e,_start

obj/x32:
	mkdir -p $@

# The native VDI entry is a user library. It never exports a ring-0 address
# and never passes a general VDIPB across the syscall boundary.
X32_VDI_OBJ = obj/x32/vdi_client.o obj/x32/vdi_user.o obj/x32/vdi_user_raster.o obj/x32/vdi_user_draw.o
obj/x32/vdi_client.o: vdi/x32/vdi_client.c include/vdi_service.h include/vdi_user.h include/vdipb.h $(AUTOCONF_H) | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) -Iinclude -Iobj -MMD -MP -c $< -o $@
obj/x32/vdi_user.o: vdi/vdi_user.c include/vdi_user.h $(AUTOCONF_H) | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) -Iinclude -Iobj -MMD -MP -c $< -o $@
obj/x32/vdi_user_raster.o: vdi/vdi_user_raster.c include/vdi_service.h include/vdi_user.h $(AUTOCONF_H) | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) -Iinclude -Iobj -MMD -MP -c $< -o $@
obj/x32/vdi_user_draw.o: vdi/vdi_user_draw.c include/vdi_service.h $(AUTOCONF_H) | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) -Iinclude -Iobj -MMD -MP -c $< -o $@
obj/x32/libptos-vdi.a: $(X32_VDI_OBJ)
	$(X32_CROSS_COMPILE)ar rcs $@ $^
.PHONY: x32-vdi
x32-vdi: obj/x32/libptos-vdi.a

# A link-time stub for .ptos.imports consumers; never loaded as a DSO.
obj/x32/libptos-vdi.so.1: vdi/x32/vdi_import_stub.S | obj/x32
	$(X32_CC) $(X32_CFLAGS) -nostdlib -shared -Wl,-shared,-m,elf32_x86_64 \
	  -Wl,--build-id=none -Wl,-soname,libptos-vdi.so.1 -o $@ $<

obj/x32/vdi_image.ld: vdi/x32/vdi_image.ld.S include/x32vdi_image.h | obj/x32
	$(X32_CC) -E -P -x c -Iinclude $< -o $@
obj/x32/vdi_client.elf: $(X32_VDI_OBJ) obj/x32/vdi_image.ld
	$(X32_CC) -mx32 -nostdlib -static -no-pie -Wl,-m,elf32_x86_64 \
	  -Wl,--build-id=none,-z,noexecstack -Wl,-T,obj/x32/vdi_image.ld -o $@ $(X32_VDI_OBJ)
obj/x32/vdi_client.bin: obj/x32/vdi_client.elf
	$(X32_CROSS_COMPILE)objcopy -O binary $< $@
obj/vdi_image.o: obj/x32/vdi_client.bin

x32-vdi: obj/x32/libptos-vdi.so.1

# The same imported client at two application link addresses. The second
# exercises relocation into the image window and PE_LOAD into a user heap.
obj/x32/vdi-import-reloc.elf: X32_IMPORT_LINK_BASE = -Wl,-Ttext-segment=0x20000000
obj/x32/vdi-import-plt.elf: X32_IMPORT_FLAGS = -DVDI_IMPORT_PLT
obj/x32/vdi-import.elf obj/x32/vdi-import-reloc.elf obj/x32/vdi-import-plt.elf: \
  tests/x32_vdi_import/vdi_import.c tests/x32_probe/x32_probe_start.S tests/x32_probe/startup.h tests/x32_probe/exec.h lib/ldso/startup.h \
  tests/vdi_contract/vdi_roundtrip.c obj/x32/libptos-vdi.so.1 $(AUTOCONF_H) | obj/x32
	$(X32_CC) $(filter-out -fno-pie,$(X32_CLI_CFLAGS)) -fPIE -DVDI_IMPORT_TEST $(X32_IMPORT_FLAGS) -Iinclude -Iobj \
	  -nostdlib -Wl,-pie,--no-dynamic-linker,--build-id=none -Wl,-m,elf32_x86_64 \
	  -Wl,-z,max-page-size=0x1000,-z,noseparate-code -Wl,-e,_start \
	  $(X32_IMPORT_LINK_BASE) \
	  -o $@ $(filter %.c %.S,$^) -Lobj/x32 -l:libptos-vdi.so.1

obj/x32/VDIIMP.TOS: obj/x32/vdi-import.elf ptos-elf-pack
	./ptos-elf-pack --strip-shdr $< $@
obj/x32/VDIREL.TOS: obj/x32/vdi-import-reloc.elf ptos-elf-pack
	./ptos-elf-pack --strip-shdr $< $@
.PHONY: x32-vdi-import-test
obj/x32/VDIPLT.TOS: obj/x32/vdi-import-plt.elf ptos-elf-pack
	./ptos-elf-pack --strip-shdr $< $@
x32-vdi-import-test: obj/x32/VDIIMP.TOS obj/x32/VDIREL.TOS obj/x32/VDIPLT.TOS
	python3 tests/x32_vdi_import/check_imports.py obj/x32

-include $(X32_VDI_OBJ:.o=.d)


ifeq ($(CONF_WITH_CLI),y)
X32_CLI_OBJ = $(addprefix obj/x32/, cmdmain.o cmdedit.o cmdexec.o cmdint.o \
              cmdparse.o cmdutil.o cmdgetwh.o x32rt.o x32crt.o \
              doprintf.o string.o version.o)
ifeq ($(CONF_WITH_DYNAMIC_CLI),y)
X32_CLI_OBJ := $(filter-out obj/x32/x32crt.o obj/x32/doprintf.o obj/x32/string.o,$(X32_CLI_OBJ))
$(X32_CLI_OBJ): X32_CLI_CFLAGS += $(LDSO_APP_CFLAGS)
endif
$(X32_CLI_OBJ): $(AUTOCONF_H)

# EmuCON's own sources use cmd.h's standalone definitions and the cli/x32
# headers; util/ and the generated version use the kernel's.
X32_CLI_INC = -DSTANDALONE_CONSOLE -DX32_USERLAND -Icli/x32 -Icli/x32/include \
              -DCLI_VECTOR_EXEC=$(if $(CONF_WITH_CLI_VECTOR_EXEC),1,0) -Iinclude -Iobj -Icli
X32_UTIL_INC = -Iinclude/arch/x86_64 -Iinclude -Iobj -Iutil
obj/x32/doprintf.o obj/x32/string.o obj/x32/version.o: X32_CLI_INC = $(X32_UTIL_INC)

obj/x32/%.o: cli/%.c $(AUTOCONF_H) | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) $(X32_CLI_INC) -MMD -MP -c $< -o $@
obj/x32/%.o: cli/x32/%.c | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) $(X32_CLI_INC) -MMD -MP -c $< -o $@
obj/x32/%.o: cli/x32/%.S | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) $(X32_CLI_INC) -MMD -MP -c $< -o $@
obj/x32/%.o: util/%.c $(AUTOCONF_H) | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) $(X32_CLI_INC) -MMD -MP -c $< -o $@
obj/x32/version.o: obj/version.c | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) $(X32_CLI_INC) -MMD -MP -c $< -o $@

ifeq ($(CONF_WITH_DYNAMIC_CLI),y)
obj/x32/emucon.elf: $(X32_CLI_OBJ) obj/ldso/dyncrt.o obj/ldso/libptos.so
	$(X32_CC) $(LDSO_APP_LDFLAGS) -o $@ $(filter %.o,$^) -Lobj/ldso -lptos
else
obj/x32/emucon.elf: $(X32_CLI_OBJ)
	$(X32_CC) $(X32_CLI_LDFLAGS) -o $@ $^
endif

-include $(X32_CLI_OBJ:.o=.d)

# the kernel carries the executable's bytes (.incbin, which make cannot see)
obj/emucon_image.o: obj/x32/emucon.elf
endif

# The ring-3 probe program of the boot self-test (tests/x32_probe/), built and
# embedded the same way.
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
obj/x32/x32probe.elf: tests/pclone/irq_registers.S tests/x32_probe/receipt_fault.c tests/x32_probe/clone_threads.c tests/x32_probe/clone_registers.S tests/x32_probe/clone_public.c tests/x32_probe/x32_probe.c tests/x32_probe/x32_probe_start.S \
                    tests/user_callback/callback_roundtrip.c tests/user_callback/callback_registers.S \
                    tests/x32_probe/exec.h tests/x32_probe/startup.h lib/ldso/startup.h \
                    include/user_callback.h \
                    tests/vdi_contract/vdi_contract.c tests/vdi_contract/vdi_roundtrip.c \
                    include/vdi_user.h include/vdipb.h include/vdi_service.h include/userptr.h \
                    obj/x32/libptos-vdi.a include/mman.h include/pclone.h include/pexecve.h include/threadcalls.h $(AUTOCONF_H) $(X32_PROBE_LDSO) $(X32_PROBE_LDSO_HEADERS) | obj/x32
	$(X32_CC) $(X32_CLI_CFLAGS) -Iinclude -Iobj $(X32_CLI_LDFLAGS) -include $(AUTOCONF_H) -o $@ \
	  $(filter %.c %.S %.a,$^)

obj/x32probe_image.o: obj/x32/x32probe.elf
endif
endif



ifdef ARCH_X86_64
.PHONY: x32-desktop-test
x32-desktop-test: obj/libaes/DESKGEM.PRG obj/libaes/DESKCON.TOS obj/libaes/DESKACC.ACC obj/libaes/AUTORUN.TOS obj/libaes/LAUNCH.TOS
endif

.PHONY: vdi-contract-test
vdi-contract-test: $(AUTOCONF_H)
	$(filter-out -pedantic,$(NATIVECC)) -Iinclude -Iobj -DX32_USERLAND -DVDI_CONTRACT_HOST_TEST \
	  tests/vdi_contract/vdi_contract.c vdi/vdi_user.c vdi/vdi_user_raster.c vdi/vdi_user_draw.c -o obj/vdi-contract-test
	./obj/vdi-contract-test
	python3 tests/vdi_contract/check_inventory.py

TOCLEAN += obj/vdi-contract-test

#
# Amiga images
#

AMIGA_ROM = ptos-amiga.rom

ifdef TARGET_AMIGA_ROM
$(IMAGE): $(EMUTOS_IMG) mkrom
	./mkrom $(if $(CONF_AMIGA_ROM_512K),amiga-512,amiga) $< $@
endif

ifdef TARGET_AMIGA_KICKDISK
$(IMAGE): $(AMIGA_ROM) mkrom
	./mkrom amiga-kickdisk $< $@

$(AMIGA_ROM): $(EMUTOS_IMG) mkrom
	./mkrom $(if $(CONF_AMIGA_ROM_512K),amiga-512,amiga) $< $@
endif

ifdef TARGET_AMIGA_FLOPPY
$(IMAGE): amigaboot.img $(EMUTOS_IMG) mkrom
	./mkrom amiga-floppy amigaboot.img $(EMUTOS_IMG) $@

amigaboot.img: obj/amigaboot.o obj/bootram.o
	$(LD) $+ $(PCREL_LDFLAGS) -o $@

obj/amigaboot.o: obj/ramtos.h
endif

#
# Special variants of EmuTOS running in RAM instead of ROM.
# In this case, $(EMUTOS_IMG) needs to be loaded into RAM by some loader.
#

obj/ramtos.h: $(EMUTOS_IMG)
	@echo '# Generating $@'
	@printf \
'/* Generated from emutos.map */\n'\
'#define ADR_TEXT $(call MAKE_SYMADDR,__text,emutos.map)\n'\
'#define ADR_ALTRAM_REGIONS $(call MAKE_SYMADDR,_altram_regions,emutos.map)\n'\
>$@

# incbin dependencies are not automatically detected
obj/ramtos.o: $(EMUTOS_IMG)
obj/boot.o obj/bootsect.o: obj/ramtos.h

ifdef TARGET_PRG
$(IMAGE): obj/minicrt.o obj/boot.o obj/bootram.o obj/ramtos.o
	$(LD) $(if $(BUILD_TOOLCHAIN_PTOS),-mmintelf) $+ $(LIBS) -o $@ -s
endif

ifdef TARGET_FLOPPY
$(IMAGE): mkflop bootsect.img $(EMUTOS_IMG)
	./mkflop bootsect.img $(EMUTOS_IMG) $@

bootsect.img: obj/bootsect.o obj/bootram.o
	$(LD) $+ $(PCREL_LDFLAGS) -o $@
endif

#
# Misc utilities, built on demand
#
# Unlike the kernel image itself, these are ordinary user programs whose
# main() is invoked by util/arch/m68k/minicrt.S's startup code, which
# still pushes argc/argv on the stack rather than the -mfastcall
# register convention -- so, like TARGET_PRG/FLOPPY/AMIGA_FLOPPY (see
# Kconfig.machine's CONF_WITH_MFASTCALL help text), these targets can't
# be selected together with a MULTILIBFLAGS that includes -mfastcall.
# They aren't config-gated the way those targets are (built on demand,
# any time, regardless of the loaded .config), so the same restriction
# is enforced here instead, at the point they're actually requested.

ifdef CONF_WITH_MFASTCALL
date.prg dumpkbd.prg:
	$(error $@ cannot be built with CONF_WITH_MFASTCALL set: util/arch/m68k/minicrt.S's startup has not been audited for -mfastcall's register-argument convention. Disable CONF_WITH_MFASTCALL in "make menuconfig" first)
else
date.prg: obj/minicrt.o obj/doprintf.o obj/date.o
	$(LD) $(if $(BUILD_TOOLCHAIN_PTOS),-mmintelf) $+ $(LIBS) -o $@ -s

dumpkbd.prg: obj/minicrt.o obj/memmove.o obj/dumpkbd.o obj/doprintf.o \
	     obj/string.o
	$(LD) $(if $(BUILD_TOOLCHAIN_PTOS),-mmintelf) $+ $(LIBS) -o $@ -s
endif

#
# Host tools
#

TOCLEAN += bug draft erd grd ird mrd mkflop mkrom ptos-elf-pack \
           tos-lang-change temp.rsc temp.def

bug: tools/bug.c
	$(NATIVECC) $< -o $@

mkrom: tools/mkrom.c
	$(NATIVECC) $< -o $@

mkflop: tools/mkflop.c
	$(NATIVECC) $< -o $@

# post-link tool packing an ELF's load relocations for bdos/elfld.c, see
# doc/elfload.txt; not needed to build EmuTOS itself, built on demand
ptos-elf-pack: tools/ptos-elf-pack.c
	$(NATIVECC) $< -o $@

erd: tools/erd.c
	$(NATIVECC) $< -o $@
grd: tools/erd.c
	$(NATIVECC) -DGEM_RSC $< -o $@
ird: tools/erd.c
	$(NATIVECC) -DICON_RSC $< -o $@
mrd: tools/erd.c
	$(NATIVECC) -DMFORM_RSC $< -o $@

# draft reads the configuration to know whether EmuCON is included.
draft: tools/draft.c tools/draftexc.c $(AUTOCONF_H)
	$(NATIVECC) -Iobj $(filter %.c,$^) -o $@

# User tool, not needed to build EmuTOS
tos-lang-change: tools/tos-lang-change.c
	$(NATIVECC) $< -o $@

.PHONY: tools
tools: bug draft erd grd ird mrd mkflop mkrom ptos-elf-pack tos-lang-change

#
# NLS support
#

POFILES = $(wildcard po/*.po)

GEN_SRC += util/langs.c
TOCLEAN += po/messages.pot

util/langs.c: $(POFILES) po/LINGUAS bug po/messages.pot
	./bug make

po/messages.pot: bug po/POTFILES.in $(shell grep -v '^#' po/POTFILES.in)
	./bug xgettext

#
# Resource support
#

# erd/grd normally fold repeated strings ("OK", "Cancel", ...) into one
# shared 'char[]' array referenced from every object that uses them. That
# array can only be initialized from a real string literal.  In a
# multi-language (CONF_WITH_NLS) build the resource sources are translated
# with 'bug translate all' (see the NLS support section below), which turns
# every N_(...) into a numeric message id disguised as a pointer -- valid
# for initializing a 'const char *', not a 'char[]'.  -n disables the shared
# table so each object gets its own N_()-wrapped pointer instead.
ifeq (,$(UNIQUE))
NOSHAREARG = -n
endif

DESKRSC_BASE = desk/desktop
DESKRSCGEN_BASE = desk/desk_rsc
GEMRSC_BASE = aes/gem
GEMRSCGEN_BASE = aes/shared/gem_rsc
# Also retire artifacts left by builds before the generated source moved.
TOCLEAN += aes/gem_rsc.c aes/gem_rsc.h obj/desk/gem_rsc.o obj/desk/gem_rsc.d
ICONRSC_BASE = desk/icon
ICONRSCGEN_BASE = desk/icons
MFORMRSC_BASE = aes/mform
MFORMRSCGEN_BASE = aes/mforms
GEN_SRC += $(DESKRSCGEN_BASE).c $(DESKRSCGEN_BASE).h \
           $(GEMRSCGEN_BASE).c $(GEMRSCGEN_BASE).h \
           $(ICONRSCGEN_BASE).c $(ICONRSCGEN_BASE).h \
           $(MFORMRSCGEN_BASE).c $(MFORMRSCGEN_BASE).h

$(DESKRSCGEN_BASE).c $(DESKRSCGEN_BASE).h &: draft erd $(DESKRSC_BASE).rsc $(DESKRSC_BASE).def
	./draft $(DESKRSC_BASE) temp
	./erd $(NOSHAREARG) -pdesk temp $(DESKRSCGEN_BASE)
$(GEMRSCGEN_BASE).c $(GEMRSCGEN_BASE).h &: grd $(GEMRSC_BASE).rsc $(GEMRSC_BASE).def
	./grd $(NOSHAREARG) $(GEMRSC_BASE) $(GEMRSCGEN_BASE)
$(ICONRSCGEN_BASE).c $(ICONRSCGEN_BASE).h &: ird $(ICONRSC_BASE).rsc $(ICONRSC_BASE).def
	./ird -picon $(ICONRSC_BASE) $(ICONRSCGEN_BASE)
$(MFORMRSCGEN_BASE).c $(MFORMRSCGEN_BASE).h &: mrd $(MFORMRSC_BASE).rsc $(MFORMRSC_BASE).def
	./mrd -pmform $(MFORMRSC_BASE) $(MFORMRSCGEN_BASE)

#
# Set up files in preparation for 'bug update'
#

.PHONY: bugready
bugready: bug erd grd
	./erd $(NOSHAREARG) -pdesk $(DESKRSC_BASE) $(DESKRSCGEN_BASE)
	./grd $(NOSHAREARG) $(GEMRSC_BASE) $(GEMRSCGEN_BASE)
	./bug xgettext

#
# Mono-country translated EmuTOS: translate the sources only when the
# language is not 'us' and a single-country image is requested.
#
# When the '.tr.c' files are present, the '.o' files are compiled from them
# because the '%.o: %.tr.c' rule comes before the normal '%.o: %.c' rule.
# Changing the country removes both the '.o' files (to force rebuilding
# them) and the '.tr.c' files, otherwise switching from fr to us would
# falsely keep the French translations.  See the obj/country target below.
#

TRANS_CSRC = $(shell sed -e '/^[^a-z]/d' <po/POTFILES.in)
TRANS_SRC = $(subst .c,.tr.c,$(TRANS_CSRC))

TOCLEAN += */*.tr.c obj/country

ifneq (,$(UNIQUE))
ifneq (us,$(ETOSLANG))
TRANSLATE = 1
endif
endif

$(EMUTOS_IMG): $(TRANS_SRC)

ifdef TRANSLATE
obj/%.o : %.tr.c
	$(CC) $(CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

%.tr.c : %.c po/$(ETOSLANG).po bug po/LINGUAS obj/country
	./bug translate $(ETOSLANG) $<
else ifeq (,$(UNIQUE))
obj/%.o : %.tr.c
	$(CC) $(CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

# Multi-language (CONF_WITH_NLS) image: util/nls.c's etos_gettext() indexes
# a per-language offset table directly, so every _()/N_() call site must be
# rewritten at build time to carry the numeric message id instead of the
# original string -- that's what 'bug translate all' does.  All of
# po/POTFILES.in is translated in a single pass (a grouped target, so make
# only runs the recipe once) because message ids come from po/messages.pot
# and must stay consistent across every translated file, exactly as they do
# in the offset tables 'bug make' writes to util/langs.c.
$(TRANS_SRC) &: po/messages.pot bug po/LINGUAS $(TRANS_CSRC) obj/country
	./bug translate all $(TRANS_CSRC)
else
# A '.d' generated for a translated country names the '.tr.c' as the source
# of its '.o'.  -MMD -MP only writes the phony targets that keep a deleted
# *header* from breaking the build; the source itself never gets one, so
# without a rule for the '.tr.c' make stops at "No rule to make target
# 'bios/bios.tr.c'" as soon as an untranslated country follows a translated
# one -- which is what every "make release" does when it walks the
# countries.  Deleting the stale '.d' is not enough, because make has read
# it long before any recipe runs.
#
# An empty rule is exactly what -MP would have emitted: the missing '.tr.c'
# counts as made, and the '.o' is rebuilt from the plain '.c'.
$(TRANS_SRC): ;
endif

# obj/country contains the current values of $(COUNTRY) and $(UNIQUE).
# Whenever it changes, the stale translated sources and objects are
# removed, even without doing a full rebuild.
#
# The generated dependency file goes with them: it describes a '.tr.c' that
# no longer exists, so leaving it behind would be a trap for the next reader.
# See the empty rule for $(TRANS_SRC) above for why removing it here cannot
# be what keeps the build working.

# A phony target is never up to date, so the recipe below always runs.
# If it does not touch obj/country, the target is considered up to date.
.PHONY: always-execute-recipe

obj/country: always-execute-recipe | obj
	@echo $(COUNTRY) $(UNIQUE) > last.tmp; \
	if [ -e $@ ]; \
	then \
	  if cmp -s last.tmp $@; \
	  then \
	    rm last.tmp; \
	    exit 0; \
	  fi; \
	fi; \
	echo "echo $(COUNTRY) $(UNIQUE) > $@"; \
	mv last.tmp $@; \
	for i in $(TRANS_SRC); \
	do \
	  j=obj/`basename $$i tr.c`o; \
	  d=obj/`basename $$i tr.c`d; \
	  echo "rm -f $$i $$j $$d"; \
	  rm -f $$i $$j $$d; \
	done

#
# i18nconf.h - the parts of the localization that need symbolic names
# (CONF_KEYB is #defined to KEYB_US, itself #defined elsewhere) and are
# therefore not generated by the configuration system.
#

GEN_SRC += include/i18nconf.h

ifneq (,$(UNIQUE))
include/i18nconf.h: obj/country
	@echo '# Generating $@ with CONF_LANG="$(ETOSLANG)" CONF_KEYB=KEYB_$(ETOSKEYB) CONF_CHARSET=CHARSET_$(ETOSCSET)'
	@rm -f $@; touch $@
	@echo '#define CONF_MULTILANG 0' >> $@
	@echo '#define CONF_WITH_NLS 0' >> $@
	@echo '#define CONF_LANG "$(ETOSLANG)"' >> $@
	@echo '#define CONF_KEYB KEYB_$(ETOSKEYB)' >> $@
	@echo '#define CONF_CHARSET CHARSET_$(ETOSCSET)' >> $@
	@echo "#define CONF_IDT ($(ETOSIDT))" >> $@
else
include/i18nconf.h: obj/country
	@echo '# Generating $@ with CONF_MULTILANG=1'
	@rm -f $@; touch $@
	@echo '#define CONF_MULTILANG 1' >> $@
	@echo '#define CONF_WITH_NLS 1' >> $@
endif

#
# ctables.h - the country tables, generated from country.mk, and only
# included in bios/country.c
#

GEN_SRC += bios/ctables.h

bios/ctables.h: country.mk tools/genctables.awk
	awk -f tools/genctables.awk < country.mk > $@

#
# OS header
#

GEN_SRC += bios/header.h

bios/header.h: tools/mkheader.awk obj/country version.mk
	awk -f tools/mkheader.awk $(COUNTRY) $(MAJOR_VERSION) $(MINOR_VERSION) $(FIX_VERSION) $(UNOFFICIAL) > $@

#
# Version string
#

GEN_SRC += obj/version.c

# This temporary file is always generated
obj/version2.c: | obj
	@echo '/* Generated from Makefile */' > $@
	@echo 'const char version[] = "$(VERSION)";' >> $@

# If the official version file is different than the temporary one, update it
obj/version.c: obj/version2.c
	@if ! cmp -s $@ $< ; then \
	  echo '# Updating $@ with VERSION=$(VERSION)' ; \
	  cp $< $@ ; \
	fi ; \
	rm $<

#
# Build rules
#
# The little black magic here allows e.g. $(bios_copts) to specify
# additional options for the C sources in bios/, and $(vdi_sopts) to
# specify additional options for the assembler sources in vdi/.
#

obj:
	@mkdir -p obj

ifdef ARCH_M68K
ifdef BUILD_TOOLCHAIN_IS_ELF
M68K_LOCAL_LABEL_FIX = tools/fix-m68k-local-labels.py

obj/%.o : %.c $(M68K_LOCAL_LABEL_FIX) | obj
	$(CC) $(CFILE_FLAGS) $(DEPFLAGS) -MF $(@:.o=.d) -MT $@ -S $< -o $@.s
	python3 $(M68K_LOCAL_LABEL_FIX) $@.s $@.fixed.s
	$(CC) $(SFILE_FLAGS) -x assembler -c $@.fixed.s -o $@
	rm -f $@.s $@.fixed.s
else
obj/%.o : %.c | obj
	$(CC) $(CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@
endif
else
obj/%.o : %.c | obj
	$(CC) $(CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@
endif

obj/%.o : %.S | obj
	$(CC) $(SFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

# FreeType, after the rules above as it uses $(M68K_LOCAL_LABEL_FIX).
ifdef CONF_WITH_VDI_SCALABLE_FONTS
include vdi/freetype/freetype.mk
endif

%.dsm : %.c
	$(CC) $(CFILE_FLAGS) -S $< -o $@

# The version string is generated into obj/, which is not in the vpath.
obj/version.o: obj/version.c
	$(CC) $(CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

# Objects that are not part of the image itself, but are linked into the
# RAM TOS loaders and into the small utility programs.
EXTRA_OBJ = obj/minicrt.o obj/boot.o obj/bootram.o obj/ramtos.o \
            obj/bootsect.o obj/amigaboot.o obj/date.o obj/dumpkbd.o

# Only when the AES is built: it describes aes/struct.h, whose uda holds
# AES_STACK_SIZE longs, and the configuration only defines AES_STACK_SIZE
# when CONF_WITH_AES is set.  Generating it unconditionally breaks the
# configurations that leave the AES out, such as the diagnostic cartridge.
ifdef CONF_WITH_AES
GEN_SRC += aes/asm_struct_gen.h

aes/asm_struct_gen.h: aes/gen_asm_defines.c $(AUTOCONF_H)
	$(CC) $(CFILE_FLAGS) -fno-lto -S $< -o - | grep '^#define' > $@
endif

#
# We don't generate this automatically, because it might be processed by
# the wrong compiler when a non-m68k machine is configured.
#
include/arch/m68k/lineaasm.h: vdi/gen_asm_defines.c include/lineavars.h | obj
ifdef ARCH_M68K
	@$(CC) $(CFILE_FLAGS) -fno-lto -S $< -o obj/lineaasm.s
	@grep '^#define' obj/lineaasm.s > obj/lineaasm.h
	@cmp -s obj/lineaasm.h $@ || { echo "error: regenerate $@ with the selected m68k compiler" >&2; diff -u $@ obj/lineaasm.h; exit 1; }
	@touch $@
else
	@echo "error: validate $@ under an m68k configuration" >&2
	@exit 1
endif

#
# Generic dsm handling
#

TOCLEAN += *.dsm dsm.txt

%.dsm: %.map %.img
	vma=`sed -e '/^\.text/!d;s/[^0]*//;s/ .*//;q' $<`; \
	$(OBJDUMP) --target=binary --architecture=$(if $(ARCH_ARM),arm,m68k) \
	  --adjust-vma=$$vma -D $*.img \
	  | sed -e '/^ *[0-9a-f]*:/!d;s/^   /000/;s/^  /00/;s/:	/: /' > dsm.tmp
	sed -e '/^ *0x/!d;s///;s/  */:  /' $< > map.tmp
	cat dsm.tmp map.tmp | LC_ALL=C sort > $@
	rm -f dsm.tmp map.tmp

dsm.txt: emutos.dsm
	cp $< $@

.PHONY: dsm
dsm: dsm.txt

.PHONY: show
show: dsm.txt
	cat dsm.txt

#
# indent - indents the files except when there are warnings
# checkindent - check for indent warnings, but do not alter files
#

INDENT = indent -kr
INDENTFILES = bdos/*.c bios/*.c util/*.c tools/*.c desk/*.c aes/*.c vdi/*.c

.PHONY: checkindent
checkindent:
	@err=0 ; \
	for i in $(INDENTFILES) ; do \
		$(INDENT) <$$i 2>err.tmp >/dev/null; \
		if test -s err.tmp ; then \
			err=`expr $$err + 1`; \
			echo in $$i:; \
			cat err.tmp; \
		fi \
	done ; \
	rm -f err.tmp; \
	if [ $$err -ne 0 ] ; then \
		echo indent issued warnings on $$err 'file(s)'; \
		false; \
	else \
		echo done.; \
	fi

.PHONY: indent
indent:
	@err=0 ; \
	for i in $(INDENTFILES) ; do \
		$(INDENT) <$$i 2>err.tmp | expand >indent.tmp; \
		if ! test -s err.tmp ; then \
			if ! cmp -s indent.tmp $$i ; then \
				echo indenting $$i; \
				mv $$i $$i~; \
				mv indent.tmp $$i; \
			fi \
		else \
			err=`expr $$err + 1`; \
			echo in $$i:; \
			cat err.tmp; \
		fi \
	done ; \
	rm -f err.tmp indent.tmp; \
	if [ $$err -ne 0 ] ; then \
		echo $$err 'file(s)' untouched because of warnings; \
		false; \
	fi

#
# gitready
#

# Check the sources charset (no automatic fix)
.PHONY: charset
charset:
	@echo "# All the files below should use charset=utf-8"
	find . -type f '!' -path '*/.git/*' '!' -path './obj/*' '!' -path './*.img' '!' -path './?rd*' '!' -path './draft*' '!' -path './bug*' '!' -path './mkrom*' '!' -name '*.def' '!' -name '*.rsc' '!' -name '*.icn' '!' -name '*.po' -print0 | xargs -0 file -i |grep -v us-ascii

.PHONY: gitready
gitready:
	tools/check-gitready.sh

#
# ColdFire autoconverted sources.
# They are not generated automatically.
# To regenerate them, type "make coldfire-sources".
# You will need the PortAsm/68K for ColdFire tool from MicroAPL.
# See http://www.microapl.co.uk/Porting/ColdFire/pacf_download.html
#

PORTASM = pacf
PORTASMFLAGS = -blanks on -core v4 -hardware_divide -hardware_mac -a gnu -out_syntax standard -nowarning 402,502,900,1111,1150 -noerrfile

GENERATED_COLDFIRE_SOURCES = vdi/arch/coldfire/vdi_tblit.S

.PHONY: coldfire-sources
coldfire-sources:
	rm -f $(GENERATED_COLDFIRE_SOURCES)
	$(MAKE) firebee_defconfig
	$(MAKE) $(GENERATED_COLDFIRE_SOURCES)

# Intermediate target (intermediate files are automatically removed)
TOCLEAN += vdi/*_preprocessed.*
vdi/%_preprocessed.s: vdi/%.S
	$(CPP) $(CFILE_FLAGS) $< -o $@

vdi/%_cf.S: vdi/%_preprocessed.s
	cd $(<D) && $(PORTASM) $(PORTASMFLAGS) -o $(@F) $(<F)
	dos2unix $@
	sed -i $@ \
		-e "s:\.section\t.bss,.*:.bss:g" \
		-e "s:\( \|\t\)bsr\(  \|\..\):\1jbsr :g" \
		-e "s:\( \|\t\)bra\(  \|\..\):\1jra  :g" \
		-e "s:\( \|\t\)beq\(  \|\..\):\1jeq  :g" \
		-e "s:\( \|\t\)bne\(  \|\..\):\1jne  :g" \
		-e "s:\( \|\t\)bgt\(  \|\..\):\1jgt  :g" \
		-e "s:\( \|\t\)bge\(  \|\..\):\1jge  :g" \
		-e "s:\( \|\t\)blt\(  \|\..\):\1jlt  :g" \
		-e "s:\( \|\t\)ble\(  \|\..\):\1jle  :g" \
		-e "s:\( \|\t\)bcc\(  \|\..\):\1jcc  :g" \
		-e "s:\( \|\t\)bcs\(  \|\..\):\1jcs  :g" \
		-e "s:\( \|\t\)bpl\(  \|\..\):\1jpl  :g" \
		-e "s:\( \|\t\)bmi\(  \|\..\):\1jmi  :g" \
		-e "s:\( \|\t\)bhi\(  \|\..\):\1jhi  :g" \
		-e "s:\( \|\t\)blo\(  \|\..\):\1jlo  :g" \
		-e "s:\( \|\t\)bhs\(  \|\..\):\1jhs  :g" \
		-e "s:\( \|\t\)bls\(  \|\..\):\1jls  :g" \
		-e "s:\( \|,\)0(%:\1(%:g"

#
# Standalone EmuCON, built by cli/Makefile
#

TOCLEAN += cli/version.c cli/*.o cli/*.tos cli/.arch-*

#
# The targets for building a release are in a separate file
#

include release.mk

#
# Local Makefile, not imported into Git
#

ifneq (,$(wildcard local.mk))
include local.mk
endif

#
# Regression test harness
#
# The test harness is a standalone ELF (ARM) or TOS executable (m68k)
# that runs under pTOS and exercises regression tests.  It is NOT
# linked into the OS image; instead it is placed on a raw HD image
# together with an emudesk.inf that autoruns it on boot.
#

TEST_DESTDIR = tests/destdata/TESTS

# The font of the scalable font tests (#579), on the disk as
# \GEMSYS\FONTS\PTOSTEST.TTF where the built-in GDOS looks, with its licence
TEST_FONT_STAGE = obj/test-fonts/GEMSYS
TEST_FONT_FILES = $(TEST_FONT_STAGE)/FONTS/PTOSTEST.TTF $(TEST_FONT_STAGE)/FONTS/PTOSTES2.TMP $(TEST_FONT_STAGE)/FONTS/LICENSE.TXT
TEST_HD_SIZE = 4194304            # 4 MiB, must be power of two for QEMU

# libcmini provides the C library, OS bindings (Fsfirst, Pterm, …) and
# startup code for the standalone test harness.
#
# Its own Makefile defaults BUILDDIR to "build" inside itself, which would
# leave build output sitting in the lib/libcmini submodule's working tree
# (showing up as untracked content in its own git status). Every
# "$(MAKE) -C $(LIBCMINI_DIR)" invocation below overrides BUILDDIR to an
# absolute path under pTOS's own obj/ instead, so the submodule checkout
# stays clean; $(abspath ...) is required since -C changes directory
# before BUILDDIR is evaluated, so a relative path would resolve inside
# lib/libcmini rather than against the pTOS tree.
LIBCMINI_DIR  = lib/libcmini
LIBCMINI_INC  = $(LIBCMINI_DIR)/include
LIBCMINI_BUILDDIR = $(abspath obj/libcmini-build)
LIBCMINI_MAKE = $(MAKE) -C $(LIBCMINI_DIR) BUILDDIR=$(LIBCMINI_BUILDDIR) \
    CROSSPREFIX=$(if $(ARCH_X86_64),$(X32_CROSS_COMPILE),$(CROSS_COMPILE))
ifdef ARCH_M68K
# Pass only the allocator: libcmini supplies its own CPU and ABI flags.
LIBCMINI_MAKE += ARCH_CFLAGS="$(M68K_LRA_FLAGS)"
endif
ifdef ARCH_X86_64
# libcmini's x86-64 port is the x32 userland: built with the same compiler and
# flags as the other x32 programs (X32_CROSS_COMPILE/X32_CFLAGS), not the
# x86_64-linux-gnux32- prefix its own Makefile assumes.  -ffreestanding is
# left out: libcmini's abort() must stay noreturn for -Werror.
LIBCMINI_MAKE += ARCH_CFLAGS="-fno-pie -fcf-protection=none -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-stack-protector"
endif
LIBCMINI_OBJDIR = $(LIBCMINI_BUILDDIR)/./objs
LIBCMINI_CRT0 = $(LIBCMINI_OBJDIR)/minicrt0.o
LIBCMINI_LIB  = $(LIBCMINI_BUILDDIR)/./libcmini.a
LIBCMINI_STAMP = $(LIBCMINI_BUILDDIR)/.ptos-config-stamp
LIBCMINI_BUILD_ID = $(LIBCMINI_DEFCONFIG):$(if $(ARCH_X86_64),$(X32_CROSS_COMPILE),$(CROSS_COMPILE)):$(M68K_LRA_FLAGS)

# Build libcmini from the submodule.  The defconfig is arch-specific; for
# m68k we use mintelf_defconfig, which produces ELF-compatible objects
# that also work as a.out with --emit-relocs.  ABI details that are
# specific to pTOS (e.g. the ARM float ABI) live in libcmini's own
# defconfig/build, not here: this Makefile only picks which defconfig to
# load.
ifdef ARCH_ARM
LIBCMINI_DEFCONFIG = ptos_arm_defconfig
else ifdef ARCH_X86_64
LIBCMINI_DEFCONFIG = ptos_x86_64_defconfig
else
LIBCMINI_DEFCONFIG = mintelf_defconfig
endif

# libcmini's build/ directory is a single flat path (build/./libcmini.a)
# that isn't parameterized by architecture or defconfig, so switching
# between e.g. ptos_arm_defconfig and mintelf_defconfig across two builds
# would otherwise leave a stale libcmini.a from the *previous* arch sitting
# at a path Make considers up to date -- Make's staleness check has no way
# to know the desired configuration changed, since that's not expressed as
# a file it tracks.
#
# LIBCMINI_STAMP makes that configuration state an explicit, trackable
# file: it depends on the always-out-of-date FORCE target, so its recipe
# runs on every invocation and actually compares the desired defconfig
# against the one last applied, cleaning and reconfiguring only on a real
# mismatch. The stamp file's mtime -- and therefore whether it forces
# $(LIBCMINI_LIB) to rebuild -- only changes when that comparison finds a
# real mismatch, not on every invocation.
#
# The comparison is against the defconfig *file's content*, not just its
# name: comparing names alone would miss a defconfig whose content changed
# underneath an unchanged selection (e.g. a submodule bump that edits
# configs/ptos_arm_defconfig without touching any sources/*.c or
# sources/arch/$(ARCH)/*.S -- $(LIBCMINI_LIB)'s own prerequisites, so
# nothing else would notice either). Reproduced directly: with the name
# comparison alone, editing that file's content and rebuilding without
# touching LIBCMINI_DEFCONFIG left lib/libcmini/.config -- and therefore
# libcmini.a -- silently built from the stale content.
.PHONY: FORCE
FORCE:

# lib/libcmini is a git submodule: a plain "git clone" without
# --recurse-submodules (or before "git submodule update --init") leaves
# $(LIBCMINI_DIR) present but empty, and every rule below that invokes
# "$(MAKE) -C $(LIBCMINI_DIR)" would then fail with a generic nested-make
# error ("No rule to make target ...") that gives no hint what's actually
# wrong. Gate on the submodule's own Makefile so the real problem is
# reported once, up front, instead.
$(LIBCMINI_DIR)/Makefile:
	@echo "$@ not found -- run 'git submodule update --init' first" >&2
	@exit 1

$(LIBCMINI_STAMP): FORCE | obj $(LIBCMINI_DIR)/Makefile
	@mkdir -p $(dir $@)
	@want="$(LIBCMINI_BUILD_ID):$$(cat $(LIBCMINI_DIR)/configs/$(LIBCMINI_DEFCONFIG))"; \
	have=$$(cat $@ 2>/dev/null || true); \
	if [ "$$want" != "$$have" ]; then \
	    echo "  LIBCMINI-CONFIG $(LIBCMINI_DEFCONFIG)"; \
	    $(LIBCMINI_MAKE) clean; \
	    $(LIBCMINI_MAKE) $(LIBCMINI_DEFCONFIG); \
	    printf '%s' "$$want" > $@; \
	fi

# Only the one library and the one startup object the test programs link are
# requested, not libcmini's "libs startups": those build every multilib
# variant the toolchain offers (68020-60, ColdFire, -mshort, ... on m68k), none
# of which the test programs use.
$(LIBCMINI_LIB): $(LIBCMINI_STAMP) $(wildcard $(LIBCMINI_DIR)/sources/*.c $(LIBCMINI_DIR)/sources/arch/$(ARCH)/*.S) | obj $(LIBCMINI_DIR)/Makefile
	@echo '  LIBCMINI'
	@$(LIBCMINI_MAKE) $(LIBCMINI_LIB) $(LIBCMINI_CRT0)

$(LIBCMINI_CRT0): $(LIBCMINI_LIB)

ifdef ARCH_X86_64
ifeq ($(CONF_WITH_CLI_VECTOR_EXEC),y)
ifneq ($(CONF_WITH_DYNAMIC_CLI),y)
# Share libcmini's standard ELF entry with the static console. Its own CRT
# shim also accepts the basepage entry used when the kernel embeds the image.
obj/x32/emucon.elf: $(LIBCMINI_LIB)
endif
endif
endif

#
# EmuCON as a program (CONF_EXTERNAL_CLI): cli/Makefile builds the standalone
# EmuCON, against the libcmini that is built here, and the file goes on the
# boot drive next to the image (see the top of this file).
#
ifeq ($(CONF_EXTERNAL_CLI),y)
ifdef ARCH_X86_64
# the x32 EmuCON, built with the rest of the x32 programs (above)
# FORCE, and a copy only when it differs: "make -C cli" may have left a
# standalone ARM or m68k executable there, which a timestamp test cannot tell
# from a good one.  The stamps go so that build starts over, too.
$(EMUCON_TOS): FORCE obj/x32/emucon.elf
	@cmp -s obj/x32/emucon.elf $@ || { rm -f cli/.arch-*; cp obj/x32/emucon.elf $@; }
else
EMUCON_MAKE = $(MAKE) -s -C cli CC=$(CC) ARCH=$(if $(ARCH_ARM),arm,m68k) \
    BUILD_M68K_LRA=$(if $(M68K_LRA_FLAGS),y,n) \
    CLI_SSYSTEM=$(if $(filter y,$(CONF_WITH_USER_ASPACE)),1,0) \
    CLI_VECTOR_EXEC=$(if $(CONF_WITH_CLI_VECTOR_EXEC),1,0) \
    M68K_ELF=$(BUILD_TOOLCHAIN_ELF) \
    M68K_PRG_FLAGS="$(if $(BUILD_TOOLCHAIN_PTOS),-mmintelf)" \
    CROSS_COMPILE=$(CROSS_COMPILE) LIBCMINI_BUILDDIR=$(LIBCMINI_BUILDDIR) \
    NLS=1 BUG=$(abspath bug)
# FORCE: cli/emucon.tos is also what "make -C cli" leaves there for another
# ARCH or NLS, so the sub-make always gets to compare the build identity (the
# stamp) and its own dependencies; the file's time only changes when it builds.
$(EMUCON_TOS): FORCE $(wildcard cli/*.c cli/*.h cli/*.S cli/Makefile cli/potfiles.in) po/LINGUAS $(POFILES) bug version.mk $(AUTOCONF_H) $(LIBCMINI_LIB)
	@echo '  EMUCON'
	+@$(EMUCON_MAKE)
endif
endif

#
# EmuDesk as a program (CONF_EXTERNAL_DESK): emudesk.prg, built here from the
# objects of desk/build.mk's desk-prog-y (desk/program.mk), goes on the boot
# drive next to the image as EMUDESK.PRG.
#
ifeq ($(CONF_EXTERNAL_DESK),y)
include desk/program.mk
endif

ifdef CONF_WITH_REGRESSION_TESTS

# Auto-discover test suites: each tests/<name>/<name>.c provides test_<name>().
# tests/*/ also holds a few older, standalone Hatari-driven tests (e.g.
# cookies/, bioscon/) whose source file doesn't match their directory name
# and which aren't wired into this libcmini-based harness -- filter to
# directories that actually have a tests/<name>/<name>.c, not just any .c.
TEST_SUITES := $(sort $(foreach d,$(patsubst tests/%/,%,$(wildcard tests/*/)),\
                 $(if $(wildcard tests/$(d)/$(d).c),$(d))))

# pie_load launches a separate PIE executable (pie_probe.c, built below)
# via Pexec() to exercise the ELF loader's ET_DYN support, which only
# exists when CONF_WITH_ELF_LOADER is enabled -- without it, Pexec()
# can't recognize that executable's format at all, so the suite would
# just fail on an unsupported configuration instead of testing anything.
ifndef CONF_WITH_ELF_LOADER
TEST_SUITES := $(filter-out pie_load load_fail broad_va,$(TEST_SUITES))
endif

# shared_vm tests shared-VM Pexec 4/104, which only m68k MMU kernels with the
# native scheduler have (CONF_WITH_SHARED_VM_PEXEC). It stages its probe as a
# PRG, which the legacy m68k-elf toolchain cannot link.
ifneq ($(CONF_WITH_SHARED_VM_PEXEC),y)
TEST_SUITES := $(filter-out shared_vm,$(TEST_SUITES))
else ifdef BUILD_TOOLCHAIN_ELF
TEST_SUITES := $(filter-out shared_vm,$(TEST_SUITES))
endif

# ptos_reloc_load launches two separate executables (reloc_probe.c, built
# below, linked twice with different flags -- see TEST_PTOS_RELOC_LDFLAGS/
# TEST_PTOS_RELOC_LDFLAGS2 below) packed into the compact PT_PTOS_RELOC
# format via Pexec(), to exercise bdos/elfld.c's elf_relocate_ptos() --
# needs CONF_WITH_ELF_LOADER for the same reason pie_load does. The same
# object file links as either a fixed-base ET_EXEC with --emit-relocs
# (REL-encoded on ARM, RELA-encoded on m68k and x32 -- they differ only in
# relocation *encoding* here, all still name the DIR32 relocation type
# directly, value already resolved into the slot at link time) or a PIE
# ET_DYN with -pie --no-dynamic-linker (RELATIVE, value only in r_addend
# on the RELA architectures m68k and x32, already in the slot on ARM's REL)
# -- so between the two link shapes, on all three architectures, this suite
# exercises every combination elf_relocate_ptos()/ptos-elf-pack support:
# REL+DIR32, REL+RELATIVE, RELA+DIR32, and RELA+RELATIVE (including the
# addend-materialisation ptos-elf-pack does at pack time for that last case).
TEST_WITH_PTOS_RELOC := $(CONF_WITH_ELF_LOADER)
ifndef TEST_WITH_PTOS_RELOC
TEST_SUITES := $(filter-out ptos_reloc_load,$(TEST_SUITES))
endif

# isolation shows from user mode what the per-process address spaces keep out
# (ISOPROBE.TOS, built below, makes the forbidden accesses); there is nothing
# to show where the processes share one address space, and x32 has its own
# ring-3 probe at boot.
ifndef CONF_WITH_USER_ASPACE
TEST_SUITES := $(filter-out isolation broad_va,$(TEST_SUITES))
endif
ifndef CONF_WITH_MMAP
TEST_SUITES := $(filter-out broad_va,$(TEST_SUITES))
endif
ifdef ARCH_X86_64
TEST_SUITES := $(filter-out isolation,$(TEST_SUITES))
endif

# nested_exec launches chains of NESTCH.TOS (built below) by synchronous
# Pexec from a managed THREAD (#713): without the native scheduler there is no
# such THREAD, and nothing to associate a nested execution with.
ifndef CONF_WITH_MULTITHREADING
TEST_SUITES := $(filter-out nested_exec,$(TEST_SUITES))
endif

# Shutdown() is an option (the small ROMs have no room for it)
ifndef CONF_WITH_GEMDOS_SHUTDOWN
TEST_SUITES := $(filter-out shutdown_args,$(TEST_SUITES))
endif

# Standalone boot probes and the host/x32 contract checks are not ptest
# suites, so they must never be linked into runtests.tos.
TEST_SUITES := $(filter-out x32_hello x32_probe vdi_contract x32_vdi_import user_callback,$(TEST_SUITES))

# raster_copy and text_blit draw through the VDI, which x86-64 refuses to user
# processes until #548 (and tools/pBench/gem.c, their bindings, has none for
# it), so they are left out there.
ifdef ARCH_X86_64
TEST_SUITES := $(filter-out raster_copy text_blit,$(TEST_SUITES))
endif

GEN_SRC += tests/run_tests.c

# Also depends on $(AUTOCONF_H): TEST_SUITES (and therefore this file's
# content, e.g. whether pie_load is registered) is filtered by
# CONF_WITH_ELF_LOADER above, but none of that is expressed as a
# dependency on the wildcarded sources alone -- switching config without
# regenerating this file would leave it calling test_pie_load() on a
# build where pie_load was just filtered out (or vice versa).
tests/run_tests.c: Makefile $(wildcard tests/*/*.c) $(AUTOCONF_H) | obj
	@echo '/* Auto-generated -- do not edit */' > $@
	@echo '#include "test.h"' >> $@
	@for s in $(TEST_SUITES); do \
	  echo "extern void test_$$s(void);" >> $@; \
	done
	@echo '' >> $@
	@echo 'void ptest_run_tests(void)' >> $@
	@echo '{' >> $@
	@for s in $(TEST_SUITES); do \
	  echo "    test_$$s();" >> $@; \
	done
	@echo '}' >> $@

# The test harness is userland code linked against libcmini, not the
# kernel: it must NOT inherit CFILE_FLAGS, since that carries kernel-only
# conventions (-fleading-underscore, -DELF_TOOLCHAIN, ARM's -fsigned-char)
# that are irrelevant -- or outright ABI-incompatible with libcmini's own
# build -- for a normal ARM/m68k userland binary.  $(CPUFLAGS) is kept so
# generated code targets the selected machine's CPU/FPU, matching what the
# kernel itself is built for.
#
# On ARM, -mword-relocations forces every absolute address load to go
# through a plain R_ARM_ABS32 word (as elfld.c's own file comment assumes)
# instead of the movw/movt immediate pairs GCC otherwise prefers -- those
# encode the address split across two 16-bit relocations
# (R_ARM_MOVW_ABS_NC / R_ARM_MOVT_ABS) that elfld.c's loader does not
# rebase, so a program linked without this flag loads with unrelocated
# absolute addresses baked into its code whenever it lands away from its
# link address.
ifdef ARCH_X86_64
# The test programs are x32 userland, not the LP64 kernel: the flags the other
# x32 programs use, and a link like theirs (the kernel's loader maps a
# freestanding static ELF, keeping its relocations).
TEST_CC = $(X32_CC)
# no x32 libgcc on the host, and x32 code needs none (64-bit arithmetic is native)
TEST_LIBS =
TEST_CPUFLAGS = $(X32_CFLAGS)
else
TEST_CC = $(CC)
TEST_LIBS = $(LIBS)
TEST_CPUFLAGS = $(CPUFLAGS)
endif
TEST_M68K_PRIVATE_ELF = $(and $(ARCH_M68K),$(CONF_WITH_USER_ASPACE),$(CONF_WITH_ELF_LOADER))
TEST_VECTOR_ENTRY = $(or $(CONF_WITH_ARM_SHARED_EXEC),$(and $(CONF_WITH_USER_ASPACE),$(or $(ARCH_ARM),$(ARCH_X86_64))))

# ROM-window MMU backends deliberately reject private cloning in aspace_clone.
# Phase C keeps kernel ownership counters/adapters, but its ROM user proof uses
# independently loader-created roots rather than advertising private-fork tests.
TEST_CFLAGS = $(TEST_CPUFLAGS) $(CSTANDARD) $(OPTFLAGS) $(DEBUGFLAGS) \
              $(OTHERFLAGS) $(WARNFLAGS) -Itests -I$(LIBCMINI_INC) \
              $(if $(TEST_VECTOR_ENTRY),-DTEST_NATIVE_ELF_ENTRY) \
              $(if $(ARCH_ARM),-mword-relocations) \
              $(if $(CONF_WITH_FAT_FILE_LIFETIMES),-DTEST_WITH_FAT_FILE_LIFETIMES) \
              $(if $(CONF_WITH_KPROC),-DTEST_WITH_KPROC) \
              $(if $(CONF_WITH_USER_COPY),-DTEST_WITH_USER_COPY) \
              $(if $(CONF_WITH_USER_ASPACE),-DTEST_WITH_USER_ASPACE) \
              $(if $(CONF_WITH_MULTITHREADING),-DTEST_WITH_MULTITHREADING) \
              $(if $(CONF_WITH_MFASTCALL),-DTEST_WITH_KERNEL_MFASTCALL) \
              $(if $(CONF_WITH_ELF_LOADER),-DTEST_WITH_ELF_LOADER) \
              $(if $(CONF_WITH_XFS),-DTEST_WITH_XFS) \
              $(if $(CONF_WITH_XFS),-DTEST_WITH_FAT_XFS) \
              $(if $(CONF_WITH_GEMDOS_SYNC),-DTEST_WITH_GEMDOS_SYNC) \
              $(if $(filter y,$(CONF_WITH_SHARED_VM_PEXEC)),$(if $(BUILD_TOOLCHAIN_ELF),,-DTEST_WITH_SHARED_VM_PEXEC)) \
              $(if $(filter y,$(CONF_WITH_LEGACY_PEXEC)),-DTEST_WITH_LEGACY_PEXEC) \
              $(if $(filter y,$(CONF_WITH_STAGED_PEXEC)),-DTEST_WITH_STAGED_PEXEC) \
              $(if $(filter y,$(CONF_WITH_FORK_RETURN_TEST)),-DTEST_WITH_FORK_RETURN_TEST) \
              $(if $(filter y,$(CONF_WITH_EXEC_REPLACEMENT_TEST)),-DTEST_WITH_EXEC_REPLACEMENT_TEST) \
              $(if $(filter y,$(CONF_WITH_EXEC_HANDOFF_TEST)),-DTEST_WITH_EXEC_HANDOFF_TEST) \
              $(if $(filter y,$(CONF_WITH_EXEC_REPLACE)),-DTEST_WITH_EXEC_REPLACE) \
              $(if $(filter y,$(CONF_WITH_FORK)),-DTEST_WITH_FORK) \
              $(if $(filter y,$(CONF_WITH_DEMAND_PAGING)),-DTEST_WITH_DEMAND_PAGING) \
              $(if $(and $(CONF_WITH_PRIVATE_CLONE_TEST),$(CONF_WITH_PRIVATE_CLONE)),-DTEST_WITH_PRIVATE_CLONE_TEST) \
              $(if $(and $(CONF_WITH_PREEMPTION),$(CONF_WITH_PRIVATE_CLONE_TEST)),-DTEST_WITH_NATIVE_PREEMPT_PROBES) \
              $(if $(filter y,$(CONF_WITH_IRQ_RESTART_TEST)),-DTEST_WITH_IRQ_RESTART) \
              $(if $(filter y,$(CONF_WITH_PREEMPTION)),-DTEST_WITH_PREEMPTION) \
              $(if $(and $(CONF_WITH_IMAGE_POLICY_TEST),$(CONF_WITH_PRIVATE_CLONE_TEST),$(CONF_WITH_PRIVATE_CLONE)),-DTEST_WITH_IMAGE_POLICY_TEST) \
              $(if $(filter y,$(CONF_WITH_PRIVATE_SNAPSHOT_TEST)),-DTEST_WITH_PRIVATE_SNAPSHOT) \
              $(if $(filter y,$(CONF_WITH_PROCESS_FILES_TEST)),-DTEST_WITH_PROCESS_FILES) \
              $(if $(filter y,$(CONF_WITH_FPOLL_TIME64)),-DTEST_WITH_FPOLL_TIME64) \
              $(if $(filter y,$(CONF_WITH_FPIPE)),-DTEST_WITH_FPIPE) \
              $(if $(filter y,$(CONF_WITH_SIGNALS)),-DTEST_WITH_SIGNALS) \
              $(if $(filter y,$(CONF_WITH_XFS_TEST)),-DTEST_WITH_XFS_TEST) \
              $(if $(filter y,$(CONF_WITH_PROCESS_EXEC)),-DTEST_WITH_PROCESS_EXEC) \
              $(if $(filter y,$(CONF_WITH_PROCESS_EXEC_TEST)),-DTEST_WITH_PROCESS_EXEC_TEST) \
              $(if $(filter y,$(CONF_WITH_PROCESS_EXEC_DISPATCH)),-DTEST_WITH_PROCESS_EXEC_DISPATCH) \
              $(if $(filter y,$(CONF_WITH_CUIS)),-DTEST_WITH_CUIS) \
              $(if $(filter y,$(CONF_WITH_CUIS_WAIT_TEST)),-DTEST_WITH_CUIS_WAIT_TEST) \
              $(if $(filter y,$(CONF_WITH_MMAP)),-DTEST_WITH_MMAP) \
              $(if $(CONF_M68K_ROM_WINDOW),-DTEST_NO_RMW_FAULTS -DTEST_NO_CROSSING) \
              $(if $(CONF_M68K_ROM_WINDOW),-DTEST_M68K_ROM_WINDOW) \
              $(if $(CONF_WITH_MMU_PROBE),-DTEST_WITH_MMU_PROBE) \
              $(if $(or $(MACHINE_AMIGA),$(and $(filter y,$(CONF_WITH_PREEMPTION) $(CONF_WITH_IRQ_RESTART_TEST)),$(CONF_ATARI_HIGHER_HALF))),-DTEST_LOG_FILE) \
              $(if $(CONF_ATARI_HIGHER_HALF),-DTEST_MMU_IO_ADDR=0xffff8240UL -DTEST_MMU_IO_CACHE) \
              $(if $(CONF_AMIGA_HIGHER_HALF),-DTEST_MMU_IO_ADDR=0xf0dff180UL -DTEST_MMU_IO_CACHE) \
              $(if $(filter y,$(CONF_WITH_ELF_SHARED)),$(if $(or $(ARCH_ARM),$(ARCH_M68K),$(ARCH_X86_64)),-DTEST_WITH_ELF_SHARED)) \
              $(if $(ARCH_M68K),$(if $(BUILD_TOOLCHAIN_ELF),,-DTEST_IS_PRG)) \
              $(if $(CONF_VDI_FONT_RESCAN),-DTEST_WITH_FONT_RESCAN)

# obj/pbench_gem.o (tools/pBench/gem.c) gives suites that need it minimal
# AES/VDI bindings, e.g. text_blit; it is compiled by the pBench rules below.
# Not on x86-64, where no suite uses it (see above).
TEST_OBJ = obj/runtests.o obj/run_tests.o obj/testlib.o $(if $(ARCH_X86_64),,obj/pbench_gem.o)

# Test objects are userland code (see TEST_CFLAGS above) and never
# #include "config.h", so unlike the kernel's own objects they get no
# automatic dependency on $(AUTOCONF_H) via -MMD's generated .d files.
# Without an explicit dependency here, switching architecture/config
# (e.g. rpi2 -> atari512) and rebuilding without an intervening "make
# clean" would silently relink stale objects from the previous arch --
# reproduced directly: a leftover ARM obj/runtests.o fed to the m68k
# linker failed with "relocations in generic ELF (EM: 40)". Depending on
# $(AUTOCONF_H), which is regenerated whenever .config changes, gives
# every test object the same config-triggered staleness the kernel's
# objects get for free.
obj/runtests.o: tests/runtests.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

obj/run_tests.o: tests/run_tests.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

obj/testlib.o: tests/testlib.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

TEST_VECTOR_STARTUP = $(LIBCMINI_OBJDIR)/elfcrt0.o

$(TEST_VECTOR_STARTUP): $(LIBCMINI_LIB)
	@$(LIBCMINI_MAKE) $@

# The m68k harness can start through ELF vectors and still exercise Pexec.
TEST_STARTUP = $(if $(or $(TEST_VECTOR_ENTRY),$(and $(TEST_M68K_PRIVATE_ELF),$(BUILD_TOOLCHAIN_ELF))),$(TEST_VECTOR_STARTUP),$(LIBCMINI_CRT0))
# Some m68k probes are linked as ELF even when the suite defaults to PRG.
TEST_M68K_ELF_STARTUP = $(if $(TEST_M68K_PRIVATE_ELF),$(TEST_VECTOR_STARTUP),$(TEST_STARTUP))

# Each test suite object depends on its source and the generated run_tests.c.
define test-suite-rule
obj/$(1).o: tests/$(1)/$(1).c tests/run_tests.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) -Itools/pBench $(DEPFLAGS) -c $$< -o $$@
endef
$(foreach s,$(TEST_SUITES),$(eval $(call test-suite-rule,$(s))))

TEST_SUITE_OBJ = $(addprefix obj/,$(addsuffix .o,$(TEST_SUITES)))
ifneq ($(filter pclone,$(TEST_SUITES)),)
TEST_SUITE_OBJ += obj/clone_registers.o obj/clone_irq_registers.o
ifeq ($(CONF_WITH_PREEMPTION),y)
TEST_SUITE_OBJ += obj/preempt_file_loop.o obj/preempt_registers.o obj/preempt_registers_alt.o
obj/preempt_file_loop.o: tests/pclone/preempt_loop.S $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) -c -o $@ $<
obj/preempt_registers.o: tests/pclone/irq_registers.S $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) -DPREEMPT_PATTERN -c -o $@ $<
obj/preempt_registers_alt.o: tests/pclone/irq_registers.S $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) -DPREEMPT_PATTERN -DIRQ_ALTERNATE -c -o $@ $<
endif
obj/clone_irq_registers.o: tests/pclone/irq_registers.S $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) -c -o $@ $<
ifeq ($(CONF_WITH_IRQ_RESTART_TEST),y)
TEST_SUITE_OBJ += obj/clone_irq_registers_alt.o
obj/clone_irq_registers_alt.o: tests/pclone/irq_registers.S $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) -DIRQ_ALTERNATE -c -o $@ $<
endif
ifeq ($(CONF_WITH_FORK_RETURN_TEST),y)
TEST_SUITE_OBJ += obj/fork_return_probe.o
obj/fork_return_probe.o: tests/pclone/fork_return.S $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@
endif
obj/clone_registers.o: tests/pclone/registers.S $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@
endif


# Like TEST_CFLAGS, this must not reuse the kernel's $(LD) (= $(CC)
# $(MULTILIBFLAGS) $(TOOLCHAIN_CFLAGS) ...): those carry kernel-only
# conventions (-fleading-underscore, -DELF_TOOLCHAIN, ARM's -fsigned-char)
# that are irrelevant -- or outright ABI-incompatible -- for linking a
# normal ARM/m68k userland binary against libcmini.
TEST_LD = $(TEST_CC) $(TEST_CPUFLAGS) -nostartfiles -nostdlib

# Link the test harness as runtests.tos.  On ARM this must stay a
# relocatable ELF image the pTOS ELF loader can load at a fixed address
# (--emit-relocs, zero-based text segment). Set the segment base so allocated
# notes and .text follow the linker's normal section layout. The default
# m68k mintelf linker script already produces a loadable TOS PRG. Forcing
# -Ttext=0 there leaves no room for the ELF program headers ("not enough
# room for program headers, try linking with -N", and -N in turn needs a
# linker script variant this toolchain doesn't ship). Named .tos by
# convention regardless of format.
ifdef ARCH_ARM
TEST_LDFLAGS = -Wl,-q -Wl,-Ttext-segment=0 -Wl,-e_start -Wl,-z,noexecstack
else ifdef ARCH_X86_64
TEST_LDFLAGS = $(X32_LDFLAGS) -Wl,-e_start
else
TEST_LDFLAGS = $(if $(BUILD_TOOLCHAIN_PTOS),-mmintelf) -Wl,-e_start
endif

runtests.tos: $(TEST_STARTUP) $(TEST_OBJ) $(TEST_SUITE_OBJ) $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) $(TEST_OBJ) $(TEST_SUITE_OBJ) -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@

ifdef LDSO_VECTOR_TEST_PRG
# minicrt0 only parses the environment. The PRG vector probe needs the
# full startup that consumes marker 127 and the ARGV=NULL argument block.
LDSO_VECTOR_TEST_PRG_STARTUP = $(LIBCMINI_OBJDIR)/crt0.o
$(LDSO_VECTOR_TEST_PRG_STARTUP): $(LIBCMINI_LIB)
	@$(LIBCMINI_MAKE) $@

obj/pexecve_prg.o: tests/ldso_runtime/pexecve_prg.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

$(LDSO_VECTOR_TEST_PRG): $(LDSO_VECTOR_TEST_PRG_STARTUP) obj/pexecve_prg.o $(LIBCMINI_LIB)
	@mkdir -p $(@D)
	$(TEST_LD) $(TEST_LDFLAGS) $^ -L$(dir $(LIBCMINI_LIB)) $(TEST_LIBS) -o $@
endif

ifeq ($(CONF_WITH_FORK_CORE),y)
TEST_FORK_PARENT_FILES = FORKPAR.TOS
obj/fork_parent_native.o: tests/pclone/fork_parent_native.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

FORKPAR.TOS: $(TEST_STARTUP) obj/fork_parent_native.o obj/testlib.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/fork_parent_native.o obj/testlib.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
endif
TOCLEAN += FORKPAR.TOS

ifeq ($(CONF_WITH_PREEMPTION),y)
TEST_PREEMPT_FILES = PREEMPT.TOS
obj/preempt_image.o: tests/pclone/preempt_image.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@
PREEMPT.TOS: $(TEST_STARTUP) obj/preempt_image.o obj/preempt_registers.o obj/preempt_registers_alt.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/preempt_image.o obj/preempt_registers.o obj/preempt_registers_alt.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
endif
TOCLEAN += PREEMPT.TOS

# The small companion also exercises launch context on descriptor profiles
# that leave the optional image-policy tests disabled.
ifeq ($(and $(CONF_WITH_PRIVATE_CLONE_TEST),$(CONF_WITH_PRIVATE_CLONE)),y)
TEST_IMAGE_POLICY_FILES = IMAGEPOL.TOS
obj/image_policy_native.o: tests/pclone/image_policy_native.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

IMAGEPOL.TOS: $(TEST_STARTUP) obj/image_policy_native.o obj/testlib.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/image_policy_native.o obj/testlib.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
endif
TOCLEAN += IMAGEPOL.TOS

ifeq ($(CONF_WITH_EXEC_HANDOFF_TEST),y)
TEST_EXEC_HANDOFF_FILES = EXECHAND.TOS
obj/exec_handoff_native.o: tests/pclone/exec_handoff_native.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

EXECHAND.TOS: $(TEST_STARTUP) obj/exec_handoff_native.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/exec_handoff_native.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
endif
TOCLEAN += EXECHAND.TOS

# EXEC200.TOS replaces itself with EXEC200B.TOS through public Pexec(200)
# (tests/pclone/exec200_*.c). The subject links like every other test
# program (PRG with the MiNT-capable m68k toolchains). Those builds also
# link a PRG replacement target.
ifeq ($(CONF_WITH_EXEC_REPLACEMENT_TEST),y)
TEST_EXEC200_FILES = EXEC200.TOS EXEC200B.TOS
TEST_EXEC200_IRQ = $(if $(CONF_WITH_IRQ_RESTART_TEST),obj/clone_irq_registers.o)
obj/exec200_native.o: tests/pclone/exec200_native.c tests/pclone/exec200_probe.h tests/pclone/exec200_check.h $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@
obj/exec200_image.o: tests/pclone/exec200_image.c tests/pclone/exec200_probe.h tests/pclone/exec200_check.h $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

EXEC200.TOS: $(TEST_STARTUP) obj/exec200_native.o $(TEST_EXEC200_IRQ) $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/exec200_native.o $(TEST_EXEC200_IRQ) -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
ifdef ARCH_M68K
ifndef BUILD_TOOLCHAIN_ELF
TEST_EXEC200_FILES += EXEC200P.TOS
EXEC200P.TOS: $(TEST_STARTUP) obj/exec200_prg.o $(TEST_EXEC200_IRQ) $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/exec200_prg.o $(TEST_EXEC200_IRQ) -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
obj/exec200_prg.o: tests/pclone/exec200_image.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) -DEXEC200_PRG -DEXEC200_IMAGE_NAME='"EXEC200P.TOS"' $(DEPFLAGS) -c $< -o $@
endif
ifdef CONF_WITH_ELF_LOADER
TEST_EXEC200_LIBGCC_DIR = $(shell dirname $$($(TEST_CC) $(TEST_CPUFLAGS) -print-libgcc-file-name))
EXEC200B.TOS: $(TEST_M68K_ELF_STARTUP) obj/exec200_image.o $(TEST_EXEC200_IRQ) $(LIBCMINI_LIB)
	$(CROSS_COMPILE)ld --oformat=elf32-m68k -z noexecstack -q -Ttext=0x10000 -Tdata=0x100000 -Tbss=0x200000 -e _start \
	  $(TEST_M68K_ELF_STARTUP) obj/exec200_image.o $(TEST_EXEC200_IRQ) -L$(dir $(LIBCMINI_LIB)) -lcmini \
	  -L$(TEST_EXEC200_LIBGCC_DIR) -lgcc -o $@
else
TEST_EXEC200_FILES := $(filter-out EXEC200B.TOS,$(TEST_EXEC200_FILES))
endif
else
EXEC200B.TOS: $(TEST_STARTUP) obj/exec200_image.o $(TEST_EXEC200_IRQ) $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/exec200_image.o $(TEST_EXEC200_IRQ) -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
endif
endif
TOCLEAN += EXEC200.TOS EXEC200B.TOS EXEC200P.TOS

# Test both loader formats: m68k normally links a classic TOS PRG. Link the
# same native objects as ELF too, with independent segment pages and holes.
# The PRG loader snapshots its text extent; neither test relies on CPU NX.
ifdef ARCH_M68K
ifdef CONF_WITH_USER_ASPACE
ifdef CONF_WITH_MULTITHREADING
ifdef CONF_WITH_ELF_LOADER
TEST_CLONE_ABI_FILES = CLNABI.TOS
TEST_CLONE_LIBGCC_DIR = $(shell dirname $$($(TEST_CC) $(TEST_CPUFLAGS) -print-libgcc-file-name))
CLNABI.TOS: $(TEST_M68K_ELF_STARTUP) $(TEST_OBJ) $(TEST_SUITE_OBJ) $(LIBCMINI_LIB)
	$(CROSS_COMPILE)ld --oformat=elf32-m68k -z noexecstack -q -Ttext=0x10000 -Tdata=0x100000 -Tbss=0x200000 -e _start \
	  $(TEST_M68K_ELF_STARTUP) $(TEST_OBJ) $(TEST_SUITE_OBJ) -L$(dir $(LIBCMINI_LIB)) -lcmini \
	  -L$(TEST_CLONE_LIBGCC_DIR) -lgcc -o $@
endif
endif
endif
endif

# poweroff.tos, reboot.tos, coldboot.tos and halt.tos: Shutdown() with each
# mode, programs of their own because the machine does not come back (see
# tests/shutdown_power/shutdown_prog.c).  Linked like runtests.tos.
define shutdown-prog
obj/$(1).o: tests/shutdown_power/shutdown_prog.c $$(AUTOCONF_H) | obj
	$$(TEST_CC) $$(TEST_CFLAGS) -DSHUT_MODE=$(2) -DSHUT_WHAT='"$(3)"' $$(DEPFLAGS) -c $$< -o $$@

$(1).tos: $$(TEST_STARTUP) obj/$(1).o $$(LIBCMINI_LIB)
	$$(TEST_LD) $$(TEST_LDFLAGS) $$(TEST_STARTUP) obj/$(1).o -L$$(dir $$(LIBCMINI_LIB)) -lcmini $$(TEST_LIBS) -o $$@
endef
$(eval $(call shutdown-prog,poweroff,0,powering off))
$(eval $(call shutdown-prog,reboot,1,rebooting))
$(eval $(call shutdown-prog,coldboot,2,cold booting))
$(eval $(call shutdown-prog,halt,3,halting))
TEST_SHUTDOWN_FILES = poweroff.tos reboot.tos coldboot.tos halt.tos

TEST_DESK_INF = tests/emudesk.inf
ifeq ($(ARCH_X86_64)$(CONF_WITH_LIBAES),yy)
TEST_DESK_INF = obj/vector-tests/emudesk.inf

$(TEST_DESK_INF): tests/emudesk.inf
	@mkdir -p $(@D)
	sed 's/RUNTESTS\.TOS/RUNVEC.TOS/' $< > $@
endif

# The native desktop and vector-enabled CLI share the ELF test binaries.
TEST_VECTOR_CONSOLE = $(or $(CONF_WITH_CLI_VECTOR_EXEC),$(and $(CONF_WITH_CLI),$(CONF_WITH_ARM_SHARED_EXEC)))
ifneq ($(TEST_VECTOR_CONSOLE)$(filter yy,$(ARCH_X86_64)$(CONF_WITH_LIBAES)),)
TEST_VECTOR_FILES = runvec.tos pwroffv.tos rebootv.tos coldbtv.tos haltv.tos

runvec.tos: $(TEST_VECTOR_STARTUP) $(TEST_OBJ) $(TEST_SUITE_OBJ) $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $^ $(TEST_LIBS) -o $@

pwroffv.tos: obj/poweroff.o
rebootv.tos: obj/reboot.o
coldbtv.tos: obj/coldboot.o
haltv.tos: obj/halt.o
pwroffv.tos rebootv.tos coldbtv.tos haltv.tos: $(TEST_VECTOR_STARTUP) $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $^ $(TEST_LIBS) -o $@

ifeq ($(TEST_VECTOR_CONSOLE),y)
TEST_VECTOR_FILES += cliargs.tos

obj/cliargs.o: tests/emucon/arguments.c $(AUTOCONF_H) $(LIBCMINI_LIB) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

cliargs.tos: $(TEST_VECTOR_STARTUP) obj/cliargs.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $^ $(TEST_LIBS) -o $@
ifdef ARCH_X86_64
ifneq ($(CONF_EXTERNAL_CLI),y)
# An embedded image also needs a disk copy for the nested console regression.
TEST_VECTOR_FILES += obj/x32/test-cli/EMUCON.TOS
obj/x32/test-cli/EMUCON.TOS: obj/x32/emucon.elf
	@mkdir -p $(@D)
	@cp $< $@
endif
endif
endif
endif

# ISOPROBE.TOS: the payload of the isolation suite (tests/isolation/isoprobe.c),
# linked like runtests.tos.
ifneq ($(filter isolation,$(TEST_SUITES)),)
obj/isoprobe.o: tests/isolation/isoprobe.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

ISOPROBE.TOS: $(TEST_STARTUP) obj/isoprobe.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/isoprobe.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
TEST_ISO_FILES = ISOPROBE.TOS
else
TEST_ISO_FILES =
endif

# Relocation-free ET_EXEC at the high address used by native emulators.
# A link without -q proves both direct and split loads preserve its VA.
ifneq ($(filter broad_va,$(TEST_SUITES)),)
obj/high_probe.o: tests/broad_va/high_probe.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

ifdef ARCH_M68K
HIIMAGE.TOS: $(TEST_M68K_ELF_STARTUP) obj/high_probe.o $(LIBCMINI_LIB)
	$(CROSS_COMPILE)ld -m m68kelf -Ttext-segment=0x41000000 -e _start \
	  $(TEST_M68K_ELF_STARTUP) obj/high_probe.o -L$(dir $(LIBCMINI_LIB)) -lcmini -o $@
else
HIIMAGE.TOS: $(TEST_STARTUP) obj/high_probe.o $(LIBCMINI_LIB)
	$(TEST_LD) $(if $(ARCH_X86_64),$(X32_LDFLAGS_NOQ)) -Wl,-Ttext-segment=0x41000000,-e_start \
	  $(TEST_STARTUP) obj/high_probe.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
endif
TEST_BROAD_VA_FILES = HIIMAGE.TOS
endif

# pBench, the graphics benchmark in tools/pBench (see doc/pbench.txt): a GEM
# program built exactly like the test harness above (libcmini, userland
# flags), but not part of it and not run by it.
PBENCH_CFLAGS = $(TEST_CFLAGS) -Itools/pBench

obj/pbench.o: tools/pBench/pbench.c tools/pBench/gem.h tools/pBench/refs.h $(AUTOCONF_H) | obj
	$(TEST_CC) $(PBENCH_CFLAGS) $(DEPFLAGS) -c $< -o $@

obj/pbench_gem.o: tools/pBench/gem.c tools/pBench/gem.h $(AUTOCONF_H) | obj
	$(TEST_CC) $(PBENCH_CFLAGS) $(DEPFLAGS) -c $< -o $@

pbench.prg: $(TEST_STARTUP) obj/pbench.o obj/pbench_gem.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/pbench.o obj/pbench_gem.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(LIBS) -o $@

# A raw HD image that starts pBench from emudesk.inf, like test-hd.img does
# for the regression tests.
pbench-hd.img: pbench.prg tools/pBench/emudesk.inf
	@echo '  MKHD   $@'
	@./tools/mkhdisk.sh $@ $(TEST_HD_SIZE) pbench.prg tools/pBench/emudesk.inf

.PHONY: pbench
pbench: pbench.prg

ifdef CONF_WITH_ELF_LOADER
# pieprobe.tos: the pie_load suite's payload (see tests/pie_load/pie_probe.c).
# Linked -pie --no-dynamic-linker instead of runtests.tos's --emit-relocs,
# so loading it exercises elf_pgmld()'s *other* relocation path (ET_DYN's
# .rel.dyn/.rela.dyn, as opposed to a fixed ET_EXEC's retained REL/RELA
# sections) -- the two are handled by different code in bdos/elfld.c.
obj/pie_probe.o: tests/pie_load/pie_probe.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

ifdef ARCH_X86_64
# x32: the same ELF shape as the other x32 programs, but ET_DYN.  Absolute
# 32-bit references (libcmini is built -fno-pie) become text relocations.
TEST_PIE_LDFLAGS = -Wl,-pie -Wl,--no-dynamic-linker -Wl,-z,notext \
                   -Wl,--build-id=none -Wl,-m,elf32_x86_64 \
                   -Wl,-z,max-page-size=0x1000 -Wl,-z,noseparate-code -Wl,-e_start
else
TEST_PIE_LDFLAGS = -Wl,-pie -Wl,--no-dynamic-linker -Wl,-e_start
endif

ifdef ARCH_M68K
# The compiler driver's default m68k link is a PRG ("-pie not supported"):
# ask the linker for its ELF emulation directly.  libgcc is not needed by the
# probe.
pieprobe.tos: $(TEST_M68K_ELF_STARTUP) obj/pie_probe.o $(LIBCMINI_LIB)
	$(CROSS_COMPILE)ld -m m68kelf -pie --no-dynamic-linker -e _start \
	  $(TEST_M68K_ELF_STARTUP) obj/pie_probe.o -L$(dir $(LIBCMINI_LIB)) -lcmini -o $@
else
pieprobe.tos: $(TEST_STARTUP) obj/pie_probe.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_PIE_LDFLAGS) $(TEST_STARTUP) obj/pie_probe.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
endif

TEST_PIE_FILES = pieprobe.tos

# LOADFAIL.TOS has a valid ELF header and program-header table, but omits
# its loadable segment.  It reaches xexec()'s post-allocation load failure
# cleanup path, unlike a file rejected by kpgmhdrld().
LOADFAIL.TOS: pieprobe.tos
	dd if=$< of=$@ bs=512 count=1

TEST_LOAD_FAIL_FILES = LOADFAIL.TOS
else
TEST_PIE_FILES =
TEST_LOAD_FAIL_FILES =
endif

# SHVMPRB.TOS: the shared_vm suite's probe (tests/shared_vm/shared_vm_probe.c),
# an ordinary PRG that the suite stages with Pexec(3) and starts with 4/104.
ifneq ($(filter shared_vm,$(TEST_SUITES)),)
obj/shared_vm_probe.o: tests/shared_vm/shared_vm_probe.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

SHVMPRB.TOS: $(TEST_STARTUP) obj/shared_vm_probe.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/shared_vm_probe.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@

TEST_SHARED_VM_FILES = SHVMPRB.TOS
TOCLEAN += SHVMPRB.TOS
else
TEST_SHARED_VM_FILES =
endif

ifdef TEST_WITH_PTOS_RELOC
# PTRELOC.TOS / PTRELOC2.TOS: the ptos_reloc_load suite's two payloads
# (see tests/ptos_reloc_load/reloc_probe.c), repacked into the compact
# PT_PTOS_RELOC format, so loading them exercises elf_pgmld()'s *other*
# relocation path (the one #309 added) instead of pieprobe.tos's ET_DYN
# .rel.dyn/.rela.dyn one. The same object file is linked both ways so
# each architecture covers both of the link shapes doc/elfload.txt
# documents: a fixed-base ET_EXEC with --emit-relocs (REL-encoded on ARM,
# RELA-encoded on m68k, value already resolved into the slot either way)
# and a PIE ET_DYN with -pie --no-dynamic-linker (RELATIVE, value only in
# r_addend on m68k's RELA -- exercising ptos-elf-pack's addend-
# materialisation step -- already in the slot on ARM's REL). Which shape
# is "primary" (PTRELOC.TOS) vs "secondary" (PTRELOC2.TOS) only affects
# build order, not what gets tested: ptos_reloc_load.c launches both.
#
# On ARM, both shapes link fine through $(TEST_LD) (the normal $(CC)
# driver), same as every other test binary. m68k's ET_EXEC secondary
# shape does not: m68k-atari-mintelf-ld's default driver-selected script
# ties TEXT's start to SIZEOF_HEADERS regardless of -Ttext (fine at a
# nonzero base, but "not enough room for program headers" at -Ttext=0,
# where there is nothing below it to hold them), while asking for the
# same nonzero base via the $(CC) driver instead hits that script's own
# PRG-shaped placement rule ("TEXT segment start address ... must be
# 0x00000000"). Bypassing the driver and invoking the linker directly
# with --oformat=elf32-m68k and a nonzero -Ttext, exactly as
# doc/elfload.txt's own bare m68k recipe does, avoids both: verified
# directly with this toolchain (a real libcmini-linked binary linked
# this way, packed by ptos-elf-pack, and its 90 DIR32 relocations
# decoded correctly).  The base is 0x10000, above the first 32 KiB: an
# address space of its own on the m68k keeps the kernel's low memory there,
# supervisor-only (doc/mmu-address-space.txt), and a program cannot be linked
# into it, and the data and the bss are on pages of their own (no two segments of a
# process share a page).
obj/reloc_probe.o: tests/ptos_reloc_load/reloc_probe.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

ifdef ARCH_ARM
TEST_PTOS_RELOC_LDFLAGS  = -Wl,-q -Wl,-Ttext-segment=0 -Wl,-e_start
TEST_PTOS_RELOC_LDFLAGS2 = -Wl,-pie -Wl,--no-dynamic-linker -Wl,-e_start
else ifdef ARCH_X86_64
# x32: a fixed base ET_EXEC linked with -q (RELA, R_X86_64_32), and the ET_DYN
# shape (R_X86_64_RELATIVE). The fixed address is reserved system space,
# forcing a real rebase even when valid high PT_LOAD addresses are kept.
TEST_PTOS_RELOC_LDFLAGS  = $(X32_LDFLAGS) -Wl,-Ttext-segment=0x08000000 -Wl,-e_start
TEST_PTOS_RELOC_LDFLAGS2 = $(TEST_PIE_LDFLAGS)
else
# --oformat=elf32-m68k is required here for the same reason
# doc/elfload.txt's own bare m68k recipe and TEST_PTOS_RELOC_LDFLAGS2's
# raw-ld invocation below both need it: m68k-atari-mintelf-ld's default
# emulation is elf32-atariprg, so without it this would risk linking a
# PRG instead of an ELF, which ptos-elf-pack would then reject outright
# as not an ELF file at all rather than exercising the m68k path.
TEST_PTOS_RELOC_LDFLAGS = -Wl,-pie -Wl,--no-dynamic-linker -Wl,--oformat=elf32-m68k -Wl,-e_start
# the directory holding the multilib variant of libgcc.a that $(CC)
# $(CPUFLAGS) would otherwise have picked automatically as a driver
TEST_LIBGCC_DIR := $(shell dirname $$($(CC) $(CPUFLAGS) -print-libgcc-file-name))
endif

ifdef ARCH_M68K
# (the driver's default m68k link is a PRG: "-pie not supported")
relocprobe-unpacked.tos: $(TEST_M68K_ELF_STARTUP) obj/reloc_probe.o $(LIBCMINI_LIB)
	$(CROSS_COMPILE)ld -m m68kelf -pie --no-dynamic-linker -e _start \
	  $(TEST_M68K_ELF_STARTUP) obj/reloc_probe.o \
	  -L$(dir $(LIBCMINI_LIB)) -lcmini -L$(TEST_LIBGCC_DIR) -lgcc -o $@
else
relocprobe-unpacked.tos: $(TEST_STARTUP) obj/reloc_probe.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_PTOS_RELOC_LDFLAGS) $(TEST_STARTUP) obj/reloc_probe.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
endif

ifneq ($(ARCH_ARM)$(ARCH_X86_64),)
relocprobe2-unpacked.tos: $(TEST_STARTUP) obj/reloc_probe.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_PTOS_RELOC_LDFLAGS2) $(TEST_STARTUP) obj/reloc_probe.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
else
relocprobe2-unpacked.tos: $(TEST_M68K_ELF_STARTUP) obj/reloc_probe.o $(LIBCMINI_LIB)
	$(CROSS_COMPILE)ld $(if $(BUILD_TOOLCHAIN_PTOS),-m m68kmintelf) --oformat=elf32-m68k -q -Ttext=0x10000 -Tdata=0x20000 -Tbss=0x30000 -e _start \
	  $(TEST_M68K_ELF_STARTUP) obj/reloc_probe.o \
	  -L$(dir $(LIBCMINI_LIB)) -lcmini -L$(TEST_LIBGCC_DIR) -lgcc -o $@
endif

# --strip-shdr: no SHT_REL fallback must be reachable, so this test can
# only pass by way of elf_relocate_ptos() actually working.
PTRELOC.TOS: relocprobe-unpacked.tos ptos-elf-pack
	./ptos-elf-pack --strip-shdr relocprobe-unpacked.tos $@

PTRELOC2.TOS: relocprobe2-unpacked.tos ptos-elf-pack
	./ptos-elf-pack --strip-shdr relocprobe2-unpacked.tos $@

TEST_PTOS_RELOC_FILES = PTRELOC.TOS PTRELOC2.TOS
else
TEST_PTOS_RELOC_FILES =
endif

# Build the raw HD image: MBR + FAT16 partition, total size power of two.
# tools/mkhdisk.sh writes the MBR (printf+dd, no sfdisk), creates the
# FAT16 partition with mkfs.fat + mcopy, and embeds it in the image.
ifdef CONF_WITH_MULTITHREADING
obj/group_child.o: tests/pclone/group_child.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@
GROUPCH.TOS: $(TEST_STARTUP) obj/group_child.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/group_child.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
TEST_GROUP_FILES = GROUPCH.TOS
endif

# NESTCH.TOS: one level of the nested_exec suite's Pexec chains
# (tests/nested_exec/nested_child.c)
ifneq ($(filter nested_exec,$(TEST_SUITES)),)
obj/nested_child.o: tests/nested_exec/nested_child.c tests/nested_exec/nested_query.h $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@
NESTCH.TOS: $(TEST_STARTUP) obj/nested_child.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/nested_child.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
TEST_NESTED_FILES = NESTCH.TOS
endif

ifdef CONF_WITH_MULTITHREADING
define global-prog
obj/global_$(1).o: tests/global_scheduler/boot.c $$(AUTOCONF_H) | obj
	$$(TEST_CC) $$(TEST_CFLAGS) -DGLOBAL_ROLE=$(2) $$(DEPFLAGS) -c $$< -o $$@
$(3): $$(TEST_STARTUP) obj/global_$(1).o $$(LIBCMINI_LIB)
	@mkdir -p $$(dir $$@)
	$$(TEST_LD) $$(TEST_LDFLAGS) $$(TEST_STARTUP) obj/global_$(1).o -L$$(dir $$(LIBCMINI_LIB)) -lcmini $$(TEST_LIBS) -o $$@
endef
$(eval $(call global-prog,child,0,GLOBALCH.TOS))
$(eval $(call global-prog,source,1,GLBSRC.TOS))
$(eval $(call global-prog,check,2,GLBCHK.TOS))
$(eval $(call global-prog,async,3,obj/global_async.tos))
obj/global-stage/.stamp: GLBSRC.TOS GLBCHK.TOS obj/global_async.tos
	@rm -rf obj/global-stage
	@mkdir -p obj/global-stage/AUTO
	@cp obj/global_async.tos obj/global-stage/AUTO/GLBTEST.PRG
	@touch $@
TEST_GLOBAL_FILES = GLOBALCH.TOS GLBSRC.TOS GLBCHK.TOS
TEST_GLOBAL_BUILD = GLOBALCH.TOS obj/global-stage/.stamp
ifneq ($(filter y,$(CONF_WITH_MULTITHREADING) $(CONF_WITH_EXIT_HANDOFF_TEST)),)
obj/first_anchor.o: tests/first_anchor/first.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@
FIRST.TOS: $(TEST_STARTUP) obj/first_anchor.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/first_anchor.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
TEST_GLOBAL_FILES += FIRST.TOS
TEST_GLOBAL_BUILD += FIRST.TOS
endif
endif

ifdef CONF_WITH_PROCESS_EXEC_DISPATCH
obj/process_transport_child.o: tests/process_transport/child.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@
PROCXIT.TOS: $(TEST_STARTUP) obj/process_transport_child.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(TEST_STARTUP) obj/process_transport_child.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@
TEST_PROCESS_EXEC_FILES = PROCXIT.TOS
endif

# The x32 ldso_dynamic failure fixtures (a missing or bad library, a missing
# interpreter) and the nested ordinary isolated launch they exercise.
ifdef CONF_WITH_ELF_SHARED
ifdef ARCH_X86_64
LDSO_TEST_APP += obj/ldso/runtime/LDSOAPP.ELF obj/ldso/runtime/NEEDMISS.ELF \
                 obj/ldso/runtime/NEEDBAD.ELF obj/ldso/runtime/NOINTRP.ELF
obj/ldso/runtime/NEEDMISS.ELF: obj/ldso/test/needmiss.elf
	@mkdir -p $(@D)
	cp $< $@
obj/ldso/runtime/NEEDBAD.ELF: obj/ldso/test/needbad.elf
	@mkdir -p $(@D)
	cp $< $@
obj/ldso/runtime/NOINTRP.ELF: obj/ldso/test/nointrp.elf
	@mkdir -p $(@D)
	cp $< $@
obj/ldso/runtime/LDSOAPP.ELF: obj/ldso/test/soapp.elf
	@mkdir -p $(@D)
	cp $< $@
LDSO_RUNTIME_FILES += $(LDSO_RUNTIME_DIR)/LIB/X32/LIBRT.SO $(LDSO_RUNTIME_DIR)/LIB/X32/LIBDYN.SO \
                      $(LDSO_RUNTIME_DIR)/LIB/X32/LIBBAD.SO
$(LDSO_RUNTIME_DIR)/LIB/X32/LIBBAD.SO: obj/ldso/test/libbad.so
	@mkdir -p $(@D)
	head -c 100 $< > $@
$(LDSO_RUNTIME_DIR)/LIB/X32/LIBRT.SO: obj/ldso/test/librt.so
	@mkdir -p $(@D)
	cp $< $@
$(LDSO_RUNTIME_DIR)/LIB/X32/LIBDYN.SO: obj/ldso/test/libdyn.so
	@mkdir -p $(@D)
	cp $< $@
endif
endif

TEST_HD_FILES = $(TEST_PREEMPT_FILES) $(TEST_FORK_PARENT_FILES) $(TEST_EXEC_HANDOFF_FILES) $(TEST_EXEC200_FILES) $(TEST_IMAGE_POLICY_FILES) $(TEST_CLONE_ABI_FILES) $(TEST_GLOBAL_FILES) $(TEST_PROCESS_EXEC_FILES) $(TEST_GROUP_FILES) $(TEST_NESTED_FILES) $(LDSO_RUNTIME_DIR) $(LDSO_TEST_APP) $(LDSO_STATIC_TEST_APP) runtests.tos $(EMUCON_TOS) $(EMUDESK_PRG) $(TEST_SHUTDOWN_FILES) $(TEST_VECTOR_FILES) $(TEST_DESK_INF) $(TEST_PIE_FILES) $(TEST_SHARED_VM_FILES) $(TEST_LOAD_FAIL_FILES) $(TEST_PTOS_RELOC_FILES) $(TEST_ISO_FILES) $(TEST_BROAD_VA_FILES)

$(TEST_FONT_STAGE)/FONTS/PTOSTEST.TTF: tests/fonts/PTOSTEST.TTF
	@mkdir -p $(dir $@)
	@cp $< $@

# the same font as PTOSTEST.TTF under another name, kept out of the boot scan by
# its extension: the rescan test (scalable_fonts) renames it to .TTF
$(TEST_FONT_STAGE)/FONTS/PTOSTES2.TMP: tests/fonts/PTOSTES2.TTF
	@mkdir -p $(dir $@)
	@cp $< $@

$(TEST_FONT_STAGE)/FONTS/LICENSE.TXT: tests/fonts/LICENSE
	@mkdir -p $(dir $@)
	@cp $< $@

test-hd.img: $(TEST_PREEMPT_FILES) $(TEST_FORK_PARENT_FILES) $(TEST_EXEC_HANDOFF_FILES) $(TEST_EXEC200_FILES) $(TEST_IMAGE_POLICY_FILES) $(TEST_CLONE_ABI_FILES) $(TEST_GLOBAL_BUILD) $(TEST_PROCESS_EXEC_FILES) $(TEST_GROUP_FILES) $(TEST_NESTED_FILES) $(LDSO_RUNTIME_FILES) $(LDSO_TEST_APP) $(LDSO_STATIC_TEST_APP) runtests.tos $(EMUCON_TOS) $(EMUDESK_PRG) $(TEST_SHUTDOWN_FILES) $(TEST_VECTOR_FILES) $(TEST_DESK_INF) $(TEST_PIE_FILES) $(TEST_SHARED_VM_FILES) $(TEST_LOAD_FAIL_FILES) $(TEST_PTOS_RELOC_FILES) $(TEST_ISO_FILES) $(TEST_BROAD_VA_FILES) $(TEST_FONT_FILES) $(shell find $(TEST_DESTDIR) -type f)
	@echo '  MKHD   $@'
	@./tools/mkhdisk.sh $@ $(TEST_HD_SIZE) $(TEST_HD_FILES) $(if $(TEST_GLOBAL_BUILD),obj/global-stage/AUTO) $(TEST_DESTDIR) $(TEST_FONT_STAGE)

.PHONY: test-hd
test-hd: test-hd.img

# The same disk for an image whose shell is a program (CONF_EXTERNAL_CLI) and
# that has no console to type into (Hatari, with a Falcon whose image has no AES;
# tools/run-hatari-tests.py --mode f030a): the test harness is the shell, as
# SHELL.TOS in the root directory (and still RUNTESTS.TOS, which some tests
# start themselves), and EmuCON is left off, so that the kernel starts the
# tests by itself.
TEST_SHELL_STAGE = obj/test-shell
test-hd-shell.img: test-hd.img runtests.tos
	@echo '  MKHD   $@'
	@rm -rf $(TEST_SHELL_STAGE)
	@mkdir -p $(TEST_SHELL_STAGE)
	@cp runtests.tos $(TEST_SHELL_STAGE)/SHELL.TOS
	@./tools/mkhdisk.sh $@ $(TEST_HD_SIZE) $(TEST_SHELL_STAGE)/SHELL.TOS $(filter-out $(EMUCON_TOS),$(TEST_HD_FILES)) $(if $(TEST_GLOBAL_BUILD),obj/global-stage/AUTO) $(TEST_DESTDIR) $(TEST_FONT_STAGE)

.PHONY: test-hd-shell
test-hd-shell: test-hd-shell.img

# The same files as a plain host directory, for QEMU's virtual FAT driver
# (-drive file=fat:rw:test-dir,format=raw,...): no disk image to build and
# size, no mkfs.fat or mtools.  See the ptos-smoketest skill for the
# invocations.
TEST_DIR = test-dir

.PHONY: test-dir
test-dir: $(TEST_CLONE_ABI_FILES) $(TEST_GLOBAL_BUILD) $(LDSO_RUNTIME_FILES) $(LDSO_TEST_APP) $(TEST_HD_FILES) $(TEST_FONT_FILES) $(shell find $(TEST_DESTDIR) -type f)
	@echo '  MKDIR  $(TEST_DIR)'
	@rm -rf $(TEST_DIR)
	@mkdir -p $(TEST_DIR)
	@cp -R $(TEST_HD_FILES) $(if $(TEST_GLOBAL_BUILD),obj/global-stage/AUTO) $(TEST_DIR)/
	@cp -R $(TEST_DESTDIR) $(TEST_FONT_STAGE) $(TEST_DIR)/

ifdef ARCH_ARM
# A desk accessory is not part of the regression image: load this probe
# explicitly when validating the ARM accessory entry path.
obj/arm_acc_probe.o: tests/arm_acc_probe.c $(AUTOCONF_H) | obj
	$(TEST_CC) $(TEST_CFLAGS) $(DEPFLAGS) -c $< -o $@

ACCPROBE.ACC: $(LIBCMINI_CRT0) obj/arm_acc_probe.o $(LIBCMINI_LIB)
	$(TEST_LD) $(TEST_LDFLAGS) $(LIBCMINI_CRT0) obj/arm_acc_probe.o -L$(dir $(LIBCMINI_LIB)) -lcmini $(TEST_LIBS) -o $@

.PHONY: arm-acc-probe
arm-acc-probe: ACCPROBE.ACC
endif

else # !CONF_WITH_REGRESSION_TESTS

.PHONY: test-hd test-dir
test-hd test-dir:
	@echo 'Enable CONF_WITH_REGRESSION_TESTS first (make menuconfig)'

endif

# Unconditional, unlike the CONF_WITH_REGRESSION_TESTS block above: "clean"
# and "distclean" are in UNCONFIGURED_GOALS, so obj/auto.conf is never
# included for those goals and CONF_WITH_REGRESSION_TESTS reads as unset
# regardless of .config -- anything gated on it here would silently never
# run under "make clean", leaving runtests.tos/tests/run_tests.c and
# lib/libcmini/build/ behind.
TOCLEAN += runvec.tos pwroffv.tos rebootv.tos coldbtv.tos haltv.tos cliargs.tos
TOCLEAN += tests/run_tests.c runtests.tos poweroff.tos reboot.tos coldboot.tos \
           runvec.tos pwroffv.tos rebootv.tos coldbtv.tos haltv.tos \
           halt.tos pieprobe.tos LOADFAIL.TOS ISOPROBE.TOS HIIMAGE.TOS GROUPCH.TOS NESTCH.TOS PROCXIT.TOS GLOBALCH.TOS GLBSRC.TOS GLBCHK.TOS \
           relocprobe-unpacked.tos PTRELOC.TOS \
           relocprobe2-unpacked.tos PTRELOC2.TOS \
           test-hd.img FIRST.TOS ACCPROBE.ACC pbench.prg pbench-hd.img
TOCLEAN_POST += libcmini-clean

.PHONY: libcmini-clean
libcmini-clean:
	-@$(LIBCMINI_MAKE) clean 2>/dev/null || true

#
# Clean
#

TOCLEAN += $(GEN_SRC)

.PHONY: clean
clean: $(TOCLEAN_POST)
	rm -f $(TOCLEAN)
	rm -rf test-dir obj/freetype-build obj/ldso

.PHONY: distclean
distclean: clean
	rm -rf dep
	rm -f $(KCONFIG_CONFIG) $(KCONFIG_CONFIG).old defconfig

#
# Every object depends on the configuration, and none can be compiled
# before the generated sources exist.  This has to come after the last
# GEN_SRC assignment, because prerequisites are expanded when read.
#

$(OBJECTS) $(EXTRA_OBJ): $(AUTOCONF_H)
$(OBJECTS) $(EXTRA_OBJ): | $(GEN_SRC)
$(DESK_OBJ): $(AUTOCONF_H)
$(DESK_OBJ): | $(GEN_SRC)

#
# Header dependencies, generated by the compiler along with the objects
#

-include $(wildcard obj/*.d)

.PHONY: cuis-contract-test
cuis-contract-test:
	python3 tools/test-cuis.py
