include lib/vdi/freetype.mk

LIBVDI_HEADERS = include/libvdi_display.h include/vdi_stroke.h include/vdi_charmap.h include/vdi_markers.h include/vdi_font_scale.h include/vdi_curves.h include/vdi_geometry.h include/vdi_patterns.h include/vdi_line_styles.h include/vdi_palette.h include/vdi_bitmap.h lib/vdi/raster.h include/libvdi_surface.h include/fonthdr.h include/vdi_linea.h include/vdi_colmap.h include/mman.h lib/vdi/include/compiler.h lib/vdi/module.h include/dlfcn.h lib/ldso/runtime.h lib/ldso/arch/$(LDSO_ARCH-y)/libdir.h include/libvdi_driver.h include/cdisbind.h include/cdis.h include/gemerror.h lib/gemlib/mt_gem.h
LIBVDI_SOURCES = bios/fnt_st_6x6.c bios/fnt_st_8x8.c bios/fnt_st_8x16.c bios/fnt_off_6x6.c bios/fnt_off_8x8.c lib/vdi/dispatch.c lib/vdi/screen.c lib/vdi/font.c lib/vdi/font_info.c lib/vdi/raster.c lib/vdi/mfdb.c lib/vdi/blit.c lib/vdi/module.c $(LDSO_SYSCALL-y) $(LDSO_TEST_SUPPORT-y)
LIBVDI_HEADERS += include/vdi_text_geometry.h include/threadcalls.h include/cuisbind.h include/cuis.h include/cuis_wait.h include/cuis_poll.h include/fpoll_abi.h include/console_query.h include/user_callback.h lib/vdi/gdos.h
LIBVDI_SOURCES += lib/vdi/context.c lib/vdi/gdos.c lib/vdi/scalable.c lib/vdi/font_stack.c lib/vdi/input.c lib/kbd_input.c
LIBVDI_HEADERS += lib/kbd_input.h include/kbd.h include/aes_key_event.h
ifeq ($(ARCH_M68K),y)
LIBVDI_SOURCES += lib/vdi/linea.c
endif
LIBVDI_FLAGS = $(LDSO_CFLAGS) -fno-builtin -fno-tree-loop-distribute-patterns \
    -Ilib/pt-libc/contrib/linea/include -Ilib/gemlib -Ilib/vdi/include -Ilib/pt-libc/include -Iinclude

obj/libvdi/libvdi.so: LIBVDI_FREETYPE = obj/libvdi/libft2.so
obj/libvdi/libvdi.so: LIBVDI_LIBC = $(PTLIBC_SHARED_DIR)/libc.so
obj/libvdi/libvdi.so: obj/libvdi/libft2.so
obj/libvdi/libvdif.so: LIBVDI_ABI = -mfastcall
obj/libvdi/libvdif.so: LIBVDI_FREETYPE = obj/libvdi/libft2f.so
obj/libvdi/libvdif.so: LIBVDI_LIBC = $(PTLIBC_FAST_SHARED)
obj/libvdi/libvdif.so: obj/libvdi/libft2f.so
obj/libvdi/libvdi.so obj/libvdi/libvdif.so: $(LIBVDI_SOURCES) $(LIBVDI_HEADERS) obj/ldso/ld.so lib/vdi/exports.map $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LIBVDI_FLAGS) $(LIBFT_INCLUDES) $(LIBVDI_ABI) -nostdlib -shared \
	  -Wl,--no-undefined,--hash-style=sysv,-z,now,-soname,$(@F),--version-script,lib/vdi/exports.map \
	  -o $@ $(LIBVDI_SOURCES) obj/ldso/ld.so $(LIBVDI_FREETYPE) $(LIBVDI_LIBC) \
	  -Wl,-rpath-link,$(dir $(LIBVDI_LIBC)):$(PTLIBC_CMPT_DIR)/mfastcall:$(PTLIBC_CMPT_DIR) -lgcc

$(PTLIBC_GUEST_DIR)/LIBVDI.SO: obj/libvdi/libvdi.so
	@mkdir -p $(@D)
	cp $< $@
LIBVDI_FILES = $(PTLIBC_GUEST_DIR)/LIBVDI.SO $(LIBFT_FILES)
ifeq ($(ARCH_M68K),y)
$(PTLIBC_GUEST_DIR)/LIBVDIF.SO: obj/libvdi/libvdif.so
	@mkdir -p $(@D)
	cp $< $@
