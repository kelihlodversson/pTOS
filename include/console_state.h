/* BIOS VT52 bitmap terminal. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_CONSOLE_STATE_H
#define PTOS_CONSOLE_STATE_H

#include "screen_mode.h"

typedef struct {
    SCREEN_MODE_DESC mode;
    ULONG cell_stride;
    UWORD cell_height, last_column, last_row;
    UWORD column, row;
    WORD saved_column, saved_row;
    WORD foreground, background;
    WORD cursor_disable_depth;
    UBYTE *cursor;
    UBYTE status, blink_period, blink_timer;
    const UBYTE *font_bits;
    const UWORD *font_offsets;
    UWORD font_first, font_last, font_stride;
} CONSOLE_STATE;

extern CONSOLE_STATE bios_console;
#endif
