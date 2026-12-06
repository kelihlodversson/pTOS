#
# bios/build.mk - objects making up the BIOS
#
# This file is included by the top level Makefile.  Objects are named
# without any directory: the actual source file is looked up through vpath
# in bios/machine/$(MACHINE), bios/arch/$(ARCH) and finally bios, so that
# an architecture can override a generic implementation just by providing
# a file of the same name.
#

# The startup code must be the very first object linked into the image.
obj-y += startup.o

# This one is placed in ST-RAM by the linker script.
obj-y += lowstram.o

# The remaining BIOS objects can come in any order.
obj-y += memory.o processor.o intmask.o vectors.o bios.o xbios.o acsi.o biosmem.o \
	 blkdev.o chardev.o clock.o conout.o country.o disk.o \
	 dma.o dmasound.o floppy.o font.o ide.o ikbd.o initinfo.o kprint.o \
	 lineainit.o machine.o mfp.o midi.o mouse.o nvram.o panicasm.o \
	 parport.o screen.o serport.o sound.o videl.o vt52.o xhdi.o delay.o \
	 sd.o memory2.o bootparams.o bootargs.o scsi.o

# Shutdown(): the platform's way to restart or switch off (bdos/xshutdown.c).
obj-$(CONF_WITH_GEMDOS_SHUTDOWN) += shutdown.o

# Sysconf() (bdos/ssystem.c) asks how much physical memory there is.
obj-$(CONF_WITH_SSYSTEM) += physmem.o

# The classic-ABI halves of the default BIOS vector entry points (m68k only).
obj-y += classicvec.o

# What a BIOS or XBIOS call from a user process may pass (bios/biosaccess.c).
obj-$(CONF_WITH_USER_COPY) += biosaccess.o

# ui_mupb's address must be greater than the exec_os contents (see the
# comment in endrom.c), so this must stay last in bios/.
obj-y += endrom.o

# Backend selection and the CUIS compositor both validate scanout modes.
obj-$(CONF_WITH_CDIS_SURFACES) += cdis_console.o
ifeq ($(CONF_WITH_CDIS_SURFACES),y)
obj-$(CONF_WITH_CUIS) += cdis_cursor.o
endif
ifneq ($(filter y,$(CONF_WITH_VDI_BACKEND_DISPATCH) $(CONF_WITH_CUIS) $(CONF_WITH_CDIS_SURFACES)),)
obj-y += screen_mode.o
endif

obj-$(CONF_WITH_SCSI_DRIVER) += scsidriv.o
obj-$(CONF_WITH_DSP) += dsp.o dsp2.o
obj-$(CONF_WITH_VAMPIRE_SPI) += spi_vamp.o

obj-$(ARCH_M68K) += aciavecs.o kprintasm.o natfeat.o natfeats.o \
	 amiga.o amiga2.o aros.o aros2.o delayasm.o \
	 nova.o

obj-$(ARCH_ARM) += vectorsasm.o aciaemu.o tosvars.o cpudetect.o
obj-$(CONF_WITH_PROCESS_ASPACES) += usertrap.o $(if $(ARCH_M68K),m68kusertrap.o userfault.o)

# tosvars.c is arch-neutral C (see its own header comment), needed by
# every non-m68k/ColdFire arch alike -- x86-64 gets its own obj-y line
# here rather than folding into ARCH_ARM's, since it lives outside any
# arch/ subdirectory. aciaemu.o (this arch's own keyboard/mouse vector
# stand-in, bios/arch/x86_64/aciaemu.c) is a genuine per-arch file, same
# as ARM's own, just listed on its own line here for the same reason.
obj-$(ARCH_X86_64) += tosvars.o aciaemu.o

