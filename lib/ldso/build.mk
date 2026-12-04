# Freestanding userspace of the runtime linker: x32 (#660) and ARM (#693).  A
# backend selects its flags here, and its directory under lib/ldso/arch/.
LDSO_CFLAGS-$(ARCH_X86_64) = -mx32 -march=x86-64
LDSO_LDFLAGS-$(ARCH_X86_64) = -Wl,-m,elf32_x86_64
LDSO_ARCH-$(ARCH_X86_64) = x32
# ARM state, hard-float EABI, for the oldest core the system runs on (the same
# programs go on the card of every Raspberry Pi, as for EmuDesk).
LDSO_CFLAGS-$(ARCH_ARM) = -march=armv6k -mtune=arm1176jzf-s -marm -mfpu=vfp -mfloat-abi=hard
LDSO_ARCH-$(ARCH_ARM) = arm
# The pTOS m68k SDK provides ordinary GOT/PLT PIC as well as PRG output.
# Reuse the kernel prefix for the SDK choice, retaining a separate override
# for developers who select a legacy kernel compiler.
LDSO_M68K_PREFIX ?= $(if $(BUILD_TOOLCHAIN_PTOS),$(CROSS_COMPILE),m68k-unknown-ptos-prgelf-)
LDSO_CFLAGS-$(ARCH_M68K) = -m68020 $(M68K_LRA_FLAGS) -fno-asynchronous-unwind-tables -fno-unwind-tables
LDSO_LDFLAGS-$(ARCH_M68K) = -Wl,-z,max-page-size=4096,-z,common-page-size=4096,--build-id=none
LDSO_ARCH-$(ARCH_M68K) = m68k
LDSO_CC-$(ARCH_M68K) = $(LDSO_M68K_PREFIX)gcc
LDSO_AR-$(ARCH_M68K) = $(LDSO_M68K_PREFIX)ar
LDSO_CC-$(ARCH_X86_64) = $(CC)
LDSO_CC-$(ARCH_ARM) = $(CC)
LDSO_AR-$(ARCH_X86_64) = $(CROSS_COMPILE)ar
LDSO_AR-$(ARCH_ARM) = $(CROSS_COMPILE)ar
LDSO_CC = $(LDSO_CC-y)
LDSO_AR = $(LDSO_AR-y)
ifeq ($(ARCH_M68K),y)
ifeq ($(shell command -v $(LDSO_M68K_PREFIX)gcc 2>/dev/null),)
$(error CONF_WITH_ELF_SHARED on m68k needs $(LDSO_M68K_PREFIX)gcc, a compiler that makes position-independent code, \
        for the runtime linker and its libraries.  Install ptos-sdk-m68k from https://apt.ptos.dev (or ptos-m68k with Homebrew) \
        (or set LDSO_M68K_PREFIX); see .claude/skills/toolchain-install and doc/elf-shared.txt)
endif
endif
# (the linker for bare-metal ARM cannot make a PT_GNU_RELRO: its emulation has none)
LDSO_TEST_DEFS-$(ARCH_ARM) = -DLDSO_TEST_NO_RELRO -DLDSO_TEST_SHARING -fno-tree-loop-distribute-patterns -fno-builtin
# (no libc: the compiler's own calls, as for the interpreter)
LDSO_TEST_SUPPORT-$(ARCH_ARM) = lib/ldso/arch/arm/support.c
LDSO_TEST_LIBS-$(ARCH_ARM) = -lgcc
LDSO_TEST_DEFS-$(ARCH_M68K) = -DLDSO_TEST_SHARING -fno-tree-loop-distribute-patterns -fno-builtin
LDSO_TEST_SUPPORT-$(ARCH_M68K) = lib/ldso/arch/m68k/support.c
LDSO_TEST_LIBS-$(ARCH_M68K) = -lgcc
LDSO_LDFLAGS = $(LDSO_LDFLAGS-y)
LDSO_CFLAGS = $(LDSO_CFLAGS-y) -std=gnu90 -Os -ffreestanding -fPIC \
              -fno-stack-protector -Wall -Wextra -Werror -Ilib/ldso \
              -Ilib/ldso/arch/$(LDSO_ARCH-y)

