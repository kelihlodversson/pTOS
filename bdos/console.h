/*
 * console.h - console header
 *
 * Copyright (C) 2001-2019 The EmuTOS development team
 *
 * Authors:
 *  LVL   Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef CONSOLE_H
#define CONSOLE_H

/******************************************
**
** BDOS level character device file handles
**
*******************************************
*/

#define H_Console       -1
#define H_Aux           -2
#define H_Print         -3


/****************************************
**
** Character device handle conversion
** (BDOS-type handle to BIOS-type handle)
**
*****************************************
*/

#define HXFORM(h)       (3+(h))



void stdhdl_init(void);
SBYTE get_default_handle(int stdh);

long console_input_status(WORD device);
long console_try_input(WORD device);
struct fs_handle;
WORD console_bios_access(const struct fs_handle *handle, BOOL write);

long xconstat(void);
long xconostat(void);
long xprtostat(void);
long xauxistat(void);
long xauxostat(void);
long xconout(WORD ch);
long xauxout(WORD ch);
long xprtout(WORD ch);
long xrawcin(void);
long xconin(void);
long xnecin(void);
long xauxin(void);
long xrawio(WORD parm);
long xconws(char *p);
long xconrs(char *p);
int cgets(int h, int maxlen, char *buf);
long conin(int h);
BOOL tabout(int h, int ch);



#endif /* CONSOLE_H */