LIBVDI_FILES += $(PTLIBC_GUEST_DIR)/LIBVDIF.SO
endif
LDSO_RUNTIME_FILES += $(LIBVDI_FILES)
all $(LDSO_RUNTIME_DIR): $(LIBVDI_FILES)

LIBVDI_TEST = obj/libvdi/VDITEST.TOS
LIBVDI_TEST_SOURCES = tests/libvdi/workstation.c tests/libvdi/font_suite_bind.c \
    tests/system_font/system_font.c tests/scalable_fonts/scalable_fonts.c tests/gdos_answer/gdos_answer.c tests/testlib.c \
    bios/fnt_st_8x16.c bios/fnt_off_8x8.c
$(LIBVDI_TEST): $(LIBVDI_TEST_SOURCES) tests/include/vdi_session.h tests/include/vdi_speedo.h obj/libvdi/libvdi.so $(PTLIBC_CRT) $(PTLIBC_SHARED_DIR)/libc.so
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LIBVDI_FLAGS) -Itests -DVDI_TEST_NATIVE -DTEST_WITH_FONT_RESCAN -nostdlib -no-pie $(LDSO_APP_BASE) \
	  -Wl,--hash-style=sysv,-z,now,-e,_start,--dynamic-linker,$(LDSO_INTERP-y),-rpath-link,obj/libvdi \
	  -o $@ $(PTLIBC_CRT) $(filter %.c,$^) -Lobj/libvdi -lvdi obj/ldso/ld.so $(PTLIBC_LINK) -lgcc
obj/cdis.o: TEST_CFLAGS += -DTEST_LIBVDI

ifeq ($(ARCH_M68K)$(CONF_WITH_CDIS_SURFACES),yy)
obj/libvdi/PBENCH.TOS: tools/pBench/pbench.c tools/pBench/gem.c tools/pBench/native.c \
                      tools/pBench/gem.h tools/pBench/native.h tools/pBench/refs.h \
                      obj/libvdi/libvdi.so $(PTLIBC_CRT) $(PTLIBC_SHARED_DIR)/libc.so
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LIBVDI_FLAGS) -DPBENCH_NATIVE_VDI -nostdlib -no-pie $(LDSO_APP_BASE) \
	  -Wl,--hash-style=sysv,-z,now,-e,_start,--dynamic-linker,$(LDSO_INTERP-y),-rpath-link,obj/libvdi \
	  -o $@ $(PTLIBC_CRT) $(filter %.c,$^) obj/libvdi/libvdi.so obj/ldso/ld.so $(PTLIBC_LINK) -lgcc
endif

ifeq ($(CONF_WITH_CUIS)$(CONF_WITH_CDIS_SURFACES),yy)
LIBVDI_NATIVE_SCENES = obj/libvdi/SCENEN.TOS
obj/libvdi/SCENEN.TOS: SCENE_CRT = $(PTLIBC_CRT)
obj/libvdi/SCENEN.TOS: SCENE_LIBS = obj/libvdi/libvdi.so $(PTLIBC_LINK)
obj/libvdi/SCENEN.TOS: tests/cdis/native_scene.c obj/libvdi/libvdi.so $(PTLIBC_CRT) $(PTLIBC_SHARED_DIR)/libc.so
ifeq ($(ARCH_M68K),y)
LIBVDI_NATIVE_SCENES += obj/libvdi/SCENEF.TOS
ifeq ($(CONF_WITH_USER_CALLBACKS),y)
$(LIBVDI_NATIVE_SCENES): tests/cdis/native_vectors_m68k.S
endif
obj/libvdi/SCENEF.TOS: SCENE_ABI = -mfastcall
obj/libvdi/SCENEF.TOS: SCENE_CRT = $(PTLIBC_FAST_CRT)
obj/libvdi/SCENEF.TOS: SCENE_LIBS = obj/libvdi/libvdif.so $(PTLIBC_FAST_SHARED) -Wl,-rpath-link,$(PTLIBC_CMPT_DIR)/mfastcall
obj/libvdi/SCENEF.TOS: tests/cdis/native_scene.c obj/libvdi/libvdif.so $(PTLIBC_FAST_CRT) $(PTLIBC_FAST_SHARED)
endif
$(LIBVDI_NATIVE_SCENES): $(LIBVDI_HEADERS) tests/include/mmapcall.h tests/pclone/trap.h include/pclone.h include/vdi_linea.h tests/cdis/console_lease.h lib/vdi/build.mk
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LIBVDI_FLAGS) $(SCENE_ABI) \
	  $(if $(CONF_WITH_USER_CALLBACKS),-DTEST_WITH_TYPED_CALLBACKS) -nostdlib -no-pie $(LDSO_APP_BASE) \
	  -Wl,--hash-style=sysv,-z,now,-e,_start,--dynamic-linker,$(LDSO_INTERP-y),-rpath-link,obj/libvdi \
	  -o $@ $(SCENE_CRT) $(filter %.c %.S,$^) $(SCENE_LIBS) obj/ldso/ld.so -lgcc