obj/ldso/dynamic.o: lib/ldso/dynamic.c lib/ldso/dynamic.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CFLAGS) -c $< -o $@

obj/ldso/relocate.o: lib/ldso/relocate.c lib/ldso/relocate.h lib/ldso/dynamic.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CFLAGS) -c $< -o $@

LDSO_BACKEND-$(ARCH_X86_64) = lib/ldso/arch/x32/reloc.c
LDSO_BACKEND-$(ARCH_ARM) = lib/ldso/arch/arm/reloc.c
LDSO_BACKEND-$(ARCH_M68K) = lib/ldso/arch/m68k/reloc.c
obj/ldso/backend.o: $(LDSO_BACKEND-y) lib/ldso/relocate.h lib/ldso/dynamic.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CFLAGS) -c $< -o $@

obj/ldso/graph.o: lib/ldso/graph.c lib/ldso/graph.h lib/ldso/dynamic.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CFLAGS) -c $< -o $@

LDSO_IMAGE_ABI-$(ARCH_X86_64) = lib/ldso/arch/x32/image_abi.c
LDSO_IMAGE_ABI-$(ARCH_ARM) = lib/ldso/arch/arm/image_abi.c
LDSO_IMAGE_ABI-$(ARCH_M68K) = lib/ldso/arch/m68k/image_abi.c
obj/ldso/image_abi.o: $(LDSO_IMAGE_ABI-y) lib/ldso/image.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CFLAGS) -c $< -o $@

obj/ldso/image_plan.o: lib/ldso/image_plan.c lib/ldso/image.h lib/ldso/dynamic.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CFLAGS) -c $< -o $@

obj/ldso/startup.o: lib/ldso/startup.c lib/ldso/launch.h lib/ldso/startup.h lib/entry_role.h lib/ldso/dynamic.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CFLAGS) -c $< -o $@

obj/ldso/image.o: lib/ldso/image.c lib/ldso/image.h lib/ldso/dynamic.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CFLAGS) -c $< -o $@

obj/ldso/libldso.a: obj/ldso/dynamic.o obj/ldso/relocate.o obj/ldso/backend.o obj/ldso/graph.o obj/ldso/image.o obj/ldso/image_abi.o obj/ldso/image_plan.o obj/ldso/startup.o
	$(LDSO_AR) rcs $@ $^

all: obj/ldso/libldso.a

# Compiler-produced DSOs embedded only in the ring-3 self-test.
X32_PROBE_LDSO_HEADERS = lib/ldso/image.h lib/ldso/graph.h lib/ldso/relocate.h lib/ldso/dynamic.h
X32_PROBE_LDSO = tests/ldso_reloc/probe.c tests/ldso_reloc/blobs.S \
                 obj/ldso/test/libleaf.so obj/ldso/test/libtest.so obj/ldso/libldso.a

obj/ldso/test/libleaf.so: tests/ldso_reloc/leaf.c
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) -nostdlib -shared -Wl,--hash-style=sysv,-soname,libleaf.so $< -o $@

obj/ldso/test/libtest.so: tests/ldso_reloc/library.c obj/ldso/test/libleaf.so
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) -nostdlib -shared -Wl,--hash-style=sysv,-soname,libtest.so $< -Lobj/ldso/test -lleaf -o $@

obj/ldso/test/probe.so: tests/interp_probe/start.S tests/interp_probe/check.c lib/ldso/launch.h
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) -fvisibility=hidden -nostdlib -shared -Wl,--hash-style=sysv,-e,_start -o $@ $(filter %.c %.S,$^)

