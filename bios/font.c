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

static const Fonthead *console_small, *console_large;

void font_init(const Fonthead *small, const Fonthead *large)
{
    console_small = small;
    console_large = large;
}

/* Select the BIOS bitmap for the current video mode. */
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
}
