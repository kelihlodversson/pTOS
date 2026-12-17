# Standard and m68k fastcall builds share the source and dependency rules.
ifeq ($(LIBAES_FAST),y)
LIBAES_OBJDIR = obj/libaes/fastcall
LIBAES_ABI = -mfastcall
LIBAES_NAME = libaesf.so
LIBAES_VDI = obj/libvdi/libvdif.so
LIBAES_LIBC = $(PTLIBC_FAST_SHARED)
LIBAES_LINK = $(PTLIBC_FAST_SHARED) -Wl,-rpath-link,$(PTLIBC_CMPT_DIR)/mfastcall
else
LIBAES_OBJDIR = obj/libaes
LIBAES_NAME = libaes.so
LIBAES_VDI = obj/libvdi/libvdi.so
LIBAES_LIBC = $(PTLIBC_SHARED_DIR)/libc.so
LIBAES_LINK = $(PTLIBC_LINK)
endif

# Classic bindings are linked into each native client from GEMlib.
LIBAES_BINDINGS = obj/gemlib/$(LDSO_ARCH-y)/libgem.a
$(LIBAES_BINDINGS): $(wildcard lib/gemlib/ptos/*.[ch]) lib/gemlib/ptos/build.mk include/libaes.h include/aesglobal.h
	$(MAKE) -C lib/gemlib BACKEND=ptos ARCH=$(LDSO_ARCH-y) PTOS_INCLUDE="$(abspath include)" PTOS_BUILD="$(abspath $(@D))" CC="$(LDSO_CC)" AR="$(LDSO_AR)"

# Ordinary shared ELF, distinct from the historic fixed-image import stubs.
PTLIBC_LINK += -Wl,-rpath-link,$(abspath obj/libvdi):$(abspath obj/ldso)
LIBAES_RELRO-$(ARCH_X86_64) = -Wl,-z,relro
LIBAES_RELRO-$(ARCH_M68K) = -Wl,-z,relro
LIBAES_AS_FLAGS-$(ARCH_M68K) = -Wa,--register-prefix-optional
LIBAES_CFLAGS = $(LIBAES_ABI) $(LIBAES_AS_FLAGS-y) -DLIBAES_CONTEXTS $(LDSO_CFLAGS) -DOB_WALK_COORD=LONG -MMD -MP -Iinclude -Iobj -Iutil $(if $(ARCH_X86_64),,-Iinclude/arch/$(ARCH))
LIBAES_TRANSPORT-y = lib/aes/transport.c
LIBAES_OS_OBJECTS = $(if $(ARCH_X86_64),$(LIBAES_OBJDIR)/draw_memory.o,$(LIBAES_OBJDIR)/gemdos_syscall.o)
$(LIBAES_OBJDIR)/gemdos_syscall.o: $(LDSO_SYSCALL-y) $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
LIBAES_ARCH_HEADERS-y = -Iinclude/arch/$(ARCH)
LIBAES_CONTEXT_HEADERS = include/cuis_poll.h lib/aes/native_bindings.h lib/aes/menu_state.h lib/aes/shell_state.h lib/aes/resource_state.h lib/aes/app_context.h lib/aes/window_state.h lib/aes/graphics_state.h lib/aes/desktop_state.h \
    lib/aes/layout.h lib/aes/style.h aes/shared/gemmenubar.h aes/shared/gemdesk.h aes/shared/gemslidegeom.h aes/shared/gemframe.h aes/shared/gemframeids.h \
    include/bdosdefs.h include/libaes.h include/aesglobal.h include/mform.h include/obdefs.h include/grect.h include/portab.h
$(LIBAES_OBJDIR)/application.o $(LIBAES_OBJDIR)/lifecycle.o $(LIBAES_OBJDIR)/graphics.o $(LIBAES_OBJDIR)/gemwindows.o $(LIBAES_OBJDIR)/desktop.o $(LIBAES_OBJDIR)/draw.o $(LIBAES_OBJDIR)/resources.o $(LIBAES_OBJDIR)/menubar.o $(LIBAES_OBJDIR)/shell.o $(LIBAES_OBJDIR)/startup.o $(LIBAES_OBJDIR)/forms.o: $(LIBAES_CONTEXT_HEADERS)
$(LIBAES_OBJDIR)/application.o: lib/aes/application.c lib/aes/lifecycle.h lib/aes/desktop.h lib/aes/graphics.h lib/aes/menubar.h lib/aes/application.h include/libaes.h include/aesglobal.h lib/aes/transport.h lib/aes/native_bindings.h include/cuis.h lib/entry_role.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
$(LIBAES_OBJDIR)/gemwindows.o: lib/aes/gemwindows.c lib/aes/desktop.h lib/aes/window_settings.h lib/aes/graphics.h aes/shared/gemslidegeom.h aes/shared/gemsizegeom.h aes/shared/gemmovegeom.h lib/aes/resource_context.h lib/aes/frames.h lib/aes/layout.h aes/shared/gemframegeom.h lib/aes/application.h lib/aes/transport.h include/libaes.h include/aesglobal.h include/cuis.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/window_settings.o: lib/aes/window_settings.c lib/aes/window_settings.h lib/aes/frame_colours.h lib/aes/runtime_state.h lib/aes/transport.h include/directory.h aes/shared/gemframeids.h include/cuis.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/draw_string.o: util/string.c include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -ffunction-sections -fdata-sections -c $< -o $@
LIBAES_MEMORY-$(ARCH_X86_64) = util/arch/x86_64/memmove.c
$(LIBAES_OBJDIR)/draw_memory.o: $(LIBAES_MEMORY-y) include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -ffunction-sections -fdata-sections -c $< -o $@
# Compile shared C units normally, binding their GSX state to a private context.
LIBAES_RENDER_OBJECTS = $(LIBAES_OBJDIR)/gemobjbounds.o $(LIBAES_OBJDIR)/gemcicon.o $(LIBAES_OBJDIR)/gemicon.o $(LIBAES_OBJDIR)/gemrender.o $(LIBAES_OBJDIR)/gemrender_graphics.o $(LIBAES_OBJDIR)/gemgraphutil.o
$(LIBAES_RENDER_OBJECTS): $(LIBAES_OBJDIR)/%.o: aes/shared/%.c aes/shared/gemobjbounds.h aes/shared/gemrender.h aes/shared/gemcicon.h aes/shared/gemrender_binding.h lib/aes/render_bindings.h lib/aes/render_context.h lib/aes/style.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_RENDER_BINDINGS='"render_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemobjwalk.o: aes/shared/gemobjwalk.c aes/gemobjop.h aes/shared/gemrender.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/vdi_binding.o: lib/aes/vdi_binding.c lib/aes/vdi_binding.h include/libvdi_surface.h include/cdisbind.h lib/gemlib/mt_gem.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/vdi/include -Ilib/gemlib -Ilib/pt-libc/include -c $< -o $@
$(LIBAES_OBJDIR)/desktop.o $(LIBAES_OBJDIR)/draw.o: lib/aes/vdi_binding.h include/libvdi_display.h
$(LIBAES_OBJDIR)/alerts.o $(LIBAES_OBJDIR)/draw.o $(LIBAES_OBJDIR)/fsel.o $(LIBAES_OBJDIR)/menubar.o $(LIBAES_OBJDIR)/popup.o: lib/aes/overlay.h
$(LIBAES_OBJDIR)/draw.o: lib/aes/draw.c aes/shared/gemslidegeom.h aes/shared/gemobjbounds.h aes/shared/gemsizegeom.h aes/shared/gemframegeom.h lib/aes/frames.h aes/shared/gemmovegeom.h aes/gemobjop.h lib/aes/style.h aes/shared/gemcicon.h include/vdi_colmap.h lib/aes/resource_context.h aes/shared/gemrender.h lib/aes/render_context.h include/libaes.h include/aesglobal.h lib/aes/transport.h lib/aes/application.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/events.o: lib/aes/events.c lib/aes/lifecycle.h lib/aes/menubar.h lib/aes/application.h lib/aes/transport.h include/libaes.h include/aesglobal.h include/cuis.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
$(LIBAES_OBJDIR)/session.o: lib/aes/session.c include/cuis_wait.h include/cuis_poll.h include/cuisbind.h include/fpoll_abi.h lib/aes/transport.h lib/aes/native_bindings.h include/cuis.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
$(LIBAES_OBJDIR)/windows.o: lib/aes/windows.c lib/aes/transport.h lib/aes/native_bindings.h include/cuis.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
$(LIBAES_OBJDIR)/events.o $(LIBAES_OBJDIR)/windows.o: include/cuis_poll.h lib/aes/native_bindings.h lib/aes/app_context.h
$(LIBAES_OBJDIR)/transport.o: $(LIBAES_TRANSPORT-y) lib/aes/transport.h include/cuis.h include/cuisbind.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
$(LIBAES_OBJDIR)/rectfunc.o: util/rectfunc.c include/rectfunc.h include/grect.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
$(LIBAES_OBJDIR)/objtree.o: aes/shared/gemobjtree.c aes/shared/gemobjtree.h include/obdefs.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/objects.o: lib/aes/objects.c aes/shared/gemobjbounds.h aes/shared/gemobjtree.h lib/aes/native_bindings.h include/obdefs.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
LIBAES_CXX ?= $(patsubst %gcc,%g++,$(LDSO_CC))
ifeq ($(LIBAES_CXX),cc)
LIBAES_CXX := c++
endif
$(LIBAES_OBJDIR)/fnts_classic.o: lib/aes/fnts_classic.cpp $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LIBAES_CXX) $(filter-out -std=%,$(LIBAES_CFLAGS)) -std=gnu++17 \
	    -fno-exceptions -fno-rtti -fno-threadsafe-statics -c $< -o $@
$(LIBAES_OBJDIR)/fslx_classic.o: lib/aes/fslx_classic.cpp include/aesopcodes.h include/libaes_classic.h include/libaes.h include/obdefs.h lib/aes/fslx.h lib/aes/classic_gem.hpp $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LIBAES_CXX) $(filter-out -std=%,$(LIBAES_CFLAGS)) -std=gnu++17 \
	    -fno-exceptions -fno-rtti -fno-threadsafe-statics -c $< -o $@
$(LIBAES_OBJDIR)/object_tree.o: lib/aes/object_tree.cpp lib/aes/classic_gem.hpp aes/shared/gemobjbounds.h include/libaes_classic.h include/libaes.h include/obdefs.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LIBAES_CXX) $(filter-out -std=%,$(LIBAES_CFLAGS)) -std=gnu++17 \
	    -fno-exceptions -fno-rtti -fno-threadsafe-statics -c $< -o $@
$(LIBAES_OBJDIR)/gemlayout.o: aes/shared/gemlayout.c aes/shared/gemlayout.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/layout.o: lib/aes/layout.c include/libvdi_display.h lib/aes/layout.h aes/shared/gemlayout.h include/libaes.h include/aesglobal.h lib/aes/application.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemformkey.o: aes/shared/gemformkey.c aes/shared/gemformkey.h lib/aes/formkey_bindings.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_FORMKEY_BINDINGS='"formkey_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/formkeys.o: lib/aes/formkeys.c lib/aes/layout.h lib/aes/application.h aes/shared/gemformkey.h include/libaes.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
LIBAES_FORM_OBJECTS = $(LIBAES_OBJDIR)/gemformbutton.o $(LIBAES_OBJDIR)/gemwatch.o
$(LIBAES_FORM_OBJECTS): $(LIBAES_OBJDIR)/%.o: aes/shared/%.c aes/shared/gemwatch.h lib/aes/form_bindings.h lib/aes/form_context.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_FORM_BINDINGS='"form_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/formbutton.o: lib/aes/formbutton.c aes/shared/gemobjbounds.h aes/gemobjop.h lib/aes/render_context.h lib/aes/style.h lib/aes/form_context.h lib/aes/layout.h lib/aes/application.h include/libaes.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemedit.o: aes/shared/gemedit.c lib/aes/edit_bindings.h lib/aes/render_context.h lib/aes/style.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_EDIT_BINDINGS='"edit_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemformdo.o: aes/shared/gemformdo.c lib/aes/modal_bindings.h lib/aes/modal_context.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_MODAL_BINDINGS='"modal_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/forms.o: lib/aes/forms.c lib/aes/modal_context.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemformanim.o: aes/shared/gemformanim.c lib/aes/anim_bindings.h lib/aes/render_context.h lib/aes/style.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_ANIM_BINDINGS='"anim_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemalert.o: aes/shared/gemalert.c lib/aes/alert_bindings.h lib/aes/alert_context.h include/aesglobal.h $(AUTOCONF_H) aes/shared/gem_rsc.h
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_ALERT_BINDINGS='"alert_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemformerror.o: aes/shared/gemformerror.c lib/aes/error_bindings.h lib/aes/alert_context.h include/aesglobal.h $(AUTOCONF_H) aes/shared/gem_rsc.h
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_ERROR_BINDINGS='"error_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/alerts.o: lib/aes/alerts.c lib/aes/alert_context.h include/aesglobal.h $(AUTOCONF_H) aes/shared/gem_rsc.h
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
# Build just the original generated alert icons/strings, from the same source
# as the native resource objects. Never include a C implementation as text.
$(LIBAES_OBJDIR)/form_resources.o: aes/shared/gem_rsc.c aes/shared/gem_rsc.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -DAES_RESOURCE_FSEL -DAES_RESOURCE_STRINGS_LOCAL -ffunction-sections -fdata-sections -c $< -o $@
LIBAES_RESOURCE_OBJECTS = $(LIBAES_OBJDIR)/resource_reloc.o $(LIBAES_OBJDIR)/resource_loader.o $(LIBAES_OBJDIR)/gemrsaddr.o $(LIBAES_OBJDIR)/resources.o
$(LIBAES_OBJDIR)/resource_loader.o: aes/shared/rsload_portable.c lib/aes/resource_bindings.h lib/aes/resource_context.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_RSC_BINDINGS='"resource_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemrsaddr.o: aes/shared/gemrsaddr.c lib/aes/resource_bindings.h lib/aes/resource_context.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_RSC_BINDINGS='"resource_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/resource_reloc.o: aes/shared/gemrcfix.cpp lib/aes/classic_gem.hpp aes/shared/gemrcfix.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LIBAES_CXX) $(filter-out -std=%,$(LIBAES_CFLAGS)) -std=gnu++17 \
	    -fno-exceptions -fno-rtti -fno-threadsafe-statics -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/resources.o: lib/aes/resources.c lib/ldso/launch.h aes/shared/gemrcfix.h lib/aes/resource_context.h lib/aes/application.h lib/aes/layout.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/ldso/client -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemframe.o: aes/shared/gemframe.c aes/shared/gemframe.h aes/shared/gemframeids.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -DAES_FRAME_TEMPLATE -c $< -o $@
$(LIBAES_OBJDIR)/gemslidegeom.o: aes/shared/gemslidegeom.c aes/shared/gemslidegeom.h aes/shared/gemframe.h aes/shared/gemframeids.h include/obdefs.h include/aesdefs.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/gemsizegeom.o: aes/shared/gemsizegeom.c aes/shared/gemsizegeom.h aes/shared/gemframegeom.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/gemmovegeom.o: aes/shared/gemmovegeom.c aes/shared/gemmovegeom.h aes/shared/gemframegeom.h include/obdefs.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/frames.o: lib/aes/frames.c lib/aes/frame_colours.h aes/shared/gemframegeom.h aes/shared/gemobjbounds.h lib/aes/frames.h lib/aes/layout.h aes/shared/gemframe.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/gemframegeom.o: aes/shared/gemframegeom.c aes/shared/gemframegeom.h aes/shared/gemframeids.h aes/shared/gemobjbounds.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/string_helpers.o: util/string_helpers.c $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -fvisibility=hidden -c $< -o $@

$(LIBAES_OBJDIR)/directory_alias.o: lib/aes/directory_alias.c lib/aes/directory_alias.h
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_ABI) $(LDSO_CLIENT_CFLAGS) -c $< -o $@

$(LIBAES_OBJDIR)/aespb.o: lib/aes/aespb.c lib/aes/fslx.h aes/gemsuper.h aes/gemobjop.h aes/shared/gemformkey.h lib/aes/object_helpers.h lib/aes/resource_context.h $(LIBAES_CONTEXT_HEADERS) $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -c $< -o $@

LIBAES_OBJECTS = $(LIBAES_OBJDIR)/fnts.o $(LIBAES_OBJDIR)/fnts_classic.o $(LIBAES_OBJDIR)/fslx_encoding.o $(LIBAES_OBJDIR)/fslx.o $(LIBAES_OBJDIR)/fslx_classic.o $(LIBAES_OBJDIR)/object_tree.o $(LIBAES_OBJDIR)/aespb.o $(LIBAES_OBJDIR)/vdi_binding.o $(LIBAES_OBJDIR)/string_helpers.o \
    $(LIBAES_OBJDIR)/directory_alias.o $(LIBAES_OBJDIR)/formatter.o $(LIBAES_OBJDIR)/startup.o \
    $(LIBAES_OBJDIR)/lifecycle.o $(LIBAES_OBJDIR)/shell_arguments.o $(LIBAES_OBJDIR)/children.o \
    $(LIBAES_OBJDIR)/shell_metadata.o $(LIBAES_OBJDIR)/shell_buffer.o $(LIBAES_OBJDIR)/shell.o \
    $(LIBAES_OBJDIR)/gemshquery.o $(LIBAES_OBJDIR)/fsel.o $(LIBAES_OBJDIR)/gemfslib.o \
    $(LIBAES_OBJDIR)/selector_optimize.o $(LIBAES_OBJDIR)/selector_miscutil.o $(LIBAES_OBJDIR)/desktop.o \
    $(LIBAES_OBJDIR)/animations.o $(LIBAES_OBJDIR)/tracking.o $(LIBAES_OBJDIR)/gemgrtrack.o $(LIBAES_OBJDIR)/graphics.o \
    $(LIBAES_OBJDIR)/mforms.o $(LIBAES_OBJDIR)/gemslidegeom.o $(LIBAES_OBJDIR)/gemsizegeom.o \
    $(LIBAES_OBJDIR)/gemmovegeom.o $(LIBAES_OBJDIR)/frames.o $(LIBAES_OBJDIR)/gemframe.o $(LIBAES_OBJDIR)/gemframegeom.o \
    $(LIBAES_OBJDIR)/menubar.o $(LIBAES_OBJDIR)/gemmenubar.o $(LIBAES_OBJDIR)/popup.o $(LIBAES_OBJDIR)/gemmenupopup.o \
    $(LIBAES_OBJDIR)/menus.o $(LIBAES_OBJDIR)/gemmenuchange.o $(LIBAES_RESOURCE_OBJECTS) \
    $(LIBAES_OBJDIR)/form_resources.o $(LIBAES_OBJDIR)/alerts.o $(LIBAES_OBJDIR)/gemalert.o \
    $(LIBAES_OBJDIR)/gemformerror.o $(LIBAES_OBJDIR)/gemformanim.o $(LIBAES_OBJDIR)/gemformdo.o $(LIBAES_OBJDIR)/forms.o \
    $(LIBAES_OBJDIR)/gemedit.o $(LIBAES_FORM_OBJECTS) $(LIBAES_OBJDIR)/formbutton.o $(LIBAES_OBJDIR)/formkeys.o \
    $(LIBAES_OBJDIR)/gemformkey.o $(LIBAES_OBJDIR)/gemlayout.o $(LIBAES_OBJDIR)/layout.o $(LIBAES_RENDER_OBJECTS) \
    $(LIBAES_OBJDIR)/gemobjwalk.o $(LIBAES_OBJDIR)/draw_string.o $(LIBAES_OS_OBJECTS) $(LIBAES_OBJDIR)/draw.o \
    $(LIBAES_OBJDIR)/gemwindows.o $(LIBAES_OBJDIR)/window_settings.o $(LIBAES_OBJDIR)/events.o \
    $(LIBAES_OBJDIR)/application.o $(LIBAES_OBJDIR)/windows.o $(LIBAES_OBJDIR)/session.o $(LIBAES_OBJDIR)/transport.o \
    $(LIBAES_OBJDIR)/rectfunc.o $(LIBAES_OBJDIR)/objtree.o $(LIBAES_OBJDIR)/objects.o

$(LIBAES_OBJECTS): lib/aes/build.mk
-include $(LIBAES_OBJECTS:.o=.d)

$(LIBAES_OBJDIR)/$(LIBAES_NAME): $(LIBAES_VDI) $(LIBAES_OBJECTS) $(LIBAES_LIBC) lib/aes/exports.map
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LIBAES_CFLAGS) -nostdlib -shared 	  -Wl,--gc-sections,--no-undefined,--hash-style=sysv,-z,now,-z,noexecstack,-soname,$(LIBAES_NAME) $(LIBAES_RELRO-y) 	  -Wl,--version-script,lib/aes/exports.map -o $@ $(filter %.o,$^) $(LIBAES_VDI) $(LIBAES_LINK) 	  -Wl,-rpath-link,obj/libvdi -lgcc
ifeq ($(LIBAES_FAST),)
$(PTLIBC_GUEST_DIR)/LIBAES.SO: $(LIBAES_OBJDIR)/libaes.so
	@mkdir -p $(@D)
	cp $< $@
LIBAES_RUNTIME_FILES = $(PTLIBC_GUEST_DIR)/LIBAES.SO
ifeq ($(ARCH_M68K),y)
obj/libaes/fastcall/libaesf.so: FORCE $(AUTOCONF_H) $(PTLIBC_FAST_SHARED) obj/libvdi/libvdif.so
	+$(MAKE) LIBAES_FAST=y $@
$(PTLIBC_GUEST_DIR)/LIBAESF.SO: obj/libaes/fastcall/libaesf.so
	@mkdir -p $(@D)
	cp $< $@
LIBAES_RUNTIME_FILES += $(PTLIBC_GUEST_DIR)/LIBAESF.SO
endif
LDSO_RUNTIME_FILES += $(LIBAES_RUNTIME_FILES)
$(LDSO_RUNTIME_DIR): $(LIBAES_RUNTIME_FILES)
all: $(LIBAES_RUNTIME_FILES)
endif

$(LIBAES_OBJDIR)/CUIS.TOS: $(PTLIBC_CRT) tests/cuis/program.c tests/cuis/objects.c tests/x32_probe/exec.h \
                     $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so tests/cuis/native_probe.h tests/cuis/message_probe.h include/libaes.h include/aesglobal.h include/cuis.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.S %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/CUIS.TOS
endif

$(LIBAES_OBJDIR)/CUISCHED.TOS: $(PTLIBC_CRT) tests/cuis/scheduled.c tests/x32_probe/exec.h \
                         $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so tests/cuis/native_probe.h tests/cuis/message_probe.h include/libaes.h include/aesglobal.h include/cuis.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.S %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/CUISCHED.TOS
endif

$(LIBAES_OBJDIR)/ASYNC.TOS: $(PTLIBC_CRT) tests/cuis/async.c $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so tests/cuis/native_probe.h tests/cuis/message_probe.h include/libaes.h include/aesglobal.h include/job_control.h tests/x32_probe/exec.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/ASYNC.TOS
endif

$(LIBAES_OBJDIR)/GEM.TOS: GEM_TEST_FLAGS = $(LDSO_APP_LDFLAGS)
$(LIBAES_OBJDIR)/GEM.TOS: $(PTLIBC_CRT) tests/cuis/gem_explicit.c tests/cuis/gem_explicit.h $(LIBAES_OBJDIR)/EXPLICIT.PRG tests/cuis/gem_lifecycle.c tests/cuis/gem_lifecycle_native.c tests/cuis/gem_lifecycle.h $(LIBAES_OBJDIR)/GEMLIFE.PRG tests/cuis/gem_argv.c tests/cuis/gem_argv.h tests/cuis/gem.c tests/cuis/gem_chain.c tests/cuis/gem_chain.h $(LIBAES_OBJDIR)/CHAIN.PRG $(LIBAES_OBJDIR)/FIXED.PRG tests/cuis/gem_exit.c tests/cuis/gem_exit.h tests/cuis/gem_launch.c tests/cuis/gem_launch.h tests/cuis/gem_metadata.c tests/cuis/gem_metadata.h tests/cuis/gem_buffer.c tests/cuis/gem_buffer.h tests/cuis/gem_shell.c tests/cuis/gem_shell.h $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h tests/x32_probe/exec.h
	$(CC) $(GEM_TEST_FLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEM.TOS
endif

$(LIBAES_OBJDIR)/GEM.TOS: lib/aes/app_context.h include/cuis_poll.h include/fpoll_abi.h include/process_exec.h include/wait_admission_test.h $(AUTOCONF_H)

$(LIBAES_OBJDIR)/DESKGEM.PRG: $(PTLIBC_CRT) tests/x32_desktop/cuis_client.c tests/x32_desktop/window_paint.h $(AUTOCONF_H) $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter-out $(LIBAES_BINDINGS),$(filter %.c %.o %.a,$^)) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)

$(LIBAES_OBJDIR)/DESKCON.TOS: $(PTLIBC_CRT) tests/x32_desktop/console.c $(PTLIBC_SHARED_DIR)/libc.so
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) \
	  -o $@ $(filter %.c %.o,$^) $(PTLIBC_LINK)

$(LIBAES_OBJDIR)/AUTORUN.TOS: $(PTLIBC_CRT) tests/x32_desktop/autorun.c $(PTLIBC_SHARED_DIR)/libc.so
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) \
	  -o $@ $(filter %.c %.o,$^) $(PTLIBC_LINK)

$(LIBAES_OBJDIR)/LAUNCH.TOS: $(PTLIBC_CRT) tests/x32_desktop/launch_context.c $(PTLIBC_SHARED_DIR)/libc.so
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) \
	  -o $@ $(filter %.c %.o,$^) $(PTLIBC_LINK)

$(LIBAES_OBJDIR)/GEMMSG.TOS: $(PTLIBC_CRT) tests/cuis/gem_messages.c $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h tests/x32_probe/exec.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEMMSG.TOS
endif

$(LIBAES_OBJDIR)/GEMEVNT.TOS: $(PTLIBC_CRT) tests/cuis/gem_events.c $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h tests/x32_probe/exec.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEMEVNT.TOS
endif

$(LIBAES_OBJDIR)/GEMWIN.TOS: $(PTLIBC_CRT) tests/cuis/control_message.h tests/cuis/gem_windows.c tests/cuis/window_api.c $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h tests/x32_probe/exec.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter-out tests/cuis/window_api.c,$(filter %.c %.o,$^)) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEMWIN.TOS
endif

$(LIBAES_OBJDIR)/GEMUPD.TOS: $(PTLIBC_CRT) tests/cuis/control_message.h tests/cuis/gem_update.c $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h tests/x32_probe/exec.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEMUPD.TOS
endif

$(LIBAES_OBJDIR)/GEMFOC.TOS: $(PTLIBC_CRT) tests/cuis/gem_focus.c $(LIBAES_OBJDIR)/gem_draw_probe.o $(LIBAES_OBJDIR)/gem_probe_native.o obj/libvdi/libvdi.so $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h tests/x32_probe/exec.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes -Lobj/libvdi -lvdi $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEMFOC.TOS
endif

$(LIBAES_OBJDIR)/GEMINP.TOS: $(PTLIBC_CRT) tests/cuis/gem_input.c $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEMINP.TOS
endif

$(LIBAES_OBJDIR)/GEMMCTL.TOS: $(PTLIBC_CRT) tests/cuis/control_message.h tests/cuis/gem_mouse.c $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h tests/x32_probe/exec.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEMMCTL.TOS
endif

$(LIBAES_OBJDIR)/gem_draw_probe.o: tests/cuis/gem_draw_probe.c tests/cuis/gem_draw_probe.h tests/cuis/native_probe.h tests/cuis/message_probe.h include/libaes.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
$(LIBAES_OBJDIR)/gem_probe_native.o: tests/cuis/gem_probe_native.c include/libvdi_driver.h lib/gemlib/mt_gem.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_CLIENT_CFLAGS) -Iinclude -Ilib/gemlib -Ilib/vdi/include -c $< -o $@
$(LIBAES_OBJDIR)/GEMDRAW.TOS: $(PTLIBC_CRT) tests/cuis/gem_selector.c tests/cuis/gem_selector.h tests/cuis/box_animations.c tests/cuis/box_animations.h tests/cuis/gem_tracking.c tests/cuis/gem_tracking.h tests/cuis/gem_menubar.c tests/cuis/gem_menubar.h tests/cuis/popup_menu.c tests/cuis/popup_menu.h tests/cuis/menu_items.c tests/cuis/menu_items.h tests/cuis/three_d.c tests/cuis/three_d.h tests/cuis/colour_objects.c tests/cuis/colour_objects.h tests/cuis/gem_resources.c tests/cuis/gem_resources.h tests/cuis/gem_forms.c tests/cuis/gem_forms.h tests/cuis/gem_draw.c tests/cuis/gem_buttons.c tests/cuis/gem_buttons.h tests/cuis/form_keys.c tests/cuis/form_keys.h tests/cuis/gem_layout.c tests/cuis/gem_layout.h tests/cuis/mono_objects.c tests/cuis/mono_objects.h tests/cuis/gem_draw_probe.h $(LIBAES_OBJDIR)/gem_draw_probe.o $(LIBAES_OBJDIR)/gem_probe_native.o obj/libvdi/libvdi.so $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h tests/x32_probe/exec.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes -Lobj/libvdi -lvdi $(PTLIBC_LINK)
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEMDRAW.TOS
endif

$(LIBAES_OBJDIR)/GEMTEST.RSC: tools/make-cuis-resource.py
	@mkdir -p $(@D)
	python3 $< $@
ifeq ($(CONF_WITH_X86_64_MEMTEST),y)
all: $(LIBAES_OBJDIR)/GEMTEST.RSC
endif

$(LIBAES_OBJDIR)/menus.o: lib/aes/menus.c lib/aes/menu_bindings.h lib/aes/application.h include/libaes.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
$(LIBAES_OBJDIR)/gemmenuchange.o: aes/shared/gemmenuchange.c lib/aes/menu_bindings.h include/libaes.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -DAES_MENU_BINDINGS='"menu_bindings.h"' -c $< -o $@

$(LIBAES_OBJDIR)/popup.o: lib/aes/popup.c include/gemmenu.h include/libaes.h include/aesglobal.h aes/shared/gemmenupopup.h aes/shared/gemobjbounds.h lib/aes/resource_context.h lib/aes/application.h lib/aes/layout.h lib/aes/transport.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/gemmenupopup.o: aes/shared/gemmenupopup.c aes/shared/gemmenupopup.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -c $< -o $@

$(LIBAES_OBJDIR)/menubar.o: lib/aes/menubar.c lib/aes/menubar.h lib/aes/application.h lib/aes/transport.h lib/aes/layout.h lib/aes/resource_context.h aes/shared/gemobjtree.h aes/shared/gemobjbounds.h aes/shared/gemmenubar.h aes/shared/gemdesk.h include/libaes.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/gemmenubar.o: aes/shared/gemmenubar.c aes/shared/gemmenubar.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes/shared -c $< -o $@

$(LIBAES_OBJDIR)/mforms.c $(LIBAES_OBJDIR)/mforms.h &: mrd aes/mform.rsc aes/mform.def
	@mkdir -p $(@D)
	./mrd -pmform aes/mform $(LIBAES_OBJDIR)/mforms
$(LIBAES_OBJDIR)/mforms.o: $(LIBAES_OBJDIR)/mforms.c $(LIBAES_OBJDIR)/mforms.h include/libaes.h include/aesglobal.h include/mform.h $(AUTOCONF_H)
	$(LDSO_CC) $(LIBAES_CFLAGS) -I$(LIBAES_OBJDIR) -include gem.h -c $< -o $@
$(LIBAES_OBJDIR)/graphics.o: lib/aes/graphics.c lib/aes/graphics.h lib/aes/layout.h lib/aes/application.h lib/aes/transport.h include/libaes.h include/aesglobal.h include/mform.h include/cuis.h $(LIBAES_OBJDIR)/mforms.h $(AUTOCONF_H)
	$(LDSO_CC) $(LIBAES_CFLAGS) -I$(LIBAES_OBJDIR) -c $< -o $@

$(LIBAES_OBJDIR)/tracking.o: lib/aes/tracking.c lib/aes/tracking.h include/libaes.h include/aesglobal.h aes/shared/gemobjbounds.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/gemgrtrack.o: aes/shared/gemgrtrack.c lib/aes/track_bindings.h lib/aes/tracking.h lib/aes/render_bindings.h lib/aes/render_context.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_GRTRACK_BINDINGS='"track_bindings.h"' -c $< -o $@
$(LIBAES_OBJDIR)/draw.o: lib/aes/tracking.h

$(LIBAES_OBJDIR)/animations.o: lib/aes/animations.c lib/aes/animation.h lib/aes/application.h lib/aes/transport.h include/libaes.h include/aesglobal.h include/cuis.h include/gemerror.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@
$(LIBAES_OBJDIR)/draw.o $(LIBAES_OBJDIR)/forms.o $(LIBAES_OBJDIR)/gemformanim.o: lib/aes/animation.h
$(LIBAES_OBJDIR)/gemformanim.o: lib/aes/render_bindings.h

$(LIBAES_OBJDIR)/desktop.o: lib/aes/desktop.c lib/aes/desktop.h lib/aes/application.h lib/aes/transport.h lib/aes/resource_context.h lib/aes/layout.h include/libaes.h include/aesglobal.h include/cuis.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@

$(LIBAES_OBJDIR)/fslx_encoding.o: fs/vfs_encoding.c include/vfs_encoding.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/fnts.o: lib/aes/fnts.c aes/shared/gem_rsc.h $(LIBAES_CALL_HEADERS) $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -std=gnu99 -DAES_RESOURCE_FSEL -Iaes -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/fslx.o: lib/aes/fslx.c include/libaes.h lib/aes/fsel_context.h lib/aes/transport.h aes/shared/gem_rsc.h include/aesglobal.h lib/aes/fslx.h lib/aes/runtime_state.h lib/pt-libc/include/mint/dreadents.h fs/xfs_time.h include/vfs_path.h include/vfs_encoding.h $(LIBAES_CALL_HEADERS) $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -DAES_RESOURCE_FSEL -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/fsel.o: lib/aes/fsel.c lib/aes/fslx.h lib/aes/fsel_context.h lib/aes/transport.h aes/shared/gem_rsc.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -DAES_RESOURCE_FSEL -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemfslib.o: aes/shared/gemfslib.c lib/aes/fsel_bindings.h lib/aes/fsel_context.h aes/shared/gem_rsc.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) $(LIBAES_ARCH_HEADERS-y) -DAES_RESOURCE_FSEL -Ilib/aes -Iaes -Iaes/shared -DAES_FSEL_BINDINGS='"fsel_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/selector_optimize.o: util/optimize.c include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/selector_miscutil.o: util/miscutil.c include/i18nconf.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -ffunction-sections -fdata-sections -c $< -o $@

$(LIBAES_OBJDIR)/shell.o: lib/aes/shell.c lib/aes/lifecycle.h lib/ldso/launch.h lib/aes/shell_context.h lib/aes/resource_context.h lib/aes/transport.h lib/aes/application.h tests/elf_client.h include/libaes.h include/aesglobal.h include/bdosdefs.h include/userptr.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/ldso/client -Iaes -Iaes/shared -ffunction-sections -fdata-sections -c $< -o $@
$(LIBAES_OBJDIR)/gemshquery.o: aes/shared/gemshquery.c aes/shared/gemshquery.h lib/aes/shell_bindings.h lib/aes/directory_alias.h lib/aes/shell_context.h lib/aes/resource_context.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/aes -Iaes -Iaes/shared -DAES_SHELL_BINDINGS='"shell_bindings.h"' -ffunction-sections -fdata-sections -c $< -o $@

$(LIBAES_OBJDIR)/shell_buffer.o: lib/aes/shell_buffer.c lib/aes/application.h lib/aes/runtime_state.h lib/aes/transport.h include/directory.h lib/aes/resource_context.h include/cuis.h include/libaes.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -c $< -o $@

$(LIBAES_OBJDIR)/shell_metadata.o: lib/aes/shell_metadata.c lib/aes/application.h lib/aes/runtime_state.h lib/aes/transport.h include/directory.h include/cuis.h include/libaes.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@

$(LIBAES_OBJDIR)/children.o: lib/aes/children.c lib/aes/application.h lib/aes/transport.h include/cuis.h include/cuis_process_receipt.h include/libaes.h include/aesglobal.h include/pexecve.h include/process_completion.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@

$(LIBAES_OBJDIR)/FIXED.PRG: tests/cuis/fixed_child.c
	@mkdir -p $(@D)
	$(X32_CC) $(X32_CFLAGS) $(X32_LDFLAGS_NOQ) -Os -fno-stack-protector -Wl,-e,_start -o $@ $<

$(LIBAES_OBJDIR)/CHAIN.PRG: $(PTLIBC_CRT) tests/cuis/chain_client.c tests/cuis/gem_chain.c tests/cuis/gem_chain.h $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h tests/x32_probe/exec.h
	@mkdir -p $(@D)
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)

$(LIBAES_OBJDIR)/shell_arguments.o: lib/aes/shell_arguments.c lib/aes/shell_arguments.h lib/aes/shell_context.h lib/aes/resource_context.h include/aesglobal.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Iaes -Iaes/shared -c $< -o $@
$(LIBAES_OBJDIR)/shell.o: lib/aes/shell_arguments.h

$(LIBAES_OBJDIR)/DESKACC.ACC: $(PTLIBC_CRT) tests/x32_desktop/accessory.c tests/x32_desktop/window_paint.h $(AUTOCONF_H) $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter-out $(LIBAES_BINDINGS),$(filter %.c %.o %.a,$^)) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)

$(LIBAES_OBJDIR)/lifecycle.o: lib/aes/lifecycle.c lib/aes/lifecycle.h lib/aes/application.h lib/aes/transport.h include/libaes.h include/aesglobal.h include/cuis.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -c $< -o $@

$(LIBAES_OBJDIR)/GEMLIFE.PRG: $(PTLIBC_CRT) tests/cuis/gem_lifecycle_child.c tests/cuis/gem_lifecycle_native.c tests/cuis/gem_lifecycle.h $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h include/cuis.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)

$(LIBAES_OBJDIR)/EXPLICIT.PRG: $(PTLIBC_CRT) tests/cuis/gem_explicit_child.c $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(PTLIBC_SHARED_DIR)/libc.so include/libaes.h include/aesglobal.h
	$(CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o,$^) $(LIBAES_BINDINGS) -Lobj/libaes -laes $(PTLIBC_LINK)

.PHONY: libaes-elf-check
libaes-elf-check: $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(LIBAES_OBJDIR)/GEM.TOS
	python3 tools/check-libaes-elf.py $(LIBAES_OBJDIR)/libaes.so $(LIBAES_BINDINGS) $(LIBAES_OBJDIR)/GEM.TOS

$(LIBAES_OBJDIR)/startup.o: lib/aes/startup.c lib/aes/resource_context.h lib/ldso/launch.h lib/pt-libc/include/sys/auxv.h lib/aes/transport.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -Ilib/ldso/client -Iaes -Iaes/shared -c $< -o $@

$(LIBAES_OBJDIR)/formatter.o: util/doprintf.c include/doprintf.h $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LIBAES_CFLAGS) -ffunction-sections -fdata-sections -c $< -o $@

# Conditional helper signatures and private call records must rebuild together.
LIBAES_CALL_HEADERS = include/aescontext.h include/doprintf.h $(wildcard lib/aes/*_context.h) lib/aes/tracking.h lib/aes/animation.h
$(LIBAES_OBJDIR)/alerts.o $(LIBAES_OBJDIR)/animations.o $(LIBAES_OBJDIR)/application.o $(LIBAES_OBJDIR)/children.o $(LIBAES_OBJDIR)/desktop.o $(LIBAES_OBJDIR)/draw.o $(LIBAES_OBJDIR)/draw_memory.o $(LIBAES_OBJDIR)/draw_string.o $(LIBAES_OBJDIR)/events.o $(LIBAES_OBJDIR)/form_resources.o $(LIBAES_OBJDIR)/formatter.o $(LIBAES_OBJDIR)/formbutton.o $(LIBAES_OBJDIR)/formkeys.o $(LIBAES_OBJDIR)/forms.o $(LIBAES_OBJDIR)/frames.o $(LIBAES_OBJDIR)/fsel.o $(LIBAES_OBJDIR)/fslx.o $(LIBAES_OBJDIR)/gemalert.o $(LIBAES_OBJDIR)/gemedit.o $(LIBAES_OBJDIR)/gemformanim.o $(LIBAES_OBJDIR)/gemformdo.o $(LIBAES_OBJDIR)/gemformerror.o $(LIBAES_OBJDIR)/gemformkey.o $(LIBAES_OBJDIR)/gemframe.o $(LIBAES_OBJDIR)/gemframegeom.o $(LIBAES_OBJDIR)/gemfslib.o $(LIBAES_OBJDIR)/gemgrtrack.o $(LIBAES_OBJDIR)/gemlayout.o $(LIBAES_OBJDIR)/gemmenubar.o $(LIBAES_OBJDIR)/gemmenuchange.o $(LIBAES_OBJDIR)/gemmenupopup.o $(LIBAES_OBJDIR)/gemmovegeom.o $(LIBAES_OBJDIR)/gemobjwalk.o $(LIBAES_OBJDIR)/gemshquery.o $(LIBAES_OBJDIR)/gemsizegeom.o $(LIBAES_OBJDIR)/gemslidegeom.o $(LIBAES_OBJDIR)/gemwindows.o $(LIBAES_OBJDIR)/graphics.o $(LIBAES_OBJDIR)/layout.o $(LIBAES_OBJDIR)/lifecycle.o $(LIBAES_OBJDIR)/menubar.o $(LIBAES_OBJDIR)/menus.o $(LIBAES_OBJDIR)/mforms.o $(LIBAES_OBJDIR)/objects.o $(LIBAES_OBJDIR)/objtree.o $(LIBAES_OBJDIR)/popup.o $(LIBAES_OBJDIR)/rectfunc.o $(LIBAES_OBJDIR)/selector_miscutil.o $(LIBAES_OBJDIR)/selector_optimize.o $(LIBAES_OBJDIR)/session.o $(LIBAES_OBJDIR)/shell.o $(LIBAES_OBJDIR)/shell_arguments.o $(LIBAES_OBJDIR)/shell_buffer.o $(LIBAES_OBJDIR)/shell_metadata.o $(LIBAES_OBJDIR)/startup.o $(LIBAES_OBJDIR)/tracking.o $(LIBAES_OBJDIR)/transport.o $(LIBAES_OBJDIR)/windows.o $(LIBAES_RENDER_OBJECTS) $(LIBAES_FORM_OBJECTS) $(LIBAES_RESOURCE_OBJECTS): $(LIBAES_CALL_HEADERS)