obj/ldso/test/dyntest.elf: tests/interp_probe/program.S obj/ldso/test/libtest.so
	$(LDSO_CC) $(LDSO_LDFLAGS) -mx32 -nostdlib -no-pie -Wl,--no-as-needed,--hash-style=sysv,-e,_start \
	  -Wl,--dynamic-linker,/GEMSYS/LIB/X32/PROBE.SO -o $@ $< \
	  -Lobj/ldso/test -ltest -Wl,-rpath-link,obj/ldso/test

ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: obj/ldso/test/probe.so obj/ldso/test/dyntest.elf
endif

obj/ldso/test/interp-fixtures.stamp: tools/make-interp-fixtures.py obj/ldso/test/probe.so obj/ldso/test/dyntest.elf x32hello.elf
	python3 tools/make-interp-fixtures.py obj/ldso/test
	@touch $@
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: obj/ldso/test/interp-fixtures.stamp
endif

obj/ldso/test/dynpie.elf: tests/interp_probe/program.S obj/ldso/test/libtest.so
	$(LDSO_CC) $(LDSO_LDFLAGS) -mx32 -nostdlib -pie -Wl,--no-as-needed,--hash-style=sysv,-e,_start \
	  -Wl,--dynamic-linker,/GEMSYS/LIB/X32/PROBE.SO -o $@ $< \
	  -Lobj/ldso/test -ltest -Wl,-rpath-link,obj/ldso/test
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: obj/ldso/test/dynpie.elf
endif

# Standalone interpreter, independent of libc and the kernel link engine.
LDSO_START-$(ARCH_X86_64) = lib/ldso/arch/x32/start.S lib/ldso/arch/x32/bootstrap.c lib/ldso/arch/x32/syscall.c
LDSO_START-$(ARCH_ARM) = lib/ldso/arch/arm/start.S lib/ldso/arch/arm/bootstrap.c lib/ldso/arch/arm/syscall.c \
                         lib/ldso/arch/arm/support.c
LDSO_START_FLAGS-$(ARCH_ARM) = -fno-tree-loop-distribute-patterns -fno-builtin -Wl,-z,noexecstack
LDSO_START_LIBS-$(ARCH_ARM) = -lgcc
LDSO_START-$(ARCH_M68K) = lib/ldso/arch/m68k/start.S lib/ldso/arch/m68k/bootstrap.c lib/ldso/arch/m68k/syscall.c \
                          lib/ldso/arch/m68k/support.c
LDSO_START_FLAGS-$(ARCH_M68K) = -fno-tree-loop-distribute-patterns -fno-builtin
LDSO_START_LIBS-$(ARCH_M68K) = -lgcc
obj/ldso/ld.so: lib/ldso/runtime.c lib/ldso/launch.c lib/ldso/launch.h lib/ldso/bootstrap_image.h $(LDSO_START-y) obj/ldso/libldso.a $(AUTOCONF_H) \
                lib/ldso/runtime.h lib/ldso/exports.map $(X32_PROBE_LDSO_HEADERS) lib/ldso/startup.h
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) $(LDSO_START_FLAGS-y) \
	  -fvisibility=hidden -nostdlib -shared \
	  -Wl,--no-undefined,--hash-style=sysv,-z,now,-e,_start,--version-script,lib/ldso/exports.map \
	  -o $@ $(filter %.c %.S,$^) $(filter %.a,$^) $(LDSO_START_LIBS-y)
all: obj/ldso/ld.so

obj/ldso/test/librt.so: tests/ldso_runtime/leaf.c tools/make-partial-bss.py $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) -nostdlib -shared -Wl,--hash-style=sysv,-soname,librt.so,--section-start,.partial_bss=0x20000 $< -o $@
	python3 tools/make-partial-bss.py $@
obj/ldso/test/libdyn.so: tests/ldso_runtime/library.c obj/ldso/test/librt.so $(AUTOCONF_H)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) \
	  -nostdlib -shared -Wl,--hash-style=sysv,-soname,libdyn.so $< -Lobj/ldso/test -lrt -o $@
