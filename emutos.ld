/*
 * emutos.ld - Custom linker script for EmuTOS ROM
 *
 * Copyright (C) 2016-2024 The EmuTOS development team
 *
 * Authors:
 *  VRI   Vincent Rivière
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* Note: this linker script is preprocessed,
 * to allow #include, #define, #if, etc. */
#include "include/config.h"
#include "include/m68k_lowmem.h"

/* Match the C compiler's spelling of externally visible symbols. */
#define C_SYM1(prefix, name) prefix ## name
#define C_SYM0(prefix, name) C_SYM1(prefix, name)
#define C_SYM(name) C_SYM0(__USER_LABEL_PREFIX__, name)

#if defined(PTOS_LTO_RUN_ALIAS)
/* A top-level assembler .set cannot alias storage in a different LTRANS
 * object. Resolve the frozen TOS run ABI after LTO, without a C pointer-sized
 * alias (which would register overlapping ASan globals). */
C_SYM(run) = C_SYM(boot_cpu);
#endif

#if !defined(MACHINE_RPI) && !defined(MACHINE_VIRT_ARM) && !defined(MACHINE_VIRT_M68K)
/* Create a plain binary file, without any header (not possible on ARM).
 * MACHINE_VIRT_M68K is excluded for a different reason than the ARM
 * machines: it needs a real ELF image for QEMU's -kernel loader (see
 * hw/m68k/virt.c's use of load_elf()), not a flat binary -- unlike every
 * other m68k target, none of which boot via an ELF loader. */
OUTPUT_FORMAT(binary)
#endif

#if defined(MACHINE_VIRT_M68K)
/* m68k-atari-mintelf-ld's default output target for this toolchain is
 * elf32-atariprg (tailored to produce MiNT PRG executables via mintbin),
 * not a generic ELF32; QEMU's -kernel loader (hw/m68k/virt.c) needs a
 * plain ELF image, and elf32-atariprg's relocation handling also rejects
 * some relocations this link produces. Force the generic target instead. */
OUTPUT_FORMAT(elf32-m68k)
#endif

#if defined(MACHINE_VIRT_ARM) || defined(MACHINE_VIRT_M68K)
/* Both -kernel-loading QEMU boards otherwise rely on the linker's
 * last-resort "address of .text" fallback to pick an entry point, which
 * only works because startup.o happens to be first in obj-y (see
 * bios/build.mk). Naming the real entry point removes that silent
 * -failure-mode dependency for the two targets that actually need one. */
ENTRY(C_SYM(os_entry))
#endif

#if !EMUTOS_LIVES_IN_RAM || defined (MACHINE_RPI)
/* The ROM address depends on the target.  MACHINE_RPI needs this even
 * though EMUTOS_LIVES_IN_RAM is set for it: unlike EmuTOS's other
 * RAM-resident targets, its .text is still placed at a fixed address
 * (the ARM kernel load address) rather than following REGION_RAM. */
#if defined(MACHINE_AMIGA) && CONF_AMIGA_HIGHER_HALF
/* the ROM is at 0x00f80000, and runs in the window, 0x80000000 above */
# define ROM_ORIGIN 0x80f80000
#elif defined(MACHINE_AMIGA)
# define ROM_ORIGIN 0x00f80000
#elif defined (MACHINE_RPI) && CONF_WITH_HIGHER_HALF
# define ROM_ORIGIN 0x80008000
#elif defined (MACHINE_RPI)
# define ROM_ORIGIN 0x00008000
#elif defined (TARGET_CART)
# define ROM_ORIGIN 0x00fa0000
#elif defined(TARGET_192)
# define ROM_ORIGIN 0x00fc0000
#elif CONF_ATARI_HIGHER_HALF
/* the ROM is at 0x00e00000, and runs in the window, 0x80000000 above */
# define ROM_ORIGIN 0x80e00000
#else
# define ROM_ORIGIN 0x00e00000
#endif
#endif /* !EMUTOS_LIVES_IN_RAM || MACHINE_RPI */

