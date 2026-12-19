/*
 *  initinfo.c - Info screen at startup
 *
 * Copyright (C) 2001-2022 by Authors:
 *
 * Authors:
 *  MAD     Martin Doering
 *  PES     Petr Stehlik
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */



/*
 * Well, this can be made nicer later, if we have much time... :-)
 */

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#if CONF_WITH_PROCESS_ASPACES
#include "pmem32.h"
#endif
#include "nls.h"
#include "bios.h"
#include "ikbd.h"
#include "asm.h"
#include "string.h"
#include "blkdev.h"     /* for BLKDEVNUM */
#include "font.h"
#include "tosvars.h"
#include "rootfs.h"
#include "volumefs.h"
#include "machine.h"
#include "processor.h"
#include "xbiosbind.h"
#include "biosext.h"
#include "version.h"
#include "console_state.h"

#include "initinfo.h"
#include "conout.h"
#include "../bdos/bdosstub.h"
#ifdef MACHINE_PC_X86_64
#include "pmem.h"
#endif

/* Screen width, in characters, as signed value */
#define SCREEN_WIDTH ((WORD)bios_console.last_column + 1)

#if FULL_INITINFO

#include "boot_logo.h"

#define ESC_ASCII   0x1b
#define DEL_ASCII   0x7f

#define INFO_LENGTH 40      /* width of info lines (must fit in low-rez) */
#define COMPACT_LOGO_ROWS 6 /* console rows reserved for the compact logo */

/*
 * number of lines printed by initinfo() apart from the logo, used to centre
 * the screen vertically; see initinfo() for the breakdown.  Lines that are
 * only printed in specific cases are added to initinfo_height there.
 */
#define INITINFO_BASE_HEIGHT 14

/* allowed values for Mxalloc mode: (defined in mem.h) */
#define MX_STRAM 0
#define MX_TTRAM 1

/*==== External declarations ==============================================*/

#if CONF_WITH_ALT_RAM
extern LONG total_alt_ram(void); /* in bdos/umem.c */
#endif

/* Print n spaces */
static void print_spaces(WORD n)
{
    WORD i;

    for (i = 0; i < n; i++)
        cprintf(" ");
}

static WORD left_margin;

/*
 * set_margin - Set
 */

static void set_margin(void)
{
    cprintf("\r");              /* goto left side */
    print_spaces(left_margin);
}

/*
 * display a separator line
 */
static void set_line(void)
{
    WORD celx;

    set_margin();

    /* count for columns */
    for (celx = 0; celx < INFO_LENGTH; celx++)
        cprintf("_");

    cprintf("\r\n\r\n");    /* followed by blank line */
}


#if !CONF_WITH_PT_LOGIN
/*
 * display a message followed by cr/lf
 */
static void display_message(const char *s)
{
    set_margin();
    cprintf("%s", s);
    cprintf("\r\n");
}
#endif


/*
 * display a message in inverse video, with optional cr/lf
 */
static void display_inverse(const char *s,BOOL crlf)
{
    WORD len = strlen(s);
    WORD left = (INFO_LENGTH - len) / 2;
    WORD right = INFO_LENGTH - (left + len);

    set_margin();

    cprintf("\033p");
    print_spaces(left);
    cprintf("%s", s);
    print_spaces(right);
    cprintf("\033q");

    if (crlf)
        cprintf("\r\n");
}


static void pair_start(const char *left)
{
    int n;
    set_margin();
    n = cprintf("%s", left) + 2;    /* allow for following cprintf() */
    cprintf(": ");
    while(n++ < INFO_LENGTH/2)
        cprintf(" ");
    cprintf("\033b!");
}

static void pair_end(void)
{
    cprintf("\033b/ \r\n");
}

/*
 * cprint_asctime shows boot date and time in YYYY/MM/DD HH:MM:SS format
 */

static void cprint_asctime(void)
{
    int years, months, days;
    int hours, minutes, seconds;
    BOOL bad_clock = FALSE;
    ULONG system_time = Gettime();

    seconds = (system_time & 0x1F) * 2;
    system_time >>= 5;

    /*
     * if the system time is not later than the default date/time, it is
     * invalid (the default date/time is 00:00 on the build date).
     *
     * note: if we do not have an RTC and are therefore using the IKBD
     * clock, and if we found it to be invalid (see clock_init() in
     * clock.c), we will have set the clock to the default date/time.
     * it could now be a second or two later, so if we included seconds
     * when comparing the clock to the default date/time, we would not
     * detect a bad clock.  therefore we ignore the seconds.
     */
    if (system_time <= (DEFAULT_DATETIME>>5))
        bad_clock = TRUE;

    minutes = system_time & 0x3F;
    system_time >>= 6;
    hours = system_time & 0x1F;
    system_time >>= 5;
    days = system_time & 0x1F;
    system_time >>= 5;
    months = (system_time & 0x0F);
    system_time >>= 4;
    years = (system_time & 0x7F) + 1980;

    /*
     * if the date/time is invalid, show it in inverse video
     */
    if (bad_clock)
        cprintf("\033p");
    cprintf("%04d/%02d/%02d %02d:%02d:%02d", years, months, days, hours, minutes, seconds);
    if (bad_clock)
        cprintf("\033q");
}

