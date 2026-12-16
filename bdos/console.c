/*
 * console.c - GEMDOS console system
 *
 * Copyright (C) 2001 Lineo, Inc.
 * Copyright (C) 2016-2019 The EmuTOS development team
 *
 * Authors:
 *  JSL   Jason S. Loveman
 *  SCC   Steve C. Cavender
 *  EWF   Eric W. Fleischman
 *  KTB   Karl T. Braun (kral)
 *  MAD   Martin Doering
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "fs.h"
#include "proc.h"
#include "console.h"
#include "../bios/bios.h"
#include "bdosstub.h"
#include "string.h"
#include "process_files.h"
#include "gemerror.h"
#include "biosext.h"
#include "ksched.h"
#if CONF_WITH_VOLUMEFS
#include "devfs.h"
#endif

/*
 * The following structure is used for the typeahead buffer
 */
typedef struct {
    WORD add;                   /* index of add position */
    WORD remove;                /* index of remove position */
    LONG glbkbchar[KBBUFSZ];    /* the actual typeahead buffer */
} TYPEAHEAD;


/*
 * the actual typeahead buffer structures & pointers to them
 *
 * [0] is used for prn, [1] for aux, and [2] for con
 * since a typeahead buffer for prn is nonsense, we only
 * need 2 structures
 */
static TYPEAHEAD aux_typeahead;
static TYPEAHEAD con_typeahead;
static TYPEAHEAD *buffer[3];


/*
 * array for keeping track of screen column (used for tabbing)
 *
 * [0] is used for prn, [1] for aux, and [2] for con
 */
static WORD glbcolumn[3];


/*
 * default standard handles
 */
static const SBYTE default_handle[NUMSTD] =
{
    H_Console,      /* stdin  = con: */
    H_Console,      /* stdout = con: */
    H_Aux,          /* stdaux = aux: */
    H_Print,        /* stdprn = prn: */
    H_Console,      /* Atari TOS redirects undefined ... */
    H_Console       /* ... handles 4, 5 to con:          */
};


/*
 * forward declarations (internal prototypes)
 */
static void buflush(TYPEAHEAD *bufptr);
static long constat(int h);
static BOOL conbrk(int h);
static BOOL conout(int h, int ch);
static void cookdout(int h, int ch);
static long getch(int h);
static void prt_line(int h, char *p);
static void newline(int h, int startcol);
static int backsp(int h, char *cbuf, int retlen, int col);


/*
 * miscellaneous local defines
 */
#define ctrlc   0x03
#define ctrlq   0x11
#define ctrlr   0x12
#define ctrls   0x13
#define ctrlu   0x15
#define ctrlx   0x18

#define cr      0x0d
#define lf      0x0a
#define tab     0x09
#define rub     0x7f
#define bs      0x08


/*
 * set up system initial standard handles
 */
void stdhdl_init(void)
{
    WORD i;

    bzero(sft, OPNFILES * sizeof(FTAB));

    for (i = 0; i < NUMSTD; i++) {
        if (process_files_managed(run)) {
            if (process_files_bind_bios(run,i,default_handle[i])!=E_OK)
                panic("initial descriptor binding failed");
        } else
        PD_UFT(run)[i] = default_handle[i];
    }

    /* initialise typeahead pointers */
    buffer[0] = NULL;       /* prn */
    buffer[1] = &aux_typeahead;
    buffer[2] = &con_typeahead;

    /* initialise typeahead buffer & screen column values */
    for (i = 0; i < 3; i++)
    {
        if (buffer[i])
            buffer[i]->add = buffer[i]->remove = 0;
        glbcolumn[i] = 0;
    }
}


/*
 * return default handle for given standard handle
 */
SBYTE get_default_handle(int stdh)
{
    return default_handle[stdh];
}

static WORD console_bios_handle(const struct fs_handle *handle)
{
    if (handle->bios) return handle->bios;
#if CONF_WITH_VOLUMEFS
    if (handle->slot) return devfs_bios_handle(handle->slot->f_xfs);
#endif
    return 0;
}

WORD console_bios_access(const struct fs_handle *handle, BOOL write)
{
    WORD bios = console_bios_handle(handle);

    if (bios && !handle->bios &&
        (handle->slot->f_open_mode & MODE_FAC) == (write ? RO_MODE : WO_MODE))
        return EACCDN;
    return bios;
}

static WORD standard_bios(WORD standard)
{
    FS_HANDLE handle;

    return fs_handle_lookup(standard, &handle) == E_OK ? console_bios_handle(&handle) : 0;
}

static int standard_device(WORD standard)
{
    WORD bios = standard_bios(standard);

    return HXFORM(bios ? bios : get_default_handle(standard));
}


/*
 * constat - console status
 *
 * @h - device handle
 */