LDSO_INTERP-$(ARCH_X86_64) = /GEMSYS/LIB/X32/LD.SO
LDSO_INTERP-$(ARCH_ARM) = /GEMSYS/LIB/$(LDSO_LIBNAME-y)/LD.SO
LDSO_INTERP-$(ARCH_M68K) = /GEMSYS/LIB/M68K/LD.SO
LDSO_LIBNAME-$(ARCH_ARM) = ARM
LDSO_LIBNAME-$(ARCH_M68K) = M68K
LDSO_TEST_START-$(ARCH_X86_64) = tests/ldso_runtime/start.S
LDSO_TEST_START-$(ARCH_ARM) = tests/ldso_runtime/start_arm.S
LDSO_TEST_START-$(ARCH_M68K) = tests/ldso_runtime/start_m68k.S
LDSO_SYSCALL-$(ARCH_X86_64) = lib/ldso/arch/x32/syscall.c
LDSO_SYSCALL-$(ARCH_ARM) = lib/ldso/arch/arm/syscall.c
LDSO_SYSCALL-$(ARCH_M68K) = lib/ldso/arch/m68k/syscall.c
# a fixed-address executable in the window the kernel admits, headers
# included (the linker for ARM puts them a page below the text segment), with a stack that
# does not execute
LDSO_APP_BASE-$(ARCH_ARM) = -Wl,-Ttext-segment=0x401000 -Wl,-z,noexecstack
# (the GNU/Linux linker drops a library nothing refers to, which the failure fixtures are)
LDSO_APP_BASE-$(ARCH_M68K) = -Wl,-Ttext-segment=0x401000 -Wl,-z,noexecstack -Wl,--no-as-needed
LDSO_APP_BASE-$(ARCH_X86_64) = -Wl,-Ttext-segment=0x400000 -Wl,-z,noexecstack -Wl,--no-as-needed
LDSO_APP_BASE = $(LDSO_APP_BASE-y)
LDSO_STATIC_BASE-$(ARCH_X86_64) = $(LDSO_APP_BASE)
LDSO_STATIC_BASE-$(ARCH_ARM) = -Wl,-Ttext=0
LDSO_STATIC_BASE-$(ARCH_M68K) = -Wl,-Ttext=0
obj/ldso/test/STKVEC.ELF: $(LDSO_TEST_START-y) tests/ldso_runtime/static_program.c $(LDSO_SYSCALL-y) $(LDSO_TEST_SUPPORT-y) include/pexecve.h lib/ldso/startup.h lib/ldso/build.mk $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) -fno-pic -fno-pie -DPTOS_STATIC_PROBE -nostdlib -no-pie -static \
	  -DPTOS_TEST_EXEC_REPLACE=$(if $(CONF_WITH_EXEC_REPLACE),1,0) \
	  -DPTOS_TEST_PRG=$(if $(LDSO_VECTOR_TEST_PRG),1,0) \
	  $(LDSO_STATIC_BASE-y) -Wl,--emit-relocs,-e,_start,-z,noexecstack -o $@ $(filter %.c %.S,$^) $(LDSO_TEST_LIBS-y)