/*
 * Display the selectable system volumes, with the override highlighted.
 */
static BOOL root_choice(int drive)
{
    return drive >= 0 && drive < BLKDEVNUM && drive != ROOTFS_DRIVE &&
           drive != VOLUMEFS_DRIVE && blkdev_avail(drive);
}

static void cprint_devices(WORD dev)
{
    int i;

    cprintf("\033k\033j");  /* restore, then resave, current cursor posn */

    pair_start(_("GEMDOS drives"));

    for (i = 0; i < BLKDEVNUM; i++) {
        if (root_choice(i)) {
            if (i == dev)
                cprintf("\033p");
            cprintf("%c",'A'+i);
            if (i == dev)
                cprintf("\033q");
        }
    }

    pair_end();
}

/*
 * display a size in bytes with best multiple unit
 */
static void cprintf_bytesize(ULONG bytes)
{
    const char *unit;
    ULONG value;

    if (bytes % (1024UL * 1024UL) == 0) {
        unit = _("MB");
        value = bytes / (1024UL * 1024UL);
    }
    else {
        unit = _("KB");
        value = bytes / 1024UL;
    }

    cprintf("%lu %s", (unsigned long)value, unit);
}

/*
 * initinfo - Show initial configuration at startup
 *
 * Returns a system root override, or -1 to use the boot configuration.
 */
