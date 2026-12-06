# Build FreeType for the native userspace ABI, including its libc I/O layer.
LIBFT_SOURCES = $(addprefix lib/freetype/src/, \
    base/ftinit.c base/ftbase.c base/ftdebug.c base/ftsystem.c \
    base/ftbbox.c base/ftbitmap.c base/ftglyph.c sfnt/sfnt.c \
    truetype/truetype.c cff/cff.c psaux/psaux.c psnames/psnames.c \
    pshinter/pshinter.c raster/raster.c)
LIBFT_INCLUDES = -Ilib/freetype/include -Ilib/vdi/freetype \
    -D'FT_CONFIG_OPTIONS_H=<ptos_ftoption.h>' -D'FT_CONFIG_MODULES_H=<ptos_ftmodule.h>'
LIBFT_HEADERS = lib/vdi/freetype/ptos_ftoption.h lib/vdi/freetype/ptos_ftmodule.h \
    lib/vdi/freetype/ptos_ftstdlib.h \
    $(wildcard lib/freetype/include/freetype/*.h lib/freetype/include/freetype/*/*.h)

obj/libvdi/libft2.so: LIBFT_LIBC = $(PTLIBC_SHARED_DIR)/libc.so
obj/libvdi/libft2.so: $(PTLIBC_SHARED_DIR)/libc.so
ifeq ($(ARCH_M68K),y)
obj/libvdi/libft2f.so: LIBFT_LIBC = $(PTLIBC_FAST_SHARED)
obj/libvdi/libft2f.so: LIBFT_ABI = -mfastcall
obj/libvdi/libft2f.so: $(PTLIBC_FAST_SHARED)
endif

obj/libvdi/libft2.so obj/libvdi/libft2f.so: $(LIBFT_SOURCES) $(LIBFT_HEADERS) lib/vdi/freetype.mk lib/vdi/freetype.map
	@mkdir -p $(@D)
	$(LDSO_CC) $(LDSO_LDFLAGS) $(filter-out -std=gnu90 -Werror,$(LDSO_CFLAGS)) \
	  $(if $(ARCH_ARM),-fno-tree-slp-vectorize) $(LIBFT_ABI) -std=gnu99 \
	  -DFT2_BUILD_LIBRARY $(LIBFT_INCLUDES) -D'FT_CONFIG_STANDARD_LIBRARY_H=<ptos_ftstdlib.h>' \
	  -Ilib/pt-libc/include -nostdlib -shared \
	  -Wl,--no-undefined,--hash-style=sysv,-z,now,-soname,$(@F),--version-script,lib/vdi/freetype.map \
	  -o $@ $(LIBFT_SOURCES) $(LIBFT_LIBC) -Wl,-rpath-link,$(dir $(LIBFT_LIBC)):$(PTLIBC_CMPT_DIR)/mfastcall:$(PTLIBC_CMPT_DIR) -lgcc

$(PTLIBC_GUEST_DIR)/LIBFT2.SO: obj/libvdi/libft2.so
	@mkdir -p $(@D)
	cp $< $@

LIBFT_FILES = $(PTLIBC_GUEST_DIR)/LIBFT2.SO
ifeq ($(ARCH_M68K),y)
$(PTLIBC_GUEST_DIR)/LIBFT2F.SO: obj/libvdi/libft2f.so
	@mkdir -p $(@D)
	cp $< $@
LIBFT_FILES += $(PTLIBC_GUEST_DIR)/LIBFT2F.SO $(PTLIBC_GUEST_DIR)/LIBCF.SO $(PTLIBC_GUEST_DIR)/LIBCMPTF.SO
endif