endif

ifeq ($(CONF_WITH_LIBAES)$(CONF_WITH_CDIS_SURFACES),yy)
obj/libvdi/SCENE.TOS: tests/cdis/scene.c tests/cdis/scene_paint.c tests/cdis/aes_redraw.c obj/libvdi/libvdi.so obj/libaes/libaes.so include/libvdi_surface.h tests/cuis/native_probe.h tests/include/mmapcall.h tests/cdis/console_lease.h include/cuis.h include/cdisbind.h include/threadcalls.h $(PTLIBC_CRT) $(PTLIBC_SHARED_DIR)/libc.so
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Iinclude -Iobj \
	  -Iaes -Iaes/shared -Ilib/gemlib -Ilib/vdi/include -o $@ $(PTLIBC_CRT) $(filter %.c,$^) -Lobj/libvdi -lvdi -Lobj/libaes -laes obj/ldso/ld.so $(PTLIBC_LINK)

.PHONY: test-cdis-scene
test-cdis-scene: obj/libvdi/probe.so obj/libvdi/MODTEST.TOS pc-x86_64.efi obj/libvdi/SCENE.TOS $(LDSO_RUNTIME_DIR)
	python3 tools/test-cdis-scene.py
endif

obj/libvdi/vdicaps.so: tests/libvdi/caps.c $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LIBVDI_FLAGS) -nostdlib -shared \
	  -Wl,--hash-style=sysv,-soname,vdicaps.so -o $@ $<

LIBVDI_MODULE_PROBES = obj/libvdi/probe.so
LIBVDI_MODULE_CLIENTS = obj/libvdi/MODTEST.TOS
ifeq ($(ARCH_M68K),y)
LIBVDI_MODULE_PROBES += obj/libvdi/fast/probe.so
LIBVDI_MODULE_CLIENTS += obj/libvdi/MODTEF.TOS
obj/libvdi/fast/probe.so obj/libvdi/MODTEF.TOS: MODULE_ABI = -mfastcall
obj/libvdi/MODTEF.TOS: MODULE_CRT = $(PTLIBC_FAST_CRT)
obj/libvdi/MODTEF.TOS: MODULE_LIBS = obj/libvdi/libvdif.so $(PTLIBC_FAST_SHARED) -Wl,-rpath-link,$(PTLIBC_CMPT_DIR)/mfastcall
obj/libvdi/MODTEF.TOS: obj/libvdi/libvdif.so $(PTLIBC_FAST_CRT) $(PTLIBC_FAST_SHARED)
endif
$(LIBVDI_MODULE_PROBES): tests/libvdi/driver.c obj/libvdi/vdicaps.so $(LIBVDI_HEADERS) $(AUTOCONF_H)
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LIBVDI_FLAGS) $(MODULE_ABI) -nostdlib -shared \
	  -Wl,--no-undefined,--hash-style=sysv,-z,now,-soname,probe.so \
	  -Wl,--section-start,.probe_state=0x0c000000 -o $@ $< obj/libvdi/vdicaps.so

obj/libvdi/MODTEST.TOS: MODULE_CRT = $(PTLIBC_CRT)
obj/libvdi/MODTEST.TOS: MODULE_LIBS = obj/libvdi/libvdi.so $(PTLIBC_LINK)
obj/libvdi/MODTEST.TOS: obj/libvdi/libvdi.so $(PTLIBC_CRT) $(PTLIBC_SHARED_DIR)/libc.so
$(LIBVDI_MODULE_CLIENTS): tests/libvdi/module_client.c
	$(LDSO_CC) $(LDSO_LDFLAGS) $(LIBVDI_FLAGS) $(MODULE_ABI) -nostdlib -no-pie $(LDSO_APP_BASE) \
	  -Wl,--hash-style=sysv,-z,now,-e,_start,--dynamic-linker,$(LDSO_INTERP-y),-rpath-link,obj/libvdi \
	  -o $@ $(MODULE_CRT) tests/libvdi/module_client.c $(MODULE_LIBS) obj/ldso/ld.so -lgcc