#if !EMUTOS_LIVES_IN_RAM
/* Always assume there is a lot of ROM space, so the link will always succeed.
 * Then our padding tool will eventually report an overflow, with a better
 * diagnostic message than the linker.
 */
#define ROM_LENGTH 1M /* Maximum size before I/O area */

#endif /* !EMUTOS_LIVES_IN_RAM */

/* Memory regions of a typical Atari computer.
 * Only start addresses matter. Lengths just need to be large enough.
 */
MEMORY
{
#if CONF_M68K_ROM_WINDOW
    /* the TOS low memory, at its fixed addresses (the ROM is in the window as
     * well, and the rest of the RAM) */
    stram : ORIGIN = 0x00000000, LENGTH = 32K
    window : ORIGIN = 0x80000000, LENGTH = 14M
#elif CONF_WITH_HIGHER_HALF && defined(MACHINE_VIRT_M68K)
    /* the TOS low memory, at its fixed addresses: the vectors, the system
     * variables, the BIOS stack and the low ST-RAM variables */
    stram : ORIGIN = 0x00000000, LENGTH = 32K
    /* the rest of the kernel: the RAM, from its first byte, at the
     * window (bios/machine/virt-m68k/virt_mmu.h) */
    window : ORIGIN = 0x80000000, LENGTH = 1024M
#elif CONF_WITH_HIGHER_HALF
    /* the physical-memory window: the RAM, from its first byte, at
     * VIRT_WINDOW_VBASE (include/machine/virt-arm/virt_memmap.h) */
    stram : ORIGIN = 0x80000000, LENGTH = 14M
#else
    stram : ORIGIN = 0x00000000, LENGTH = 14M
#endif
#if !EMUTOS_LIVES_IN_RAM
    rom : ORIGIN = ROM_ORIGIN, LENGTH = ROM_LENGTH
#endif
#if CONF_WITH_STATIC_ALT_RAM
    altram : ORIGIN = STATIC_ALT_RAM_ADDRESS, LENGTH = 1M
#endif
}

/* Region used as read/write memory */
#if CONF_WITH_STATIC_ALT_RAM
REGION_ALIAS("REGION_RAM", altram)
#elif (CONF_WITH_HIGHER_HALF && defined(MACHINE_VIRT_M68K)) || CONF_M68K_ROM_WINDOW
REGION_ALIAS("REGION_RAM", window)
#else
REGION_ALIAS("REGION_RAM", stram)
#endif

/* Regions used by EmuTOS sections */
#if EMUTOS_LIVES_IN_RAM
REGION_ALIAS("REGION_READ_ONLY", REGION_RAM)
#else
REGION_ALIAS("REGION_READ_ONLY", rom)
#endif
REGION_ALIAS("REGION_READ_WRITE", REGION_RAM)

/* On the QEMU ARM 'virt' machine, RAM starts at physical 0x40000000.  The
 * kernel is linked in the physical-memory window (VMA from 0x80000000, the
 * RAM's first byte) and loaded where the RAM is: LMA_AT(section) makes QEMU
 * load that section's bytes at its link address - 0x40000000.  A static MMU
 * table built early in startup.S maps the window onto that physical memory
 * (see virt_mmu.c); the part of the start that runs before the MMU is on is
 * position independent.
 *
 * This is deliberately AT(ADDR(section) - 0x40000000) -- an explicit
 * per-section load address -- rather than a shared "AT>stram_lma"
 * load memory region: several of these sections (.first_stram,
 * .low_stram, .stack, .laststram) hold no actual data, just
 * location-counter reservations, so GNU ld emits them as SHT_NOBITS.
 * A load memory region's address only advances by the sections
 * explicitly assigned to it, but NOBITS sections do not consume any
 * of that region's space, so a shared AT>region silently stops
 * tracking "VMA - 0x40000000" as soon as a NOBITS section intervenes
 * -- every later section collapses back onto the region's origin
 * instead of its correct offset. AT(ADDR(section) - ...) computes
 * each section's own load address directly and is immune to that.
 *
 * This also relies on an implicit fixup in QEMU's -kernel ELF loader:
 * the image's e_entry is a *virtual* address (in the window, which pre-MMU
 * is not RAM on this board), and QEMU rewrites it to the matching
 * physical address whenever a segment has p_vaddr != p_paddr, i.e. by
 * the same offset LMA_AT applies here.  That rewrite only
 * happens when the entry point falls inside an executable (PF_X),
 * non-empty (p_filesz-covered) segment.  If a future layout change ever
 * breaks that condition -- an empty or non-executable first segment, or
 * an entry point outside it -- QEMU silently jumps to the unmapped
 * virtual address instead, with no diagnostic of any kind. */
