#
# desk/program.mk - EmuDesk as a program (CONF_EXTERNAL_DESK)
#
# The external desktop links the native dynamic CRT, GEM bindings and userspace libraries.
#
# Copyright (C) 2026 The pTOS development team
#
# This file is distributed under the GPL, version 2 or at your
# option any later version.  See doc/license.txt for details.
#

DESK_PRG = emudesk.prg
DESK_OBJDIR = obj/desk
DESK_OBJ = $(addprefix $(DESK_OBJDIR)/,$(desk-prog-y))
DESK_OBJ += $(DESK_OBJDIR)/desk_vdi.o
DESK_VDI_DEP = obj/libvdi/libvdi.so
DESK_VDI_LINK = -Lobj/libvdi -lvdi
ifneq ($(ARCH_X86_64),y)
DESK_OBJ += $(DESK_OBJDIR)/gemdos_syscall.o
$(DESK_OBJDIR)/gemdos_syscall.o: $(LDSO_SYSCALL-y) $(AUTOCONF_H) | $(DESK_OBJDIR)
	$(LDSO_CC) $(DESK_CFLAGS) -c $< -o $@
endif
$(DESK_OBJDIR)/desk_vdi.o: DESK_CFLAGS += -Ilib/gemlib -Ilib/vdi/include
$(DESK_OBJDIR)/desk_vdi.o: lib/gemlib/mt_gem.h include/libvdi_driver.h lib/vdi/include/compiler.h

# Keep the desktop's private AES wrappers local to the executable.
DESK_NATIVE_INCLUDES = $(if $(ARCH_X86_64),-Idesk/x32,-idirafter desk/x32) -Iinclude/arch/$(ARCH)
DESK_AS_FLAGS-$(ARCH_M68K) = -Wa,--register-prefix-optional
DESK_CFLAGS = $(DESK_AS_FLAGS-y) $(filter-out -Wextra -Werror,$(LDSO_CFLAGS)) -fno-builtin -fno-tree-loop-distribute-patterns -DDESK_USERLAND               $(DESK_NATIVE_INCLUDES) -Iinclude -Iobj -Idesk -Iaes -Iaes/shared -Iutil -ffunction-sections -fdata-sections -fvisibility=hidden
$(DESK_OBJDIR)/%.o: desk/x32/%.c $(AUTOCONF_H) | $(DESK_OBJDIR)
	$(LDSO_CC) $(DESK_CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@
DESK_CFILE_FLAGS = $(strip $(DESK_CFLAGS) $($(current_dir)_copts))

$(DESK_OBJDIR):
	@mkdir -p $@

# the translated sources (po/POTFILES.in) of a multi-language image, or of
# one in a language other than English, are compiled from their .tr.c, like
# the kernel's (see "Mono-country translated" in the top level Makefile)
ifeq (,$(and $(UNIQUE),$(filter us,$(ETOSLANG))))
$(DESK_OBJDIR)/%.o : %.tr.c | $(DESK_OBJDIR)
	$(LDSO_CC) $(DESK_CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

$(DESK_OBJ): $(filter desk/%,$(TRANS_SRC))
endif

$(DESK_OBJDIR)/%.o: %.c $(AUTOCONF_H) | $(DESK_OBJDIR)
	$(LDSO_CC) $(DESK_CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

# the version string, generated into obj/ (see the top level Makefile)
$(DESK_OBJDIR)/version.o: obj/version.c | $(DESK_OBJDIR)
	$(LDSO_CC) $(DESK_CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

$(DESK_PRG): $(PTLIBC_CRT) obj/libaes/string_helpers.o $(DESK_OBJ) $(DESK_VDI_DEP) $(PTLIBC_SHARED_DIR)/libc.so obj/libaes/libaes.so $(LIBAES_BINDINGS)
	$(LDSO_CC) $(LDSO_APP_LDFLAGS) -Wl,--gc-sections -o $@ $(filter %.o %.a,$^) -Lobj/libaes -laes $(DESK_VDI_LINK) $(PTLIBC_LINK) -lgcc

-include $(DESK_OBJ:.o=.d)

# A native accessory opens and redraws an independent window at desktop boot.
obj/desk/NATIVES.ACC: $(PTLIBC_CRT) tests/native_desktop/accessory.c tests/x32_desktop/window_paint.h aes/gemsuper.h include/aesopcodes.h $(LIBAES_BINDINGS) obj/libaes/libaes.so $(PTLIBC_SHARED_DIR)/libc.so $(AUTOCONF_H) | $(DESK_OBJDIR)
	$(LDSO_CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Ilib/gemlib/ptos -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o %.a,$^) -Lobj/libaes -laes $(PTLIBC_LINK)

ifeq ($(ARCH_M68K),y)
obj/desk/CLASSIC.ACC: tests/native_desktop/legacy_accessory.S | $(DESK_OBJDIR)
	$(LDSO_CC) -m68000 -nostdlib -no-pie -Wl,-m,m68kmintelf,-e,_start,--build-id=none -o $@ $<
endif
