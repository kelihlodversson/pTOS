#
# vdi/build.mk - objects making up the VDI
#

# Native m68k dispatches GEM VDI and Line-A in OrthoTOS. Other machines
# still provide the legacy workstation and scanout paths during the cutover.
ifndef ARCH_M68K
obj-y += vdi_entry.o vdi_bezier.o vdi_col.o vdi_control.o vdi_esc.o \
	 vdi_fill.o vdi_gdp.o vdi_input.o vdi_line.o vdi_main.o \
	 vdi_marker.o vdi_misc.o vdi_mouse.o vdi_raster.o vdi_text.o \
	 vdi_textblit.o
obj-$(CONF_WITH_X32_VDI) += vdi_service.o vdi_user_draw.o

# The dispatch machinery (selection + the per-renderer ops tables) only
# exists when more than one renderer is enabled: with exactly one, the
# callers call that renderer's primitives directly (see vdi_misc.c/
# vdi_fill.c/vdi_line.c) and nothing dispatches through these tables.
obj-$(CONF_WITH_VDI_BACKEND_DISPATCH) += vdi_backend.o vdi_backend_planar.o
obj-$(CONF_WITH_VDI_BACKEND_TRUECOLOR) += vdi_backend_truecolor.o
obj-$(CONF_WITH_VDI_BACKEND_TRUECOLOR32) += vdi_backend_truecolor32.o

obj-$(MACHINE_RPI) += raspi_mouse.o

obj-y += vdi_tblit.o
obj-$(CONF_WITH_VDI_SCALABLE_FONTS) += vdi_speedo.o
endif

# Preserve boot-time system font setup independently of workstation support.
obj-$(CONF_WITH_VDI_SCALABLE_FONTS) += vdi_ftsystem.o vdi_gdos.o vdi_sfont.o

# This one must be the last VDI object.
obj-y += endvdi.o
