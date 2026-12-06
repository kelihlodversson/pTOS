#
# desk/program.mk - EmuDesk as a program (CONF_EXTERNAL_DESK)
#
# The external x32 desktop links the native dynamic CRT, GEM bindings and
# userspace libraries. ARM and m68k use the external shell until their
# libaes backends are available.
#
# Copyright (C) 2026 The pTOS development team
#
# This file is distributed under the GPL, version 2 or at your
# option any later version.  See doc/license.txt for details.
#

DESK_PRG = emudesk.prg
DESK_OBJDIR = obj/desk
DESK_OBJ = $(addprefix $(DESK_OBJDIR)/,$(desk-prog-y))
ifeq ($(CONF_WITH_CDIS_SURFACES),y)
DESK_OBJ += $(DESK_OBJDIR)/desk_vdi.o
DESK_VDI_DEP = obj/libvdi/libvdi.so
DESK_VDI_LINK = -Lobj/libvdi -lvdi
$(DESK_OBJDIR)/desk_vdi.o: DESK_CFLAGS += -Ilib/gemlib -Ilib/vdi/include
$(DESK_OBJDIR)/desk_vdi.o: lib/gemlib/mt_gem.h include/libvdi_driver.h lib/vdi/include/compiler.h
else
DESK_VDI_DEP = obj/x32/libptos-vdi.a
endif

# Keep the desktop's private AES wrappers local to the executable.
DESK_CFLAGS = $(X32_CLI_CFLAGS) $(LDSO_APP_CFLAGS) -DX32_USERLAND -Idesk/x32 -Iinclude -Iobj -Idesk -Iaes -Iaes/shared -Iutil -Iinclude/arch/x86_64 -ffunction-sections -fdata-sections -fvisibility=hidden
$(DESK_OBJDIR)/%.o: desk/x32/%.c $(AUTOCONF_H) | $(DESK_OBJDIR)
	$(X32_CC) $(DESK_CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@
DESK_CFILE_FLAGS = $(strip $(DESK_CFLAGS) $($(current_dir)_copts))

$(DESK_OBJDIR):
	@mkdir -p $@

# the translated sources (po/POTFILES.in) of a multi-language image, or of
# one in a language other than English, are compiled from their .tr.c, like
# the kernel's (see "Mono-country translated" in the top level Makefile)
ifeq (,$(and $(UNIQUE),$(filter us,$(ETOSLANG))))
$(DESK_OBJDIR)/%.o : %.tr.c | $(DESK_OBJDIR)
	$(X32_CC) $(DESK_CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

$(DESK_OBJ): $(filter desk/%,$(TRANS_SRC))
endif

$(DESK_OBJDIR)/%.o: %.c $(AUTOCONF_H) | $(DESK_OBJDIR)
	$(X32_CC) $(DESK_CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

# the version string, generated into obj/ (see the top level Makefile)
$(DESK_OBJDIR)/version.o: obj/version.c | $(DESK_OBJDIR)
	$(X32_CC) $(DESK_CFILE_FLAGS) $(DEPFLAGS) -c $< -o $@

$(DESK_PRG): $(PTLIBC_CRT) obj/libaes/string_helpers.o $(DESK_OBJ) $(DESK_VDI_DEP) $(PTLIBC_SHARED_DIR)/libc.so obj/libaes/libaes.so $(LIBAES_BINDINGS)
	$(X32_CC) $(LDSO_APP_LDFLAGS) -Wl,--gc-sections -o $@ $(filter %.o %.a,$^) -Lobj/libaes -laes $(DESK_VDI_LINK) $(PTLIBC_LINK)

-include $(DESK_OBJ:.o=.d)
