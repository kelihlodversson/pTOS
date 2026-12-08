/* Private VT52 producer for the CDIS scanout. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_CDIS_CONSOLE_H
#define PTOS_CDIS_CONSOLE_H
#include "config.h"
#include "portab.h"
#include "tosvars.h"

#if CONF_WITH_CDIS_SURFACES
typedef struct {
    ULONG tick, bytes_left;
    BOOL scheduled;
} CDIS_SLICE;

void cdis_slice_start(CDIS_SLICE *slice, BOOL scheduled);
BOOL cdis_slice_continue(CDIS_SLICE *slice, ULONG bytes_written);
void cdis_console_start(void);
void cdis_console_mode_changed(void);
void cdis_console_emergency(void);
void cdis_console_visible(BOOL visible);
void cdis_console_frame(void);
BOOL cdis_scanout_running(void);
void cdis_scanout_run(void);
void cdis_console_written(void);
BOOL cdis_console_ready(void);
UBYTE *cdis_console_target(void);
/* Copy a backdrop rectangle using the scanout's native pitch and format. */
void cdis_console_copy_area(UBYTE *screen, ULONG x, ULONG y, ULONG columns, ULONG rows);
#else
#define cdis_console_mode_changed() ((void)0)
#define cdis_console_written() ((void)0)
#define cdis_console_visible(v) ((void)0)
#define cdis_console_emergency() ((void)0)
#define cdis_console_target() (v_bas_ad)
#endif
#endif