ifeq ($(CONF_WITH_ELF_VECTOR_ENTRY_TEST),y)
all: obj/ldso/test/STKVEC.ELF
LDSO_STATIC_TEST_APP := obj/ldso/test/STKVEC.ELF
ifeq ($(ARCH_M68K),y)
ifndef BUILD_TOOLCHAIN_ELF
LDSO_VECTOR_TEST_PRG = obj/ldso/test/VEC.PRG
LDSO_STATIC_TEST_APP += $(LDSO_VECTOR_TEST_PRG)
endif
endif
endif
obj/ldso/test/soapp.elf: LDSO_RUNTIME_APP_LINK = -no-pie $(LDSO_APP_BASE)
obj/ldso/test/soapp-pie.elf: LDSO_RUNTIME_APP_LINK = -pie -Wl,-z,noexecstack
obj/ldso/test/soapp.elf obj/ldso/test/soapp-pie.elf: $(LDSO_TEST_START-y) tests/ldso_runtime/program.c $(LDSO_SYSCALL-y) $(LDSO_TEST_SUPPORT-y) obj/ldso/test/libdyn.so $(AUTOCONF_H)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) $(LDSO_TEST_DEFS-y) -nostdlib $(LDSO_RUNTIME_APP_LINK) \
	  -Wl,--export-dynamic,--hash-style=sysv,-e,_start,--dynamic-linker,$(LDSO_INTERP-y) \
	  -o $@ $(filter %.c %.S,$^) -Lobj/ldso/test -ldyn -Wl,-rpath-link,obj/ldso/test $(LDSO_TEST_LIBS-y)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: obj/ldso/test/soapp.elf
endif
ifneq ($(ARCH_ARM)$(ARCH_M68K)$(ARCH_X86_64),)
obj/ldso/test/libmiss.so obj/ldso/test/libbad.so: obj/ldso/test/lib%.so: tests/ldso_arm/miss.c $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) -nostdlib -shared -Wl,--hash-style=sysv,-soname,lib$*.so $< -o $@
# the program again, wanting one more library (that is not there, or is not
# a library), and with another interpreter (that is not there)
LDSO_FAIL_SRC = $(LDSO_TEST_START-y) tests/ldso_runtime/program.c $(LDSO_SYSCALL-y) $(LDSO_TEST_SUPPORT-y) obj/ldso/test/libdyn.so $(AUTOCONF_H)
obj/ldso/test/needmiss.elf: $(LDSO_FAIL_SRC) obj/ldso/test/libmiss.so
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) $(LDSO_TEST_DEFS-y) -nostdlib -no-pie $(LDSO_APP_BASE) \
	  -Wl,--export-dynamic,--hash-style=sysv,-e,_start,--dynamic-linker,$(LDSO_INTERP-y) \
	  -o $@ $(filter %.c %.S,$^) -Lobj/ldso/test -ldyn -lmiss -Wl,-rpath-link,obj/ldso/test $(LDSO_TEST_LIBS-y)
obj/ldso/test/needbad.elf: $(LDSO_FAIL_SRC) obj/ldso/test/libbad.so
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) $(LDSO_TEST_DEFS-y) -nostdlib -no-pie $(LDSO_APP_BASE) \
	  -Wl,--export-dynamic,--hash-style=sysv,-e,_start,--dynamic-linker,$(LDSO_INTERP-y) \
	  -o $@ $(filter %.c %.S,$^) -Lobj/ldso/test -ldyn -lbad -Wl,-rpath-link,obj/ldso/test $(LDSO_TEST_LIBS-y)
obj/ldso/test/nointrp.elf: $(LDSO_FAIL_SRC)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CFLAGS) $(LDSO_TEST_DEFS-y) -nostdlib -no-pie $(LDSO_APP_BASE) \
	  -Wl,--export-dynamic,--hash-style=sysv,-e,_start,--dynamic-linker,/GEMSYS/LIB/$(LDSO_LIBNAME-y)/NOSUCH.SO \
	  -o $@ $(filter %.c %.S,$^) -Lobj/ldso/test -ldyn -Wl,-rpath-link,obj/ldso/test $(LDSO_TEST_LIBS-y)
endif

obj/ldso/test/runtime-fixtures.stamp: tools/make-ldso-fixtures.py obj/ldso/ld.so obj/ldso/test/soapp.elf obj/ldso/test/soapp-pie.elf
	python3 tools/make-ldso-fixtures.py obj/ldso
	@touch $@
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: obj/ldso/test/runtime-fixtures.stamp
endif

