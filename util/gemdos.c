/*
 *      gemdos.c - miscellaneous BDOS interface functions
 */

/*      JDOS.C          11/12/84 - 04/14/85     Lowell Webster          */
/*      GEMDOSIF.C      5/15/85 - 6/4/85        MDF                     */

/*
*       Copyright (C) 2002-2024 The EmuTOS development team
*
*       This software is licenced under the GNU Public License.
*       Please see LICENSE.TXT for further information.
*
*                  Historical Copyright
*       -------------------------------------------------------------
*       GEM Application Environment Services              Version 1.1
*       Serial No.  XXXX-0000-654321              All Rights Reserved
*       Copyright (C) 1985                      Digital Research Inc.
*       -------------------------------------------------------------
*/

#include "emutos.h"
#include "string.h"
#include "asm.h"
#include "gemdos.h"
#include "bdosbind.h"
#if CONF_WITH_SHARED_EXEC && CONF_WITH_ELF_LOADER && CONF_WITH_AES
#include "../bdos/bdosstub.h"
#endif
#if ARCH_ARM
#include "arch/arm/entry.h"
#endif


/* The staged load belongs to kernel AES accessory startup. External x32
 * EmuDesk uses libaes and has no caller or kernel-mode binding for it. */
#ifndef X32_USERLAND
WORD pgmld(WORD handle, char *pname, LONG **ldaddr)
{
    LONG    length, ret;
    LONG    *temp;
    PD      *pd;

#if CONF_WITH_SHARED_EXEC && CONF_WITH_ELF_LOADER && CONF_WITH_AES
    ret = proc_load_shared_accessory(pname);
#else
    ret = Pexec(PE_KERNEL_TAG|PE_LOAD, pname, "", NULL);
#endif
    if (ret < 0L)
        return -1;

    *ldaddr = (LONG *)(uintptr_t)(ULONG)ret;
#if CONF_WITH_SHARED_EXEC && CONF_WITH_ELF_LOADER && CONF_WITH_AES
    /* A fresh staged ELF stack already has a bounded TPA allocation. */
    if (((PD *)*ldaddr)->p_areg[7-3])
        return 0;
#endif

    /* program length = code+data+bss lengths plus basepage length */
    temp = *ldaddr;
    length = temp[3] + temp[5] + temp[7] + 0x100;
#if ARCH_ARM
    /* Keep a valid, AAPCS-aligned user stack until the accessory runtime
     * allocates its own.  gotopgm() enters accessories outside proc_go(). */
    pd = (PD *)temp;
    length = (((ULONG)pd + length + ARM_ACCESSORY_STARTUP_STACK_SIZE + 7UL)
              & ~7UL) - (ULONG)pd;
#endif
    pd = (PD *)*ldaddr;
    if (Mshrink(*ldaddr, length) < 0L) {
        Mfree(pd->p_env);
        Mfree(pd);
        *ldaddr = (LONG *)-1L;
        return -1;
    }

#if ARCH_ARM
    pd->p_hitpa = (UBYTE *)pd + length;
#endif

    return 0;
}
#endif

WORD dos_setdt(UWORD h, UWORD time, UWORD date)
{
    UWORD   buf[2];

    buf[0] = time;
    buf[1] = date;
    return Fdatime(buf,h,TRUE);
}


WORD dos_label(char drive, char *plabel)
{
    char path[] = "A:\\";
    path[0] += drive - 1;
    return Dreadlabel(path, plabel, LEN_ZFNAME) == E_OK;
}


#if CONF_WITH_AES && !defined(X32_USERLAND)
LONG dos_read_alias(LONG handle, char *name)
{
#ifdef Dxreaddir
    GEMDOS_XATTR attr;
    LONG rc, status;
    do {
        rc = Dxreaddir(LEN_ZFNAME, handle, name, &attr, &status);
    } while (!rc && status < 0);
    return rc ? rc : attr.attr;
#else
    return kdos_read_short(handle, name);
#endif
}
#endif

void dos_space(WORD drv, LONG *ptotal, LONG *pavail)
{
    LONG    buf[4];
    LONG    mult;

    *ptotal = *pavail = 0L;

    if (Dfree(buf,drv) < 0L) /* 0=default, 1=A for gemdos */
        return;

    mult = buf[3] * buf[2];
    *ptotal = mult * buf[1];
    *pavail = mult * buf[0];
}


/* allocate in ST RAM only */
void *dos_alloc_stram(LONG nbytes)
{
    return (void *)Mxalloc(nbytes,MX_STRAM);
}


/* get max size of available RAM in ST RAM only */
LONG dos_avail_stram(void)
{
    return Mxalloc(-1L,MX_STRAM);
}


#if CONF_WITH_ALT_RAM
/* get max size of available RAM in Alt-RAM only */
LONG dos_avail_altram(void)
{
    return Mxalloc(-1L,MX_TTRAM);
}
#endif


/* allocate in Alt-RAM (e.g. TT RAM) if possible, otherwise ST RAM */
void *dos_alloc_anyram(LONG nbytes)
{
    return (void *)Mxalloc(nbytes,MX_PREFTTRAM);
}


/* get max size of available RAM in TT RAM or ST RAM */
LONG dos_avail_anyram(void)
{
    return Mxalloc(-1L,MX_PREFTTRAM);
}


WORD dos_free(void *maddr)
{
    return Mfree(maddr);
}


WORD dos_shrink(void *maddr, LONG length)
{
    return Mshrink(maddr,length);
}


/*
 *  Routine to load in (part of) a file
 *
 *  returns: >=0  number of bytes read
 *           < 0  error code from dos_open()/dos_read()
 */
LONG dos_load_file(char *filename, LONG count, char *buf)
{
    WORD    fh;
    LONG    ret;

    ret = dos_open(filename, 0);
    if (ret >= 0L)
    {
        fh = (WORD)ret;
        ret = dos_read(fh, count, buf);
        dos_close(fh);
    }

    return ret;
}
