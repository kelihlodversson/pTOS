/*
 * EmuCON2 utility routines
 *
 * Copyright (C) 2013-2024 The EmuTOS development team
 *
 * Authors:
 *  RFB    Roger Burrows
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
#include "cmd.h"
#include "string.h"
#include <stdarg.h>
#include "doprintf.h"
/* the ROM build's sprintf() comes from util/string.c; the standalone
   build has no such thing and needs pt/libc's real one instead */
#include <stdio.h>

typedef struct {
    long cookie;
    long value;
} COOKIE;


LONG emucon_bios_key(void)
{
    const LONG bios_eof = 0x0000ff1aL;
    LONG key;

    do {
        key = Bconin(2);
    } while (key == EINTR);
    return key < 0 || key == bios_eof ? EMUCON_CONSOLE_CLOSED : key;
}

/*
 *  output a 2-byte escape sequence to console
 */
void escape(char c)
{
    conout(ESC);
    conout(c);
}

/*
 *  output a message to the console
 */
void message(const char *msg)
{
const char *p;

    for (p = msg; *p; p++)
        conout(*p);
}

/*
 *  output a message terminated by a newline to the console
 */
void messagenl(const char *msg)
{
    message(msg);
    message("\r\n");
}

/*
 *  output an error message to the console
 */
void errmsg(LONG rc)
{
char buf[32];   /* must hold translated "error code %ld" (%ld can be 11 chars) */
const char *p;

    switch(rc) {
    case 0:                 /* no errors */
        return;
        break;
    case EFILNF:
        p = _("file not found");
        break;
    case EPTHNF:
        p = _("path not found");
        break;
    case ENHNDL:
        p = _("no more file handles");
        break;
    case EACCDN:
        p = _("can't create file");
        break;
    case ENSMEM:
        p = _("not enough memory");
        break;
    case EDRIVE:
        p = _("invalid drive");
        break;
    case USER_BREAK:
        p = _("interrupted");
        break;
    case NOT_DIRECTORY:
        p = _("invalid path");
        break;
    case DISK_FULL:
        p = _("can't write to disk (full?)");
        break;
    case CMDLINE_LENGTH:
        p = _("cmdline too long");
        break;
    case DIR_NOT_EMPTY:
        p = _("directory not empty");
        break;
    case CANT_DELETE:
        p = _("can't delete file (read-only?)");
        break;
    case INVALID_PARAM:
        p = _("invalid parameter");
        break;
    case WRONG_NUM_ARGS:
        p = _("wrong number of arguments");
        break;
    default:
        p = buf;
        sprintf(buf,_("error code %ld"),rc);
        break;
    }
    messagenl(p);
}

/*
 *  convert a string to lowercase
 */
char *strlower(char *str)
{
char *p;

    for (p = str; *p; p++)
        if ((*p >= 'A') && (*p <= 'Z'))
            *p |= 0x20;

    return str;
}

/*
 *  convert a string to uppercase
 */
char *strupper(char *str)
{
char *p;

    for (p = str; *p; p++)
        if ((*p >= 'a') && (*p <= 'z'))
            *p &= ~0x20;

    return str;
}

/*
 *  convert a string to a word value
 *
 *  returns -1 iff error in value
 */
WORD getword(char *buf)
{
LONG n = 0L;
WORD m;
char *p;

    for (p = buf; *p; p++) {
        m = *p - '0';
        if ((m < 0) || (m > 9))
            return -1;
        n = n * 10 + m;
        if (n > 32767)
            return -1;
    }
    return (WORD)n;
}

/*
 *  convert an unsigned long to a string
 */
void convulong(char *buf,ULONG n,WORD width,char filler)
{
ULONG quot;
char *p = buf + width;

    *p-- = '\0';
    while(p >= buf) {
        quot = n / 10;
        *p-- = (n - quot*10) + '0';
        n = quot;
        if (!n)
            break;
    }

    while(p >= buf)
        *p-- = filler;
}

/*
 *  decode_date_time - generate string with date/time in format derived from _IDT cookie
 *
 *  returns length of formatted string
 */
WORD decode_date_time(char *s,UWORD date,UWORD time)
{
WORD year, month, day, hour, minute, second;
char *p = s;
char *ampm;
unsigned char date_sep;

    date_sep = LOBYTE(idt_value);           /* date separator */
    if ((date_sep < 0x20) || (date_sep > 0x7f))
        date_sep = DEFAULT_DT_SEPARATOR;    /* default if all else fails */

    year = 1980 + (date>>9);
    month = (date>>5) & 0x0f;
    day = date & 0x1f;

    switch(HIBYTE(idt_value)&0x03) {
    case _IDT_MDY:
        p += sprintf(p,"%02d%c%02d%c%04d",month,date_sep,day,date_sep,year);
        break;
    case _IDT_DMY:
        p += sprintf(p,"%02d%c%02d%c%04d",day,date_sep,month,date_sep,year);
        break;
    case _IDT_YDM:
        p += sprintf(p,"%04d%c%02d%c%02d",year,date_sep,day,date_sep,month);
        break;
    default:                        /* i.e. _IDT_YMD or some kind of bug ... */
        p += sprintf(p,"%04d%c%02d%c%02d",year,date_sep,month,date_sep,day);
        break;
    }

    hour = time >> 11;
    minute = (time>>5) & 0x3f;
    second = (time&0x1f) << 1;

    switch((idt_value>>12)&0x01) {
    case _IDT_12H:
        if (hour < 12)              /* figure out am/pm */
            ampm = "am";
        else ampm = "pm";
        if (hour > 12)              /* figure out noon/midnight */
            hour -= 12;
        else if (hour == 0)
            hour = 12;
        break;
    default:                        /* i.e. _IDT_24H or some kind of bug ... */
        ampm = "  ";
        break;
    }
    p += sprintf(p,"  %02d:%02d:%02d%s  ",hour,minute,second,ampm);

    return p - s;
}