static long constat(int h)
{
    TYPEAHEAD *bufptr;

    if ((h < 1) || (h > 2))
        return 0;

    bufptr = buffer[h];

    return (bufptr->add > bufptr->remove) ? -1L : bconstat(h);
}

long console_input_status(WORD device)
{
    return constat(device);
}


/*
 * xconstat - Function 0x0B - Console input status
 */
long xconstat(void)
{
    return constat(standard_device(0));
}


/*
 * xconostat - Function 0x10 - console output status
 */
long xconostat(void)
{
    return bcostat(standard_device(1));
}


/*
 * xprtostat - Function 0x11 - Printer output status
 */
long xprtostat(void)
{
    return bcostat(standard_device(3));
}


/*
 * xauxistat - Function 0x12 - Auxiliary input status
 */
long xauxistat(void)
{
    return constat(standard_device(2));
}


/*
 * xauxostat - Function 0x13 - Auxiliary output status
 */
long xauxostat(void)
{
    return bcostat(standard_device(2));
}


/*
 * conbrk - check for ctrl/s, used internally
 *
 * @h - device handle
 */
static BOOL conbrk(int h)
{
    TYPEAHEAD *bufptr;
    long ch;
    int stop, c;

    if (ksched_console_break_pending()) return FALSE;
    stop = 0;
    if (bconstat(h))
    {
        bufptr = buffer[h];
        do
        {
            c = LOBYTE(ch = bconin(h));
            switch(c) {
            case ctrlc:
                /* comments for the following used to say: "flush BDOS
                 * & BIOS buffers", but that wasn't (& isn't) true */
                buflush(bufptr);    /* flush BDOS buffer */
                ksched_console_break();
                return FALSE;
            case ctrls:
                stop = 1;
                break;
            case ctrlq:
                stop = 0;
                break;
            case ctrlx:
                buflush(bufptr);
                FALLTHROUGH;
            default:
                if (bufptr->add < bufptr->remove + KBBUFSZ)
                    bufptr->glbkbchar[bufptr->add++ & KBBUFMASK] = ch;
                else
                    bconout(h, 7);
                break;
            }
        } while (stop);
    }
    return TRUE;
}


/*
 * buflush - flush BDOS type-ahead buffer
 *
 * bufptr - pointer to TYPEAHEAD structure
 */
static void buflush(TYPEAHEAD *bufptr)
{
    bufptr->add = bufptr->remove = 0;
}


/*
 * conout - console output - used internally
 *
 * @h - device handle
 */
static BOOL conout(int h, int ch)
{
    if (!conbrk(h)) return FALSE;
    bconout(h,ch);              /* output character to console */
    if ((unsigned char)ch >= ' ')
        glbcolumn[h]++;         /* keep track of screen column */
    else if (ch == cr)
        glbcolumn[h] = 0;
    else if (ch == bs)
        glbcolumn[h]--;
    return TRUE;
}


/*
 * xconout - Function 0x02 - console output with tab expansion
 */
long xconout(WORD ch)
{
    return tabout(standard_device(1),ch) ? 1 : EINTR;
}


/*
 * tabout -
 *
 * @h - device handle
 * @ch - character to output to console
 */
BOOL tabout(int h, int ch)
{
    if (ch == tab)
    {
        do
        {
            if (!conout(h,' ')) return FALSE;
        } while (glbcolumn[h] & 7);
    }
    else
        return conout(h,ch);
    return TRUE;
}


/*
 * cookdout - console output with tab and control character expansion
 *
 * @h - device handle
 * @ch - character to output to console
 */
static void cookdout(int h, int ch)
{
    if (ch == tab)
        tabout(h,ch);                       /* if tab, expand it   */
    else
    {
        if (ch < ' ')
        {
            conout(h,'^');                  /* handle control character */
            ch |= 0x40;
        }
        conout(h,ch);                       /* output the character */
    }
}


/*
 * xauxout - Function 0x04 - auxiliary output
 */
long xauxout(WORD ch)
{
    return bconout(standard_device(2), ch);
}


/*
 * xprtout - Function 0x05 - printer output
 */
long xprtout(WORD ch)
{
    return bconout(standard_device(3), ch);
}


/*
 * getch - get character from device h
 *
 * @h - device handle
 */
static long getch(int h)
{
    TYPEAHEAD *bufptr;
    long temp;

    if ((h >= 1) && (h <= 2))
    {
        bufptr = buffer[h];
        if (bufptr->add > bufptr->remove)
        {
            temp = bufptr->glbkbchar[bufptr->remove++ & KBBUFMASK];
            if (bufptr->add == bufptr->remove)
                buflush(bufptr);
            return temp;
        }
    }

    return bconin(h);
}

long console_try_input(WORD device)
{
    return constat(device) ? getch(device) : EAGAIN;
}