# The memory of the processes of the 32-bit MMU configurations, each in an
# address space of its own (CONF_WITH_PROCESS_ASPACES): the physical page
# allocator, the kernel heap, the process window, the address spaces, the
# layout of a loaded program (bios/aspace.c and the page-table backend of the
# architecture).  x86-64 has its own, in bios/machine/pc-x86_64/.
obj-$(CONF_WITH_USER_ASPACE) += page_reclaim.o
obj-$(CONF_WITH_PROCESS_ASPACES) += pmem32.o kheap.o procmem.o aspace.o progimage.o
obj-$(CONF_WITH_PROCESS_ASPACES) += $(if $(ARCH_ARM),aspace_hw.o) $(if $(MACHINE_VIRT_M68K),aspace_hw.o) $(if $(CONF_M68K_ROM_WINDOW),$(if $(CONF_M68K_ROM_WINDOW_040),aspace_hw.o,aspace_hw030.o))

# The cache maintenance operations below do not exist on the ARM1176 used
# by the first generation Raspberry Pi.
obj-$(CPU_ARMV7) += cache_armv7.o cache_armv7_asm.o

obj-$(MACHINE_RPI) += raspi_board.o raspi_uart.o raspi_int.o raspi_mbox.o \
	 raspi_screen.o raspi_emmc.o
obj-$(TARGET_RPI4) += raspi_gic.o
obj-$(CONF_WITH_HIGHER_HALF) += $(if $(MACHINE_RPI),raspi_mmu_boot.o)
obj-$(CONF_WITH_USB_XHCI) += raspi_vl805.o
obj-$(CONF_WITH_RASPI_VSYNC_IRQ) += raspi_vsync.o

obj-$(MACHINE_VIRT_ARM) += virt_uart.o virt_mmu.o virt_pic.o virt_timer.o
# the same name on virt-m68k, where the kernel is a higher-half one as well
# when it needs the PMMU (bios/machine/virt-m68k/)
obj-$(CONF_WITH_HIGHER_HALF) += $(if $(MACHINE_VIRT_M68K),virt_mmu.o virt_mmu_early.o)

# the Atari ROM that runs in the upper half (bios/arch/m68k/atari_mmu.S)
obj-$(CONF_ATARI_HIGHER_HALF) += $(if $(CONF_ATARI_HIGHER_HALF_68040),atari_mmu040.o,atari_mmu.o) atari_window.o
# and the Amiga one (bios/arch/m68k/amiga_mmu.S)
obj-$(CONF_WITH_MMU_PROBE) += mmuprobe.o
obj-$(CONF_AMIGA_HIGHER_HALF) += $(if $(CONF_AMIGA_HIGHER_HALF_68040),amiga_mmu040.o,amiga_mmu.o) amiga_window.o

obj-$(MACHINE_VIRT_M68K) += goldfish_tty.o goldfish_pic.o goldfish_rtc.o goldfish_rtc_isr.o goldfish_pic_isr.o

obj-$(ARCH_X86_64) += pgtable.o relocate.o gdt.o idt.o isr.o panic.o trap.o trapasm.o pe_reloc.o port_io.o
obj-$(MACHINE_PC_X86_64) += earlycon.o pmem.o gop.o pic.o pit.o ps2.o irq.o irqasm.o \
	 kheap.o procmem.o aspace.o x32image.o smbios.o
obj-$(CONF_WITH_X86_64_MEMTEST) += memtest.o x32probe_image.o

obj-$(CONF_WITH_PCI) += pci_core.o
obj-$(CONF_WITH_PCI_VIRT_ECAM) += virt_pci.o
obj-$(CONF_WITH_PCI_RPI4_BRCMSTB) += raspi_pci.o

obj-$(CONF_WITH_VIRTIO_BLK) += virtio_blk.o

obj-$(CONF_WITH_VIRTIO_GPU) += virtio_gpu.o

obj-$(CONF_WITH_VIRTIO_INPUT) += virtio_input.o virtio_input_keytbl.o

obj-$(CONF_WITH_VIRTIO_9P) += virtio_9p.o

# Fonts.  A multi-language image needs the fonts of every charset, a
# single-country one only those of its own charset.  See country.mk.
obj-y += $(FONTOBJ)