ifdef ARCH_X86_64
# Separate dynamic CRT/client subset. Reuse pt/libc environment handling and
# pTOS utilities without changing the legacy CRT or claiming a complete libc.
LDSO_CLIENT_CFLAGS = $(LDSO_CFLAGS) -fno-builtin -Ilib/ldso/client \
                     -Ilib/pt-libc/include -Ilib/pt-libc/sources
LDSO_CLIENT_MINI = $(addprefix lib/pt-libc/sources/,getenv.c fsfirst.c cmpt_dta.c cmpt_directory.c cmpt_search.c cmpt_search_set.c)
LDSO_UTIL_CFLAGS = $(LDSO_CFLAGS) -fno-builtin -fno-tree-loop-distribute-patterns \
                  -Iinclude -Iobj -Iutil
obj/ldso/sharedutil.o: lib/ldso/client/sharedutil.c util/string.c $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_UTIL_CFLAGS) -c $< -o $@
obj/ldso/sharedprint.o: util/doprintf.c $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_UTIL_CFLAGS) -c $< -o $@
LDSO_MEMORY-$(ARCH_X86_64) = util/arch/x86_64/memmove.c
obj/ldso/sharedmemory.o: $(LDSO_MEMORY-y) $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_UTIL_CFLAGS) -c $< -o $@
LDSO_DYNCRT-$(ARCH_X86_64) = lib/ldso/arch/x32/dyncrt.S
obj/ldso/dyncrt.o: $(LDSO_DYNCRT-y) $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CFLAGS) -c $< -o $@
# Compatibility name for builds that used the old accessory-specific CRT.
obj/ldso/dynacccrt.o: obj/ldso/dyncrt.o
	cp $< $@
obj/ldso/libptos.so: lib/ldso/client/client.c lib/ldso/client/ptos.h \
                    lib/ldso/client/exports.map $(LDSO_CLIENT_MINI) lib/ldso/arch/x32/syscall.c \
                    obj/ldso/sharedutil.o obj/ldso/sharedprint.o obj/ldso/sharedmemory.o \
                    lib/ldso/runtime.h lib/ldso/startup.h lib/entry_role.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -nostdlib -shared \
	  -Wl,--no-undefined,--hash-style=sysv,-z,now,-soname,libptos.so,-init,__ptos_client_init \
	  -Wl,--version-script,lib/ldso/client/exports.map -o $@ $(filter %.c %.o,$^)
all: obj/ldso/dyncrt.o obj/ldso/dynacccrt.o obj/ldso/libptos.so

obj/ldso/test/libuse.so: tests/ldso_client/library.c obj/ldso/libptos.so lib/ldso/client/ptos.h
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -nostdlib -shared -Wl,--hash-style=sysv,-z,now,-soname,libuse.so \
	  -o $@ $< -Lobj/ldso -lptos
obj/ldso/test/client.elf: LDSO_CLIENT_LINK = -no-pie
obj/ldso/test/clientpie.elf: LDSO_CLIENT_LINK = -pie
obj/ldso/test/client.elf obj/ldso/test/clientpie.elf: tests/ldso_client/program.c tests/x32_probe/exec.h obj/ldso/dyncrt.o \
                        obj/ldso/test/libuse.so obj/ldso/libptos.so lib/ldso/client/ptos.h
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -nostdlib $(LDSO_CLIENT_LINK) \
	  -Wl,--export-dynamic,--hash-style=sysv,-z,now,-e,_start,--dynamic-linker,/GEMSYS/LIB/X32/LD.SO \
	  -o $@ $(filter %.c %.S %.o,$^) -Lobj/ldso/test -luse -Lobj/ldso -lptos
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: obj/ldso/test/client.elf obj/ldso/test/clientpie.elf
endif

