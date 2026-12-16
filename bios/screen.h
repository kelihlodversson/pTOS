/*
 * screen.h - low-level screen routines
 *
 * Copyright (C) 2001-2022 The EmuTOS development team
 *
 * Authors:
 *  LVL   Laurent Vogel
 *  THH   Thomas Huth
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef SCREEN_H
#define SCREEN_H

#include "portab.h"
#include "tosvars.h"
#include "screen_mode.h"

#define ST_VRAM_SIZE        32000UL
#define TT_VRAM_SIZE        153600UL
#define FALCON_VRAM_SIZE    368640UL    /* 768x480x256 (including overscan) */

#if CONF_WITH_ATARI_VIDEO

#define VIDEOBASE_ADDR_HI   0xffff8201L
#define VIDEOBASE_ADDR_MID  0xffff8203L
#define VIDEOBASE_ADDR_LOW  0xffff820dL

#define SYNCMODE            0xffff820aL

#define ST_SHIFTER          0xffff8260L
#define TT_SHIFTER          0xffff8262L
#define SPSHIFT             0xffff8266L

#define TT_SHIFTER_BITMASK  0x970f      /* valid bits in TT_SHIFTER */

#define STE_LINE_OFFSET     0xffff820fL /* additional registers in STe */
#define STE_HORZ_SCROLL     0xffff8265L

#define ST_PALETTE_REGS     0xffff8240L
#define FALCON_PALETTE_REGS 0xffff9800L

#define TT_PALETTE_BITMASK  0x0fff      /* valid bits in TT_PALETTE_REGS */

/* hardware-dependent xbios routines */

WORD esetshift(WORD mode);
WORD egetshift(void);
WORD esetbank(WORD bank);
WORD esetcolor(WORD index,UWORD color);
WORD esetpalette(WORD index,WORD count,UWORD *rgb);
WORD egetpalette(WORD index,WORD count,UWORD *rgb);
WORD esetgray(WORD mode);
WORD esetsmear(WORD mode);

/* palette color definitions */

#define RGB_BLACK     0x0000            /* ST(e) palette */
#define RGB_BLUE      0x000f
#define RGB_GREEN     0x00f0
#define RGB_CYAN      0x00ff
#define RGB_RED       0x0f00
#define RGB_MAGENTA   0x0f0f
#define RGB_LTGRAY    0x0555
#define RGB_GRAY      0x0333
#define RGB_LTBLUE    0x033f
#define RGB_LTGREEN   0x03f3
#define RGB_LTCYAN    0x03ff
#define RGB_LTRED     0x0f33
#define RGB_LTMAGENTA 0x0f3f
#define RGB_YELLOW    0x0ff0
#define RGB_LTYELLOW  0x0ff3
#define RGB_WHITE     0x0fff

#define TTRGB_BLACK     0x0000          /* TT palette */
#define TTRGB_BLUE      0x000f
#define TTRGB_GREEN     0x00f0
#define TTRGB_CYAN      0x00ff
#define TTRGB_RED       0x0f00
#define TTRGB_MAGENTA   0x0f0f
#define TTRGB_LTGRAY    0x0aaa
#define TTRGB_GRAY      0x0666
#define TTRGB_LTBLUE    0x099f
#define TTRGB_LTGREEN   0x09f9
#define TTRGB_LTCYAN    0x09ff
#define TTRGB_LTRED     0x0f99
#define TTRGB_LTMAGENTA 0x0f9f
#define TTRGB_YELLOW    0x0ff0
#define TTRGB_LTYELLOW  0x0ff9
#define TTRGB_WHITE     0x0fff

#endif /* CONF_WITH_ATARI_VIDEO */

/* set screen address, mode, ... */
void screen_init_address(void);
void screen_init_mode(void);
#if CONF_WITH_NOVA
void screen_set_fixed_planar_mode(UWORD planes, UWORD width, UWORD height);
#endif
#if CONF_WITH_VIRTIO_GPU
void virtio_gpu_init(void);
BOOL virtio_gpu_present(void);
BOOL virtio_gpu_transfer_idle(void);
BOOL virtio_gpu_can_compose(void);
void virtio_gpu_damage(ULONG left, ULONG top, ULONG right, ULONG bottom);
void virtio_gpu_frame_ready(void);
void virtio_gpu_get_current_mode_desc(SCREEN_MODE_DESC *desc);
void virtio_gpu_update(void);
#endif

/* hardware independant xbios routines */

/* hardware-independent xbios routines */
const UBYTE *physbase(void);

/* The kernel mapping of the active framebuffer, for CPU scanout writes. */
#if CONF_ATARI_HIGHER_HALF && CONF_WITH_CDIS_SURFACES
const UBYTE *screen_scanout_base(void);
#else
#define screen_scanout_base physbase
#endif
UBYTE *logbase(void);
WORD getrez(void);
WORD setscreen(UBYTE *logLoc, const UBYTE *physLoc, WORD rez, WORD videlmode);
void setpalette(const UWORD *palettePtr);
WORD setcolor(WORD colorNum, WORD color);
void vsync(void);

#endif /* SCREEN_H */
