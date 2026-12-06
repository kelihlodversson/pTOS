/*
 * vdistub.h - VDI entry points, called by BIOS
 *
 * Copyright (C) 2019-2020 The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef _VDISTUB_H
#define _VDISTUB_H

/* Forward declarations */
struct Mcdb_;
struct _mcs;

/* shared VDI functions & VDI line-A wrapper functions */
void cur_display (struct Mcdb_ *sprite, struct _mcs *mcs, WORD x, WORD y);
void cur_replace (struct _mcs *mcs);
void text_blt(void);
void linea_show_mouse(void);
void linea_hide_mouse(void);
void linea_transform_mouse(void);


/* End of the VDI BSS section.
 * This is referenced by the OSHEADER */
extern UBYTE _endvdibss[]; /* defined in vdi/endvdi.S */

#endif /* _VDISTUB_H */
