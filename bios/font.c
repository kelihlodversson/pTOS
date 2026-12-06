/*
 * font.c - bios part of font loading and initialization
 *
 * Copyright (C) 2004-2014 by Authors (see below)
 * Copyright (C) 2016-2020 The EmuTOS development team
 *
 * Authors:
 *  MAD  Martin Doering
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "font.h"
#include "console_state.h"
#include "country.h"
#include "string.h"
#include "lineavars.h"

/* RAM-copies of the ROM-fontheaders */
Fonthead fon8x16;
Fonthead fon8x8;
Fonthead fon6x6;

static const Fonthead *console_small, *console_large;

/* system font array used by linea0 */
const Fonthead *sysfonts[4];    /* all three fonts and NULL */

/*
 * font_init - set default font to linea, font ring initialization
 */

void font_init(void)
{
    const Fonthead *f6x6, *f8x8, *f8x16;

    /* ask country.c for the right fonts */

    get_fonts(&f6x6, &f8x8, &f8x16);

    console_small = f8x8;
    console_large = f8x16;

    /* copy the ROM-fontheaders of 3 system fonts to RAM */

    fon6x6 = *f6x6;
    fon8x8 = *f8x8;
    fon8x16 = *f8x16;

    /*
     * now in RAM, chain only the 8x8 & 8x16 font headers in a linked list.
     * this is how Atari TOS does it, and is required for text_init()
     * [in vdi_text.c] to set up font_ring[] correctly, and subsequently
     * calculate DEV_TAB[5] and font_count correctly.
     */
    fon8x8.next_font = &fon8x16;
    linea_vars.font_count = 1;     /* number of different font ids in font_ring[] */

    /* Initialize the system font array for linea */

    sysfonts[0] = f6x6;
    sysfonts[1] = f8x8;
    sysfonts[2] = f8x16;
    sysfonts[3] = NULL;
}

#if CONF_WITH_VDI_SCALABLE_FONTS
/* Publish the new VDI forms in the legacy font table. */
void font_forms_changed(void)
{
    const Fonthead *font = (linea_vars.V_REZ_VT < 400) ? &fon8x8 : &fon8x16;

    linea_vars.v_fnt_wr = font->form_width;
    linea_vars.v_fnt_ad = (const UWORD *)font->dat_table;
    linea_vars.v_off_ad = font->off_table;

    /* Line-A opcode 0 hands out the table of the fonts: the RAM headers */
    sysfonts[1] = &fon8x8;
    sysfonts[2] = &fon8x16;
}
#endif

/*
 * font_set_default
 *
 * choose default font depending on screen height, and set
 * linea variables according to chosen font configuration
 */

void font_set_default(void)
{
    const Fonthead *font;

    screen_get_current_mode_desc(&bios_console.mode);
    font = bios_console.mode.height < 400 ? console_small : console_large;
    bios_console.cell_height = font->form_height;
    bios_console.cell_stride = bios_console.mode.pitch * font->form_height;
    bios_console.last_column = bios_console.mode.width / font->max_cell_width - 1;
    bios_console.last_row = bios_console.mode.height / font->form_height - 1;
    bios_console.font_stride = font->form_width;
    bios_console.font_first = font->first_ade;
    bios_console.font_last = font->last_ade;
    bios_console.font_bits = (const UBYTE *)font->dat_table;
    bios_console.font_offsets = font->off_table;

    /* The legacy graphics table still describes the VDI system font. */
    font = linea_vars.V_REZ_VT < 400 ? &fon8x8 : &fon8x16;
    linea_vars.v_cel_ht = font->form_height;
    linea_vars.v_cel_wr = linea_vars.v_lin_wr * font->form_height;
    linea_vars.v_cel_mx = (linea_vars.V_REZ_HZ / font->max_cell_width) - 1;
    linea_vars.v_cel_my = (linea_vars.V_REZ_VT / font->form_height) - 1;

    linea_vars.v_fnt_wr = font->form_width;
    linea_vars.v_fnt_st = font->first_ade;
    linea_vars.v_fnt_nd = font->last_ade;
    /*
     * font->dat_table/off_table are compile-time-initialized pointers
     * (baked in by each fnt_*.c source's own Fonthead initializer,
     * pointing at const arrays in that same translation unit). Where
     * the boot environment relocates the image (x86-64: startup.c applies
     * the PE base relocation table a second time, #343), that has already
     * rebased them (and everything else the PE loader's own
     * base relocation table covers) from their low, pre-higher-half-jump
     * load address to the higher-half virtual alias, before font_init()'s
     * "fon8x8 = *f8x8" struct copy below carries the value forward -- no
     * per-arch handling needed here.
     */
    linea_vars.v_fnt_ad = (const UWORD *)font->dat_table;
    linea_vars.v_off_ad = font->off_table;
}