#if defined (MACHINE_VIRT_ARM)
# define LMA_AT(section) AT(ADDR(section) - 0x40000000)
# define LMA_LOW(section) LMA_AT(section)
#elif defined (MACHINE_RPI) && CONF_WITH_HIGHER_HALF
/* The same on the Raspberry Pi, where the RAM is at physical 0 and the
 * firmware loads the flat image (objcopy -O binary takes the load addresses)
 * at 0x8000: the kernel is linked in the physical-memory window, 0x80000000
 * above, and the start code up to the switch is position independent
 * (startup.S, raspi_mmu_boot.c). */
# define LMA_AT(section) AT(ADDR(section) - 0x80000000)
# define LMA_LOW(section) LMA_AT(section)
#elif (CONF_WITH_HIGHER_HALF && defined(MACHINE_VIRT_M68K)) || CONF_M68K_ROM_WINDOW
/* virt-m68k: the RAM is at physical 0, so the window is 0x80000000 above
 * where the bytes are loaded.  The TOS low memory is at its physical
 * addresses, and has no LMA_AT.  The Atari ROM: the same, for the ROM, which
 * is loaded where it is, 0x00e00000. */
# define LMA_AT(section) AT(ADDR(section) - 0x80000000)
# define LMA_LOW(section)
#else
# define LMA_AT(section)
# define LMA_LOW(section)
#endif

/* A higher-half kernel with no TOS low memory at all (the ARM one) */
#if CONF_WITH_HIGHER_HALF && !defined(MACHINE_VIRT_M68K) && !CONF_M68K_ROM_WINDOW
# define NO_LOW_MEMORY 1
#else
# define NO_LOW_MEMORY 0
#endif

SECTIONS
{
    /* First section in ST-RAM */
    .first_stram : LMA_LOW(.first_stram)
    {
        /* System variables are located at fixed addresses */
#include "tosvars.ld"
#if NO_LOW_MEMORY
        /* ... except in a higher-half kernel, which has none: the region
         * is empty */
         C_SYM(sysvars_start) = .;
         C_SYM(sysvars_end) = .;
#else
         . = 0x800; /* Extend sysvars area upto end of supervisor-only RAM */
         C_SYM(sysvars_end) = .;
#endif
    } >stram

#if CONF_WITH_STATIC_ALT_RAM
    /* First section in static Alt-RAM */
    .first_altram :
    {
        C_SYM(_static_altram_start) = .;
    } >altram
#endif

#if !defined (MACHINE_RPI) && !defined (MACHINE_VIRT_ARM)
    /* This section is the internal BIOS stack.
     * It will *not* be cleared on startup or reset.
     */
    .stack : LMA_LOW(.stack)
    {
        C_SYM(stkbot) = .;
        /* The boot CPU still loads its first managed program on this stack,
         * before entering the permanent scheduler root. Native loader/error
         * contexts (especially under LTO) exceed the legacy 2-KiB budget and
         * otherwise overwrite TOS low memory/vectors. Reuse this stack with
         * the existing root's 16-KiB budget; no new execution owner. */
        . += 16K;
         C_SYM(stktop) = .;
#if (CONF_WITH_HIGHER_HALF && defined(MACHINE_VIRT_M68K)) || CONF_M68K_ROM_WINDOW
    } >stram                    /* in the low memory, like the rest of it */
#else
    } >REGION_READ_WRITE