/*
 * xrawcin - Function 0x07 - Raw console input with no special key handling
 */
long xrawcin(void)
{
    return getch(standard_device(0));
}


/*
 * conin - BDOS console input function
 */
long conin(int h)
{
    long ch;

    ch = getch(h);
    return conout(h,(unsigned char)ch) ? ch : EINTR;
}


/*
 * xconin - Function 0x01 - console input
 */
long xconin(void)
{
    int h;
    long ch;

    h = standard_device(0);
    if (!conbrk(h)) return EINTR;
    ch = conin(h);
    if (LOBYTE(ch) == ctrlc) {
        ksched_console_break();
        return EINTR;
    }

    return ch;
}


/*
 * xnecin - Function 0x08 - Console input without echo
 */
long xnecin(void)
{
    int h;
    long ch;

    h = standard_device(0);
    if (!conbrk(h)) return EINTR;
    ch = getch(h);
    if (LOBYTE(ch) == ctrlc) {
        ksched_console_break();
        return EINTR;
    }

    return ch;
}


/*
 * xauxin - Function 0x03 - Auxiliary input
 */
long xauxin(void)
{
    return bconin(standard_device(2));
}


/*
 * xrawio - Function 0x06 - Raw console I/O
 */
long xrawio(WORD parm)
{
    BOOL write = parm != 0xFF;
    FS_HANDLE handle;
    WORD bios;
    int device;

    if (fs_handle_lookup(write ? 1 : 0, &handle) != E_OK) return 0;
    bios = console_bios_access(&handle, write);
    if (!bios || bios == EACCDN) return bios;
    device = HXFORM(bios);
    if (parm == 0xFF)
        return constat(device) ? getch(device) : 0L;

    bconout(device, parm);
    return 0; /* dummy */
}


/*
 * xconws - Function 0x09 - Print line up to nul with tab expansion
 */
long xconws(char *p)
{
    prt_line(standard_device(1),p);
    return 0;
}


/*
 * prt_line - print line to stdout
 */
static void prt_line(int h, char *p)
{
    while (*p && tabout(h, (unsigned char)*p)) p++;
}


/*
 * read line with editing and bounds checking
 */

/* Two subroutines first */
static void newline(int h, int startcol)
{
    if (!conout(h,cr) || !conout(h,lf)) return;
    while (startcol > 0 && conout(h,' ')) startcol--;
}


/* backspace one character position */
/* col is the starting console column */
static int backsp(int h, char *cbuf, int retlen, int col)
{
    char ch;                    /* current character */
    int  i;
    char *p;                    /* character pointer */

    if (retlen)                 /* if buffer non-empty, decrease it by 1 */
        --retlen;
    i = retlen;
    p = cbuf;
    while(i--)                  /* calculate column position across entire char buffer */
    {
        ch = *p++;              /* get next char                */
        if (ch == tab)
        {
            col += 8;
            col &= ~7;          /* for tab, go to multiple of 8 */
        }
        else if ((unsigned char)ch < ' ')
            col += 2;           /* control chars put out 2 printable chars */
        else
            col += 1;
    }
    while (glbcolumn[h] > col)
    {
        if (!conout(h,bs) || !conout(h,' ') || !conout(h,bs)) break;
    }

    return retlen;
}


/*
 * xconrs - Function 0x0A - Read console string into buffer
 *
 * p - max length, return length, buffer space
 */
long xconrs(char *p)
{
    int count = cgets(standard_device(0),(unsigned char)p[0],&p[2]);

    if (count < 0) return count;
    p[1] = count;
    return 0;
}


/* h is special handle denoting device number */
int cgets(int h, int maxlen, char *buf)
{
    char ch;
    int i, stcol, retlen;

    stcol = glbcolumn[h];       /* set up starting column */
    for (retlen = 0; retlen < maxlen && !ksched_console_break_pending(); )
    {
        switch(ch = getch(h))
        {
        case cr:
        case lf:
            return conout(h,cr) ? retlen : EINTR;
        case bs:
        case rub:
            retlen = backsp(h,buf,retlen,stcol);
            break;
        case ctrlc:
            ksched_console_break();
            return EINTR;
        case ctrlx:
            do
            {
                retlen = backsp(h,buf,retlen,stcol);
            } while (retlen && !ksched_console_break_pending());
            break;
        case ctrlu:
            conout(h,'#');
            newline(h,stcol);
            retlen = 0;
            break;
        case ctrlr:
            conout(h,'#');
            newline(h,stcol);
            for (i = 0; i < retlen; i++)
                cookdout(h,(unsigned char)buf[i]);
            break;
        default:
            cookdout(h,(unsigned char)(buf[retlen++] = ch));
        }
    }
    return ksched_console_break_pending() ? EINTR : retlen;
}