WORD initinfo(ULONG *pshiftbits)
{
    int screen_height = bios_console.last_row + 1;
    /*
     * The lines that are always printed: the logo, two separators of two
     * lines each, six 'pair' lines, two messages, a blank line, and the
     * final inverse line.  Define ENABLE_KDEBUG to check the total.
     */
    int initinfo_height = INITINFO_BASE_HEIGHT;
    int logo_rows = COMPACT_LOGO_ROWS;
    const UBYTE *logo = compact_boot_logo;
    UWORD logo_width = COMPACT_BOOT_LOGO_WIDTH_BYTES;
    UWORD logo_height = COMPACT_BOOT_LOGO_HEIGHT;
    int top_margin;
    UWORD logo_row;
#ifdef ENABLE_KDEBUG
    int actual_initinfo_height;
#endif
    int i;
    WORD olddev, dev = -1;
#if !defined(MACHINE_PC_X86_64) && !CONF_WITH_PROCESS_ASPACES
    long stramsize = (long)phystop;
#endif
#if CONF_WITH_ALT_RAM
    long altramsize = total_alt_ram();
#endif
#if !CONF_WITH_PT_LOGIN
    LONG hdd_available = blkdev_avail(HARDDISK_BOOTDEV);
#endif
    ULONG shiftbits;

    /* clear startup message */
    cprintf("\033E");

    /*
     * If additional info lines are going to be printed in specific cases,
     * then initinfo_height must be adjusted in the same way here.
     */
#if CONF_WITH_CLI && !CONF_WITH_PT_LOGIN
    initinfo_height += 1;
#endif
#if CONF_WITH_ALT_RAM
    if (altramsize > 0)
        initinfo_height += 1;
#endif
#if CONF_WITH_PT_LOGIN
    initinfo_height -= 2;
#else
    if (hdd_available)
        initinfo_height += 1;
#endif

    /* Keep the proportional logo full-size when the boot text also fits. */
    if (v_bas_ad && bios_console.cell_height && SCREEN_WIDTH >= BOOT_LOGO_WIDTH_BYTES) {
        int full_logo_rows = (BOOT_LOGO_HEIGHT + bios_console.cell_height - 1) /
                            bios_console.cell_height;

        if (full_logo_rows + initinfo_height <= screen_height) {
            logo = boot_logo;
            logo_width = BOOT_LOGO_WIDTH_BYTES;
            logo_height = BOOT_LOGO_HEIGHT;
            logo_rows = full_logo_rows;
        }
    }
    initinfo_height += logo_rows;

    /* Center the initinfo screen vertically */
    top_margin = (screen_height - initinfo_height) / 2;
    KDEBUG(("screen_height = %d, initinfo_height = %d, top_margin = %d\n",
        screen_height, initinfo_height, top_margin));
    for (i = 0; i < top_margin; i++)
        cprintf("\r\n");

    /* Advance both consoles with blank lines, then paint only the screen. */
    logo_row = bios_console.row;
    for (i = 0; i < logo_rows; i++)
        cprintf("\n");
    if (bios_console.row == logo_row + logo_rows)
        console_draw_bitmap(logo, logo_width, logo_height, logo_row, logo_rows);

    /* adjust margins for remaining messages to allow more space for translations */
    left_margin = (SCREEN_WIDTH-INFO_LENGTH) / 2;

    /* Print separator followed by blank line */
    set_line();

    pair_start(_("ptOS Version")); cprintf("%s", version); pair_end();

    pair_start(_("CPU type"));
#ifdef __mcoldfire__
    cprintf("ColdFire V4e");
#elif defined(__arm__) || defined(__aarch64__) || defined(__x86_64__)
    cprintf("%s", mcpu_name);
#else
# if CONF_WITH_APOLLO_68080
    if (is_apollo_68080)
        cprintf("Apollo 68080");
    else
# endif
        cprintf("M680%02ld", mcpu);
#endif
    pair_end();

    pair_start(_("Machine")); cprintf("%s", machine_name()); pair_end();
#ifdef MACHINE_PC_X86_64
    /*
     * phystop is only the 2 MiB kernel pool here, and a 64-bit pointer
     * that does not fit a long on all targets; report what the physical
     * memory allocator has free instead.
     */
    pair_start(_("Free RAM")); cprintf("%lu %s", (unsigned long)(pmem_free_bytes() >> 20), _("MB")); pair_end();
#elif CONF_WITH_PROCESS_ASPACES
    /* the memory of the processes is pages, not the pool that phystop ends */
    pair_start(_("Free RAM")); cprintf("%lu %s", (unsigned long)(pmem32_free_bytes() >> 20), _("MB")); pair_end();
#else
    pair_start("ST-RAM"); cprintf_bytesize(stramsize); pair_end();
#endif

#if CONF_WITH_ALT_RAM
    if (altramsize > 0) {
        pair_start("Alt-RAM"); cprintf_bytesize(altramsize); pair_end();
    }
#endif

    cprintf("\033j");       /* save current cursor position */
    cprint_devices(dev);

    pair_start(_("Boot time")); cprint_asctime(); pair_end();

    /* Print separator followed by blank line */
    set_line();

#if !CONF_WITH_PT_LOGIN
    display_message(_("Hold <Control> to skip AUTO/ACC"));
    if (hdd_available) {
        display_message(_("Hold <Alternate> to skip HDD boot"));
    }
    display_message(_("Press key 'X' to use X: as root"));
#if CONF_WITH_CLI
    display_message(_("Press <Esc> to run an early console"));
#endif
#endif
    cprintf("\r\n");

    /* centre 'hold shift' message in all languages */
    display_inverse(_("Hold <Shift> to pause this screen"),0);

#ifdef ENABLE_KDEBUG
    /* We need +1 because the previous line is not ended with CRLF */
    actual_initinfo_height = bios_console.row + 1 - top_margin;
    if (actual_initinfo_height == initinfo_height)
        KDEBUG(("initinfo_height is correct\n"));
    else
        KDEBUG(("Warning: initinfo_height = %d, should be %d.\n",
            initinfo_height, actual_initinfo_height));
#endif

    /*
     * pause for a short while, or longer if:
     *  . a Shift key is held down, or
     *  . the user selects an alternate system root
     *
     * if the user reboots using Ctrl+Alt+Shift+Delete,
     * and keeps the keys pressed for too long, we might see a
     * spurious Del key press, and ignore it.
     */
    while (1)
    {
        /* Wait until timeout or keypress */
        long end = hz_200 + INITINFO_DURATION * 200UL;
        MAYBE_UNUSED(end);

        olddev = dev;

        do
        {
            shiftbits = kbshift(-1);

            /* If Shift, Control, Alt or normal key is pressed, stop waiting */
            if ((shiftbits & MODE_SCA) || bconstat2())
                break;

#if USE_STOP_INSN_TO_FREE_HOST_CPU
            stop_until_interrupt();
#endif
        }
        while (hz_200 < end);

        /* Wait while Shift is pressed, and normal key is not pressed */
        while ((shiftbits & MODE_SHIFT) && !bconstat2())
        {
#if USE_STOP_INSN_TO_FREE_HOST_CPU
            stop_until_interrupt();
#endif
            shiftbits = kbshift(-1);
        }

        /* if a non-modifier key was pressed, examine it */
        if (bconstat2()) {
#if CONF_WITH_PT_LOGIN
            (void)bconin2();
#else
            int c = LOBYTE(bconin2());

            c = toupper(c);
#if CONF_WITH_CLI
            if (c == 0x1b) {
                bootflags |= BOOTFLAG_EARLY_CLI;
            } else
#endif
            {
                c -= 'A';
                if (c == ROOTFS_DRIVE || c == VOLUMEFS_DRIVE)
                    continue;
                if (root_choice(c))
                    dev = c;
            }
#endif
        }
        if (dev == olddev)
            break;
        /*
         * The user has changed the root override. Highlight it before exiting.
         */
        cprint_devices(dev);
    }

    /*
     * on exit, restore (pop) cursor position (neatness), then
     * clear screen so that subsequent text displays are clean
     */
#if CONF_SERIAL_CONSOLE_ANSI
    /* FIXME: Quick fix until save/restore cursor works with CONF_SERIAL_CONSOLE_ANSI */
    cprintf("\r\n\r\n");
#else
    cprintf("\033k\033E");
#endif

    *pshiftbits = shiftbits;
    return dev;
}


#else    /* FULL_INITINFO */


WORD initinfo(ULONG *pshiftbits)
{
    /* we already displayed a startup message */

    *pshiftbits = kbshift(-1);
    return -1;
}


#endif   /* FULL_INITINFO */


void display_startup_msg(void)
{
    cprintf("ptOS Version %s\r\n", version);
}
