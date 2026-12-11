/*
 * intmask.c - saving and restoring the interrupt mask
 *
 * Copyright 2002-2017, The EmuTOS development team
 * Copyright (C) 2018-2026 The pTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/*
 * Mirrors bios/arch/arm/intmask.c: a single, non-nesting save slot,
 * needed by the VDI (vdi_misc.c, vdi_mouse.c) in place of set_sr(),
 * which has no meaning here any more than it does on ARM. RFLAGS.IF is
 * the x86 equivalent of ARM's CPSR interrupt-mask bits.
 */

#include "config.h"
#include "portab.h"
#include "asm.h"

#include "ksched_legacy_irq.h"
ULONG disable_interrupts(void) { return (ULONG)ksched_legacy_irq_disable(); }
void enable_interrupts(void) { ksched_legacy_irq_enable(); }
