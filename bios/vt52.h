/*
 * vt52.h - vt52 like screen handling routine headers
 *
 *
 * Copyright (C) 2013-2019 The EmuTOS development team
 * Copyright (C) 2004 Martin Doering
 *
 * Authors:
 *  MAD     Martin Doering
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */


#ifndef VT52_H
#define VT52_H

void vt52_init(void);               /* initialize the vt52 console */
WORD cursconf(WORD, WORD);          /* XBIOS cursor configuration */

void vt52_console_mode(BOOL active);
void cputc(WORD);
void blink(void);                   /* toggle cursor visibility (called from VBL) */

#endif /* VT52_H */