#endif
#endif
    /* SUBALIGN doesn't just bound the gap between input sections here --
     * per the ld manual it *overrides* each input section's own requested
     * alignment, "whether larger or smaller". SUBALIGN(2) is deliberate
     * for m68k (packs the ROM tightly; m68k tolerates the reduced
     * alignment), but on ARM it silently downgrades any object that needs
     * more than that -- ordinary 4-byte-aligned code and pointers, or a
     * few larger asks like the raspi MMU code's 1KB-aligned coarse page
     * table -- producing undefined-instruction traps (.text) or alignment
     * data aborts (.data/.bss) wherever an object lands short of the
     * alignment it actually needs. Omitting SUBALIGN restores the default
     * behavior of honoring each input section's own alignment, which is
     * what ARM needs; m68k keeps its explicit override.
     */
#if ARCH_ARM
# define MIN_SUBALIGN
#else
# define MIN_SUBALIGN SUBALIGN(2)
#endif

    /* This section is located as low as possible in ST-RAM,
     * but after eventual BIOS stack.
     * Variables requiring very low addresses, while being accessible
     * from user mode, can be put here.
     */
    .low_stram : LMA_LOW(.low_stram) MIN_SUBALIGN
    {
         __low_stram_start = .;
         obj/lowstram.o(.bss COMMON)
         __low_stram_end = .;
#if !NO_LOW_MEMORY
         ASSERT(ABSOLUTE(C_SYM(shifty)) < 0x8000, "error: bad _shifty address");
#endif
        ASSERT((ABSOLUTE(C_SYM(dskbuf)) & 3) == 0, "error: bad _dskbuf alignment");
#if ARCH_M68K
        ASSERT(ABSOLUTE(__low_stram_end) <= M68K_LOW_KERNEL_LIMIT, "kernel low RAM overlaps private mappings");
#elif !NO_LOW_MEMORY
        ASSERT(ABSOLUTE(__low_stram_end) <= 0x8000, "error: .low_stram section extends beyond 32k");
#endif
    } >stram

    /* The TEXT segment contains EmuTOS executable code and read-only data.
     * It is always read-only, so it can safely live in ROM.
     */
#if defined (MACHINE_RPI)
     .text ROM_ORIGIN : LMA_AT(.text) MIN_SUBALIGN
#elif CONF_WITH_HIGHER_HALF && defined(MACHINE_VIRT_M68K)
     /* in the window, right after the low memory: the same physical bytes */
     .text (0x80000000 + ALIGN(__low_stram_end, 4)) : LMA_AT(.text) MIN_SUBALIGN
#else
     .text : LMA_AT(.text) MIN_SUBALIGN
#endif
    {
        CREATE_OBJECT_SYMBOLS
         __text = .;
         C_SYM(_text) = __text;
        *(.text .rodata .rodata.*)
        /* Note: .rodata sections are only present in ELF objects.
         * We mix .text and .rodata to keep critical parts (such as BIOS
         * and fonts) at the beginning of the ROM.
         */
         __etext = .;
         C_SYM(_etext) = __etext;
    } >REGION_READ_ONLY =0x4afc

#if CONF_M68K_ROM_WINDOW
    /* The static MMU tree is needed before RAM initialization. Keep it
     * in ROM, with the alignment required by the 68030 and 68040 tables. */
    .mmutree : LMA_AT(.mmutree) ALIGN(16)
    {
        *(.mmutree)
    } >REGION_READ_ONLY
#endif

#if EMUTOS_LIVES_IN_RAM
    .data : LMA_AT(.data) MIN_SUBALIGN
