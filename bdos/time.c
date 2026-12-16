/*
 * time.c - GEMDOS time and date functions
 *
 * Copyright (C) 2001 Lineo, Inc.
 *               2002-2019 The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */


/*
Originally written by SCC  25 Mar 85.

MODIFICATION HISTORY

        22 Apr 85       SCC     Modified returns of xgetdate() and xgettime() to longs
                                rather than ints.

         9 May 85       EWF     Added in checking for valid date/time setting

        13 May 85       SCC     Modified xsetdate() and xsettime() to return ERR
                                rather than BADDATE or BADTIME.  Also changed some
                                bourdary checks in the tests and optimized some code.

        23 Jul 85       SCC     Modified xsetdate() to allow setting to 29 Feb on leap
                                year (from correction from Landon Dyer @ Atari).

        24 Jul 85       SCC     Modified xsetdate().  Fix of 23 Jul 85 was not correct.

        26 Jun 87       ACH     Introduced new bios function to support
                                hardware real-time clock calendars.

NAMES

        SCC     Steven C. Cavender
        EWF     Eric W. Fleischman
        ACH     Anthony C. Hay (DR UK)
*/

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "time.h"
#include "gemerror.h"
#include "xbiosbind.h"
#include "bdosstub.h"
#include "tosvars.h"
#include "fpoll_kernel.h"
#include "hosted_runtime.h"
#include "kowner.h"
#include "kproc.h"
#include "../fs/xfs_time.h"

/*
 * globals: current time and date
 */
UWORD current_time, current_date;

/*
 *  bit masks for the various fields in the time & date variables
 */
#define SEC_BM          0x001F
#define MIN_BM          0x07E0
#define HRS_BM          0xF800
#define DAY_BM          0x001F
#define MTH_BM          0x01E0
#define YRS_BM          0xFE00

/*
 *  shift values for the same
 */
#define MIN_SHIFT       5
#define HRS_SHIFT       11
#define MTH_SHIFT       5
#define YRS_SHIFT       9

/* macro to test standard date format for leap year */
#define IS_A_LEAP_YEAR(a)   (!(a&0x0600))

/*
 * BIOS interface
 * I didn't put it in a header because only this file is interested.
 */

/*
 * private declarations
 */

#if CONF_WITH_NATIVE_ABI
static void tikfrk(int n);
#else
/*
 * tikfrk_etv_entry (util/arch/m68k/miscasm.S) is what actually gets
 * installed into etv_timer below: see the comment there for why
 * tikfrk() itself -- an ordinary internal C function -- can't be
 * called directly through that frozen, classic-ABI TOS vector. That
 * trampoline is the only caller outside this file, so tikfrk() only
 * needs external linkage here, not on __arm__.
 */
void tikfrk(int n);
extern void tikfrk_etv_entry(void);
#endif