# Native consumers use the ordinary ELF interpreter and shared runtime.
LDSO_APP_CFLAGS = -fPIC
LDSO_APP_LDFLAGS = $(LDSO_CFLAGS-y) $(LDSO_LDFLAGS) -nostdlib -no-pie \
                  -Wl,--hash-style=sysv,-z,now,-z,noexecstack,-e,_start \
                  -Wl,--dynamic-linker,/GEMSYS/LIB/X32/LD.SO \
                  -Wl,-Ttext-segment=0x400000
endif # ARCH_X86_64

LDSO_RUNTIME_DIR = obj/ldso/runtime/GEMSYS
ifdef ARCH_X86_64
LDSO_RUNTIME_FILES = $(LDSO_RUNTIME_DIR)/LIB/X32/LD.SO $(LDSO_RUNTIME_DIR)/LIB/X32/LIBPTOS.SO
$(LDSO_RUNTIME_DIR)/LIB/X32/LD.SO: obj/ldso/ld.so
	@mkdir -p $(@D)
	cp $< $@
$(LDSO_RUNTIME_DIR)/LIB/X32/LIBPTOS.SO: obj/ldso/libptos.so
	@mkdir -p $(@D)
	cp $< $@
endif
ifneq ($(ARCH_ARM)$(ARCH_M68K),)
# The interpreter, and the libraries and the program of the regression test
# (tests/ldso_dynamic): the libraries beside the interpreter, the program
# where the harness is.
LDSO_RUNTIME_FILES = $(LDSO_RUNTIME_DIR)/LIB/$(LDSO_LIBNAME-y)/LD.SO $(LDSO_RUNTIME_DIR)/LIB/$(LDSO_LIBNAME-y)/LIBRT.SO \
                     $(LDSO_RUNTIME_DIR)/LIB/$(LDSO_LIBNAME-y)/LIBDYN.SO $(LDSO_RUNTIME_DIR)/LIB/$(LDSO_LIBNAME-y)/LIBBAD.SO
# the program, and three that must fail: a library that is not there, one that is
# not an ELF object, and an interpreter that is not there
LDSO_TEST_APP = obj/ldso/runtime/LDSOAPP.ELF obj/ldso/runtime/NEEDMISS.ELF \
                obj/ldso/runtime/NEEDBAD.ELF obj/ldso/runtime/NOINTRP.ELF
$(LDSO_RUNTIME_DIR)/LIB/$(LDSO_LIBNAME-y)/LD.SO: obj/ldso/ld.so
	@mkdir -p $(@D)
	cp $< $@
$(LDSO_RUNTIME_DIR)/LIB/$(LDSO_LIBNAME-y)/LIBRT.SO: obj/ldso/test/librt.so
	@mkdir -p $(@D)
	cp $< $@
$(LDSO_RUNTIME_DIR)/LIB/$(LDSO_LIBNAME-y)/LIBDYN.SO: obj/ldso/test/libdyn.so
	@mkdir -p $(@D)
	cp $< $@
obj/ldso/runtime/LDSOAPP.ELF: obj/ldso/test/soapp.elf
	@mkdir -p $(@D)
	cp $< $@
obj/ldso/runtime/NEEDMISS.ELF: obj/ldso/test/needmiss.elf
	@mkdir -p $(@D)
	cp $< $@
obj/ldso/runtime/NEEDBAD.ELF: obj/ldso/test/needbad.elf
	@mkdir -p $(@D)
	cp $< $@
obj/ldso/runtime/NOINTRP.ELF: obj/ldso/test/nointrp.elf
	@mkdir -p $(@D)
	cp $< $@
# libbad.so is a library cut short
$(LDSO_RUNTIME_DIR)/LIB/$(LDSO_LIBNAME-y)/LIBBAD.SO: obj/ldso/test/libbad.so
	@mkdir -p $(@D)
	head -c 100 $< > $@
endif
all: $(LDSO_RUNTIME_FILES)
$(LDSO_RUNTIME_DIR): $(LDSO_RUNTIME_FILES)
	@true
