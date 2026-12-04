#
# util/build.mk - objects making up the shared utility routines
#

obj-y += doprintf.o intmath.o langs.o memmove.o string.o nls.o \
	 setjmp.o cookie.o miscutil.o
obj-$(ARCH_M68K) += miscasm.o pexec.o
obj-$(ARCH_ARM) += miscasm.o
obj-$(CONF_WITH_NATIVE_ABI) += string_helpers.o

# the shell a kernel without one of its own looks for
ifneq ($(CONF_WITH_CLI)$(CONF_EXTERNAL_DESK),)
obj-y += shells.o
endif

obj-$(CONF_WITH_VIRTIO) += virtio.o

obj-$(ARCH_M68K) += memset.o stringasm.o

# Atari DSP loader GEMDOS bindings.
obj-$(CONF_ATARI_HIGHER_HALF) += gemdos.o

# C library routines that only FreeType needs (CONF_WITH_VDI_SCALABLE_FONTS).
obj-$(CONF_WITH_VDI_SCALABLE_FONTS) += clibext.o