static const UBYTE nday_norm[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
static const UBYTE nday_leap[] = {0, 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

/* static long uptime; */

static int msec;
static GEMDOS_TIMEZONE32 timezone;

void bdos_set_datetime(ULONG datetime)
{
    uintptr_t irq = kowner_irq_save();
    current_date = HIWORD(datetime);
    current_time = LOWORD(datetime);
    msec = 0;
    kowner_irq_restore(irq);
}

GEMDOS_TIMESPEC64 gemdos_realtime(void)
{
    GEMDOS_TIMESPEC64 result = {0};
    uintptr_t irq = kowner_irq_save();
    UWORD date = current_date, time = current_time;
    int elapsed = msec;

    kowner_irq_restore(irq);
    result.seconds = xfs_unix_time(date, time, 0) + elapsed / 1000;
    result.nanoseconds = (ULONG)(elapsed % 1000) * 1000000UL;
    return result;
}

LONG gemdos_clock_gettime(WORD clock, uintptr_t address)
{
    GEMDOS_TIMESPEC64 result = {0};

    switch (clock) {
    case PTOS_CLOCK_REALTIME:
        result = gemdos_realtime();
        break;
    case PTOS_CLOCK_MONOTONIC: {
        UQUAD ticks = fpoll_now();
        result.seconds = ticks / 200;
        result.nanoseconds = (ULONG)(ticks % 200) * 5000000UL;
        break;
    }
    default:
        return EINVAL;
    }
    return kproc_copy_to_user_checked(address, &result, sizeof(result));
}

LONG gemdos_gettimeofday(uintptr_t address, uintptr_t tz_address)
{
    GEMDOS_TIMEVAL32 result;
    GEMDOS_TIMEZONE32 tz;
    LONG rc = E_OK;

    if (address) {
        GEMDOS_TIMESPEC64 now = gemdos_realtime();
        if (now.seconds > INT32_MAX || now.seconds < INT32_MIN)
            return EOVERFLOW;
        result.seconds = now.seconds;
        result.microseconds = now.nanoseconds / 1000;
        rc = kproc_copy_to_user_checked(address, &result, sizeof(result));
    }
    if (!rc && tz_address) {
        uintptr_t irq = kowner_irq_save();
        tz = timezone;
        kowner_irq_restore(irq);
        rc = kproc_copy_to_user_checked(tz_address, &tz, sizeof(tz));
    }
    return rc;
}

LONG gemdos_settimeofday(uintptr_t address, uintptr_t tz_address)
{
    GEMDOS_TIMEVAL32 time;
    GEMDOS_TIMEZONE32 tz;
    LONG rc;
    uintptr_t irq;

    if (kproc_effective_uid(run))
        return -38; /* FreeMiNT EPERM */
    if (address) {
        UWORD date, packed_time;
        rc = kproc_copy_from_user_checked(&time, address, sizeof(time));
        if (rc < 0)
            return rc;
        if (time.seconds < 315532800L || time.microseconds < 0 || time.microseconds >= 1000000)
            return EINVAL;
        xfs_dos_time(time.seconds, 0, &date, &packed_time);
        if (tz_address) {
            rc = kproc_copy_from_user_checked(&tz, tz_address, sizeof(tz));
            if (rc < 0)
                return rc;
        }
        Settime(MAKE_ULONG(date, packed_time));
        irq = kowner_irq_save();
        msec = (time.seconds & 1) * 1000 + time.microseconds / 1000;
        if (tz_address)
            timezone = tz;
        kowner_irq_restore(irq);
    } else if (tz_address) {
        rc = kproc_copy_from_user_checked(&tz, tz_address, sizeof(tz));
        if (rc < 0)
            return rc;
        irq = kowner_irq_save();
        timezone = tz;
        kowner_irq_restore(irq);
    }
    return E_OK;
}




/*
 * xgetdate - Function 0x2A:  Get date
 */
long xgetdate(void)
{
    return current_date;
}


/*
 * xsetdate - Function 0x2B:  Set date
 */
long xsetdate(UWORD d)
{
    UWORD curmo, day;
    const UBYTE *nday = IS_A_LEAP_YEAR(d) ? nday_leap : nday_norm;

#if CONF_WITH_PT_LOGIN
    if (kproc_effective_uid(run))
        return EACCDN;
#endif
    curmo = (d & MTH_BM) >> MTH_SHIFT;
    day = d & DAY_BM;

    if (((d >> YRS_SHIFT) > 119)        /* Warranty expires 12/31/2099 */
     || (curmo > 12)                    /* 12 months a year */
     || (day > nday[curmo]))            /* variable days/month */
        return ERR;

    /* tell bios about new date: it will update current_date for us */
    Settime(MAKE_ULONG(d, current_time));

    return E_OK;
}



/*
 * xgettime - Function 0x2C:  Get time
 */
long xgettime(void)
{
    return current_time;
}



/*
 * xsettime - Function 0x2D:  Set time
 */
long xsettime(UWORD t)
{
#if CONF_WITH_PT_LOGIN
    if (kproc_effective_uid(run))
        return EACCDN;
#endif
    if (((t & SEC_BM) >= 30)                /* 30 "double-seconds" per minute */
     || ((t & MIN_BM) >= (60U << MIN_SHIFT))    /* 60 minutes per hour */
     || ((t & HRS_BM) >= (24U << HRS_SHIFT)))   /* 24 hours per day */
        return ERR;

    /* tell bios about new time: it will update current_time for us */
    Settime(MAKE_ULONG(current_date, t));

    return E_OK;
}


/*
 *  time_init
 */

void time_init(void)
{
    ULONG dt = Gettime();

    bdos_set_datetime(dt);

#if CONF_WITH_NATIVE_ABI
    etv_timer = tikfrk;
#else
    etv_timer = (ETV_TIMER_T)tikfrk_etv_entry;
#endif
}


/*
 *  tikfrk -
 */

#if CONF_WITH_NATIVE_ABI
static
#endif
void tikfrk(int n)
{
    int curmo, newday;
    const UBYTE *nday;

/*  uptime += n; */

    msec += n;
    if (msec < 2000)
        return;

    /* update seconds */

    msec -= 2000;
    current_time++;
    if ((current_time & SEC_BM) != 30)
        return;

    /* handle minute rollover */

    current_time &= ~SEC_BM;
    current_time += (1U << MIN_SHIFT);
    if ((current_time & MIN_BM) != (60U << MIN_SHIFT))
        return;

    /* handle hour rollover */

    current_time &= ~MIN_BM;
    current_time += (1U << HRS_SHIFT);
    if ((current_time & HRS_BM) != (24U << HRS_SHIFT))
        return;

    /* handle day rollover */

    nday = IS_A_LEAP_YEAR(current_date) ? nday_leap : nday_norm;
    curmo = (current_date & MTH_BM) >> MTH_SHIFT;

    current_time = 0;
    newday = (current_date & DAY_BM) + 1;
    if (newday <= nday[curmo])
    {
        current_date++;
        return;
    }

    /* handle month rollover */

    current_date &= ~DAY_BM;
    current_date += (1U << MTH_SHIFT) + 1;
    if ((current_date & MTH_BM) <= (12U << MTH_SHIFT))
        return;

    /* handle year rollover */
    current_date &= YRS_BM;
    current_date += (1U << YRS_SHIFT) + (1U << MTH_SHIFT) + 1U;
}