#elif CONF_M68K_ROM_WINDOW
    .data (ORIGIN(window) + ALIGN(__low_stram_end, 4)) :
        AT(ALIGN(LOADADDR(.mmutree) + SIZEOF(.mmutree), 4)) MIN_SUBALIGN
#else
    .data : AT(ALIGN(LOADADDR(.text) + SIZEOF(.text), 4)) MIN_SUBALIGN
#endif
    {
        __data = .;
        C_SYM(_data) = __data;
        *(.data .data.*)
        __edata = .;
        C_SYM(_edata) = __edata;
    } >REGION_READ_WRITE

#if !EMUTOS_LIVES_IN_RAM
    /* The image uses physical load addresses. meminit reads through the
     * same ROM mapping as .text, which can be in the higher half. */
    __rom_data = ADDR(.text) + (LOADADDR(.data) - LOADADDR(.text));
    ASSERT(__rom_data >= __etext && __rom_data + SIZEOF(.data) <= ORIGIN(rom) + LENGTH(rom),
           "initialized data exceeds ROM")
    ASSERT(__data >= ORIGIN(REGION_READ_WRITE) &&
           __edata <= ORIGIN(REGION_READ_WRITE) + LENGTH(REGION_READ_WRITE),
           "initialized data exceeds RAM")
#endif

    /* The BSS segment contains uninitialized global variables.
     * It will be cleared by the startup code.
     */
#if CONF_M68K_ROM_WINDOW
    .bss ALIGN(__edata, 4) : LMA_AT(.bss) MIN_SUBALIGN
#elif !EMUTOS_LIVES_IN_RAM
    .bss : AT(ADDR(.bss)) MIN_SUBALIGN
#else
    .bss : LMA_AT(.bss) MIN_SUBALIGN
#endif
    {
         __bss = .;
         C_SYM(_bss) = __bss;
        *(.bss COMMON)
         __ebss = .;
         C_SYM(_ebss) = __ebss;
    } >REGION_READ_WRITE

#if defined (MACHINE_RPI) || defined (MACHINE_VIRT_ARM)
    /* On the ARM machines (RPI, QEMU virt) we put the BIOS stack /after/
     * the rom data.  We have more RAM, so make it a little bigger than in
     * the ST case.
     */
    .stack : LMA_AT(.stack)
    {
        /* _stktop is shared by _biosmain and by every ARM exception mode's
         * initial sp (IRQ/ABT/UND/SVC/FIQ; see each machine's startup.S).
         * AAPCS requires sp to be 8-byte aligned at every public interface,
         * which gcc's auto-vectorizer (-mfpu=neon-vfpv4) relies on, but
         * nothing otherwise constrains where the preceding .bss section
         * happens to end, so force it here.
         */
        . = ALIGN(8);
        C_SYM(stkbot) = .;
        . += 32K;
        C_SYM(stktop) = .;
     } >REGION_READ_WRITE
#endif

    /* This section is always the last one stored in ST-RAM.
     * It is usually empty, just used to calculate the last address
     * of ST-RAM statically used by EmuTOS. If needed, the address
     * is rounded up to the next multiple of four.
     */
    .laststram : LMA_AT(.laststram) ALIGN(4)
    {
         __end_os_stram = .;
         C_SYM(_end_os_stram) = __end_os_stram;
#if (CONF_WITH_HIGHER_HALF && defined(MACHINE_VIRT_M68K)) || CONF_M68K_ROM_WINDOW
    } >window
#else
    } >stram
#endif

#if CONF_WITH_STATIC_ALT_RAM
    /* Last section in static Alt-RAM */
    .last_altram :
    {
        C_SYM(_static_altram_end) = .;
    } >altram
#endif

    /* Discard the following ELF sections.
     * Some of them may be present in ELF libgcc.a.
     */
    /DISCARD/ :
    {
        *(.comment)
#if 0
        *(.debug*)
#endif
    }
}
