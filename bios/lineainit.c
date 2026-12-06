/*
 * lineainit.c - linea graphics initialization
 *
 * Copyright (C) 2001-2024 by Authors:
 *
 * Authors:
 *  MAD  Martin Doering
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "bios.h"
#include "biosext.h"
#include "lineavars.h"
#include "screen.h"
#include "screen_mode.h"
#include "intmath.h"

#define DBG_LINEA 0

struct _lineavars linea_vars;

/* BIOS bitmap fonts for the independent text console. */
static const Fonthead *console_fonts[2];

void linea_font_init(const Fonthead *medium, const Fonthead *large)
{
    console_fonts[0] = medium;
    console_fonts[1] = large;
}

static void linea_font_tables(const Fonthead *font)
{
    linea_vars.v_fnt_wr = font->form_width;
    linea_vars.v_fnt_ad = (const UWORD *)font->dat_table;
    linea_vars.v_off_ad = font->off_table;
}

void linea_font_mode(void)
{
    const Fonthead *font = console_fonts[linea_vars.V_REZ_VT >= 400];
    linea_vars.v_cel_ht = font->form_height;
    linea_vars.v_cel_wr = linea_vars.v_lin_wr * font->form_height;
    linea_vars.v_cel_mx = (linea_vars.V_REZ_HZ / font->max_cell_width) - 1;
    linea_vars.v_cel_my = (linea_vars.V_REZ_VT / font->form_height) - 1;
    linea_vars.v_fnt_st = font->first_ade;
    linea_vars.v_fnt_nd = font->last_ade;
    linea_font_tables(font);
}


/*
 * linea_init - init linea variables
 */
void linea_init(void)
{
    SCREEN_MODE_DESC desc;

    screen_get_current_mode_desc(&desc);

    linea_vars.v_planes = desc.bits_per_pixel;
    linea_vars.V_REZ_HZ = desc.width;
    linea_vars.V_REZ_VT = desc.height;
    linea_vars.v_lin_wr = desc.pitch;         /* bytes per line */
    linea_vars.BYTES_LIN = linea_vars.v_lin_wr;       /* I think BYTES_LIN = v_lin_wr (PES) */

#if DBG_LINEA
    kprintf("planes: %d\n", linea_vars.v_planes);
    kprintf("lin_wr: %d\n", linea_vars.v_lin_wr);
    kprintf("hz_rez: %d\n", linea_vars.V_REZ_HZ);
    kprintf("vt_rez: %d\n", linea_vars.V_REZ_VT);
#endif
}