/*
 *  copies next path component from buffer &
 *  updates buffer pointer
 *
 *  returns:
 *      1   arg is normal
 *      0   no more args
 */
WORD get_path_component(const char **pp,char *dest)
{
const char *p;
char *q = dest;

    /*
     *  look for start of next component
     */
    for (p = *pp; *p; p++)
        if ((*p != ';') && (*p != ','))
            break;
    if (!*p) {          /* end of buffer */
        *pp = p;
        return 0;
    }

    while(*p) {
        if ((*p == ';') || (*p == ','))
            break;
        *q++ = *p++;
    }
    *q = '\0';

    *pp = p;
    return 1;
}

WORD has_wildcard(const char *name)
{
const char *p;

    for (p = name; *p; p++)
        if ((*p == '?') || (*p == '*'))
            return 1;

    return 0;
}

/*
 *  return pointer to file extension iff a program
 */
const char *program_extension(const DTA *dtaptr)
{
const char *p;

    if (dtaptr->d_attrib & 0x10)    /* a folder */
        return NULL;

    for (p = dtaptr->d_fname; *p; ) {
        if (*p++ == '.') {
            if (strequal(p,"app") || strequal(p,"gtp") || strequal(p,"prg")
             || strequal(p,"tos") || strequal(p,"ttp"))
                return p;
        }
    }

    return NULL;
}

/*
 *  compare strings for equality, ignoring case
 *
 *  returns 1 iff strings equal
 */
WORD strequal(const char *s1,const char *s2)
{
const char *p, *q;
char c1, c2;

    for (p = s1, q = s2; *p; ) {
        c1 = *p++;
        if ((c1 >= 'A') && (c1 <= 'Z'))
            c1 |= 0x20;
        c2 = *q++;
        if ((c2 >= 'A') && (c2 <= 'Z'))
            c2 |= 0x20;
        if (c1 != c2)
            return 0;
    }
    if (*q)
        return 0;

    return 1;
}

/*
 * `long`, not portab.h's always-32-bit LONG: on x86-64 (LP64), p_cookies
 * is a genuine 64-bit pointer, and getcookie() below casts this
 * function's result straight back to COOKIE* -- a LONG return here would
 * truncate it to a bogus low address before that cast ever saw it. `long`
 * is exactly LONG's width on m68k/ARM (ILP32), so this changes nothing
 * there.
 */
#ifndef CLI_USE_SSYSTEM
PRIVATE long getjar(void)
{
#if CONF_WITH_NATIVE_ABI
    return (long)p_cookies;
#else
    return *(LONG *)0x5a0;
#endif
}
#endif /* !CLI_USE_SSYSTEM */

/*
 *  getcookie()
 */
WORD getcookie(LONG cookie,LONG *pvalue)
{
#ifdef CLI_USE_SSYSTEM
    /*
     * Ring 3: the cookie jar is kernel memory (and a 64-bit pointer
     * besides); Ssystem(S_GETCOOKIE, tag, &value) looks the tag up on the
     * caller's behalf and stores the 32-bit value through the pointer.
     */
    LONG value;

    if (Ssystem(0x0008,cookie,(long)&value) != 0)
        return 0;
    if (pvalue)
        *pvalue = value;
    return 1;
#else
COOKIE *jar, *c;

#if defined(__x86_64__)
    /*
     * Supexec() (XBIOS function 38) is deliberately unimplemented on
     * this arch, the same as ARM (bios/xbios.c: "deprecated on ARM, use
     * Ssystem() instead", #219) -- routing through it here would dispatch
     * to xbios_unimpl, whose result (the function number, 38, per this
     * arch's own out-of-range/unimplemented convention, trap.c) getjar()'s
     * caller below would then dereference as a COOKIE*, faulting
     * immediately. There is no real ring0/ring3 distinction yet for this
     * arch's own code to cross with Supexec() anyway (#334): getjar()
     * already runs at the same privilege as this caller, so call it
     * directly instead.
     */
    jar = (COOKIE *)getjar();
#else
    jar = (COOKIE *)Supexec(getjar);
#endif
    if (!jar)
        return 0;

    for (c = jar; c->cookie; c++) {
        if (c->cookie == cookie) {
            if (pvalue)
                *pvalue = c->value;
            return 1;
        }
    }

    return 0;
#endif /* CLI_USE_SSYSTEM */
}

/*
 * strlen()/strcpy()/memcpy()/memset()/toupper()/strncasecmp() used to be
 * hand-rolled here (needed only because the standalone build was
 * -nostdlib); the standalone build now links against pt/libc, whose
 * <string.h>/<ctype.h> (included by cmd.h) provide all of them.
 */
