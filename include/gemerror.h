/*
 * gemerror.h - standard error numbers for GEMDOS
 *
 * Copyright (C) 2001 Lineo, Inc.
 * Copyright (C) 2013-2015 The EmuTOS development team
 *
 * Authors:
 *  MAD     Martin Doering
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef GEMERROR_H
#define GEMERROR_H

/* BIOS level errors */

#define E_OK      0L    /* OK, no error                 */
#define ERR      -1L    /* basic, fundamental error     */
#define EDRVNR   -2L    /* drive not ready              */
#define EUNCMD   -3L    /* unknown command              */
#define E_CRC    -4L    /* CRC error                    */
#define EBADRQ   -5L    /* bad request                  */
#define E_SEEK   -6L    /* seek error                   */
#define EMEDIA   -7L    /* unknown media                */
#define ESECNF   -8L    /* sector not found             */
#define EPAPER   -9L    /* no paper                     */
#define EWRITF  -10L    /* write fault                  */
#define EREADF  -11L    /* read fault                   */
#define EGENRL  -12L    /* general error                */
#define EWRPRO  -13L    /* write protect                */
#define E_CHNG  -14L    /* media change                 */
#define EUNDEV  -15L    /* unknown device               */
#define EBADSF  -16L    /* bad sectors on format        */
#define EOTHER  -17L    /* insert other disk            */

/* BDOS level errors */

#define EINVFN  -32L    /* invalid function number                       1 */
#define EFILNF  -33L    /* file not found                                2 */
#define EPTHNF  -34L    /* path not found                                3 */
#define ENHNDL  -35L    /* too many open files (no handles left)         4 */
#define EACCDN  -36L    /* access denied                                 5 */
#define EIHNDL  -37L    /* invalid handle                                6 */
#define EPERM   -38L    /* operation not permitted (FreeMiNT) */

#define ENSMEM  -39L    /* insufficient memory                           8 */
#define EIMBA   -40L    /* invalid memory block address                  9 */

#define EDRIVE  -46L    /* invalid drive was specified                  15 */

#define ENSAME  -48L    /* cross-device rename */
#define ENMFIL  -49L    /* no more files                                18 */

/* our own inventions */

#define ERANGE  -64L    /* range error                                  */
#define EINTRN  -65L    /* internal error                               */
#define EPLFMT  -66L    /* invalid program load format                  */
#define EGSBF   -67L    /* setblock failure due to growth restrictions  */

/* taken from FreeMiNT -- used by USB code */
#define EINVAL       -25L  /* Invalid argument */
#define EDEADLK    -22L  /* Resource deadlock would occur (FreeMiNT) */
#define ESRCH      -20L  /* No such process (FreeMiNT's number) */
#define EOVERFLOW -122L  /* Value too large for the ABI */
#define EINTR     -128L  /* Interrupted function call */
#define EPIPE      -81L  /* Broken pipe */
#define ELOOP      -80L  /* Too many symbolic links */
#define EFBIG      -71L  /* File too large */
#define ENOTEMPTY  -83L  /* Directory not empty */
#define EEXIST     -85L  /* File exists */
#define ENOSPC     -91L  /* No space left on device */
#define ENOTSOCK   -300L
#define EMSGSIZE   -302L
#define EPROTOTYPE -303L
#define ENOPROTOOPT -304L
#define EPROTONOSUPPORT -305L
#define ESOCKTNOSUPPORT -306L
#define EAFNOSUPPORT -309L
#define EADDRINUSE -310L
#define EISCONN    -317L
#define ENOTCONN   -318L
#define ECONNREFUSED -321L
#define EALREADY   -324L
#define EINPROGRESS -325L
#define    EOPNOTSUPP -307L /* Operation not supported.  */
#define    ESHUTDOWN  -319L /* Cannot send after shutdown.  */
#define ETIMEDOUT  -320L /* Time out error */
#define EAGAIN     -326L /* Operation would block */

/* macros */

#define IS_BIOS_ERROR(n)    (((n) < E_OK) && ((n) > EINVFN))

#endif /* GEMERROR_H */
