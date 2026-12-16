/*
 * EmuCON2 header
 *
 * Copyright (C) 2013-2022 The EmuTOS development team
 *
 * Authors:
 *  RFB    Roger Burrows
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
 /* config.h */
 #define CONF_ATARI_HARDWARE    1
 #define CONF_WITH_TT_SHIFTER   1
 /* the kernel's CONF_WITH_NATIVE_ABI (Kconfig.machine): everything but m68k */
 #if defined(__arm__) || defined(__x86_64__)
  #define CONF_WITH_NATIVE_ABI  1
 #else
  #define CONF_WITH_NATIVE_ABI  0
 #endif
 #define MAXPATHLEN      256
 #define BLKDEVNUM       26
 /* a native-ABI program cannot read the system variables or the cookie
    jar, or call Supexec(): it asks Ssystem() (x86-64 x32, ARM), and so does
    an m68k program built for a pTOS kernel (CLI_FORCE_SSYSTEM, from the Makefile) */
 #if defined(__arm__) || defined(__x86_64__) || defined(CLI_FORCE_SSYSTEM)
  #define CLI_USE_SSYSTEM       1
  #include <mint/mintbind.h>    /* Ssystem() */
 #endif
 /* sysconf.h */
 #define DRIVESEP       ':'
 #define PATHSEP        '\\'
 /* nls.h: English only, or (CLI_NLS) the translations of cli/ are in the
    program and the language comes from the LANG variable of the
    environment (cmdnls.c) */
 #ifdef CLI_NLS
  #define NLS_MSGID_FLAG 0xc0000000UL   /* ids are 'flag | n'; a pointer never has both bits */
  #define _(a) etos_gettext((unsigned long)(a))
  #define N_(a) ((char *)((unsigned long)(a) | NLS_MSGID_FLAG))
  #define gettext(a) etos_gettext((unsigned long)(a))
  const char *etos_gettext(unsigned long msgid);
  void nls_set_lang_env(const char *value);
 #else
  #define _(a) a
  #define N_(a) a
  #define gettext(a) a
 #endif
 typedef unsigned char   UBYTE;
 typedef short int       WORD;
 typedef unsigned short  UWORD;
 typedef long            LONG;
 typedef unsigned long   ULONG;
 typedef void            (*PFVOID)(void);
 typedef void            PRG_ENTRY(void);
 #define MAXPATHLEN      256
 #define BLKDEVNUM       26
 #define LOWORD(x) ((UWORD)(ULONG)(x))
 #define HIWORD(x) ((UWORD)((ULONG)(x) >> 16))
 #define LOBYTE(x) ((UBYTE)(UWORD)(x))
 #define HIBYTE(x) ((UBYTE)((UWORD)(x) >> 8))
 #define TRUE    (1)
 #define FALSE   (0)
 #define RESTRICT __restrict__
 /* the m68k standalone build only ever targets real Atari hardware;
    the ARM standalone build only ever targets pTOS's own raspi/virt-arm
    ports and the x86-64 one, which have no Atari-style video hardware
    to switch resolution on -- Getrez()/Setscreen() are a no-op there (see bios/screen.c's
    CONF_WITH_ATARI_VIDEO fallback), so exposing MODE's resolution
    switching would just look broken rather than doing anything real.
    The same goes for the m68k build for a kernel that gives every process
    an address space of its own (CLI_FORCE_SSYSTEM, below), which runs on
    the virt machine. */
 #if defined(__arm__) || defined(X32_USERLAND) || defined(CLI_FORCE_SSYSTEM)
  #define CLI_WITH_RESOLUTION    0
  #define CLI_WITH_TT_RESOLUTION 0
 #else
  #define CLI_WITH_RESOLUTION    1
  #define CLI_WITH_TT_RESOLUTION 1
 #endif
 /* normally from portab.h, which this build doesn't include */
 #define FALLTHROUGH do { } while (0)

#ifndef CLI_VECTOR_EXEC
#define CLI_VECTOR_EXEC 0
#endif


/*
 * system calls
 *
 * The standalone build (emucon2.tos) is linked against pt/libc, whose
 * <mint/osbind.h> already provides every GEMDOS/BIOS/XBIOS call below
 * under these exact names -- no local trap wrappers needed. The ROM
 * build uses the shared portable dispatchers that already work on both
 * m68k and ARM.
 */
#include <mint/osbind.h>
#include <string.h>     /* strlen(), strcpy(), memcpy(), memset(), strncasecmp() */
#include <ctype.h>      /* toupper() */
#include <stdio.h>      /* sprintf() */

/* EmuTOS/pTOS extends the standard 3-argument XBIOS Setscreen (opcode 5)
 * with a 4th word argument that sets the font height in the same call
 * (see xbios_v_llww() in include/xbiosbind.h, used by the ROM build
 * below); pt/libc's <mint/osbind.h> only knows the standard,
 * 3-argument form. */
#undef Setscreen
#define Setscreen(lscrn,pscrn,rez,height) \
    ((void)trap_14_wllww((short)(0x05),(long)(lscrn),(long)(pscrn), \
                          (short)(rez),(short)(height)))



#define CLI_ARM_BUILTIN_EXEC 0

#define CLI_VECTOR_ARGUMENTS (CLI_VECTOR_EXEC || CLI_ARM_BUILTIN_EXEC)

/*
 * program parameters
 */
#define CMDLINELEN      128     /* allow for length char etc */
#define MAXCMDLINE      125     /* the most amount of real data allowed */

#define IOBUFSIZE       16384L  /* buffer size */

#define MAX_LINE_SIZE   200L    /* command buffer including its terminating NUL */
#define HISTORY_SIZE    10      /* number of lines of history */
#define MAX_ARGS        30      /* maximum number of args we can parse */

#define LOCAL           static  /* comment out for testing */
#define PRIVATE         static  /* comment out for testing */

/*
 * date/time display format stuff
 */
#define _IDT_COOKIE     0x5f494454      /* '_IDT' */
#define _IDT_MDY        0               /* date format: month-day-year */
#define _IDT_DMY        1               /*              day-month-year */
#define _IDT_YMD        2               /*              year-month-day */
#define _IDT_YDM        3               /*              year-day-month */
#define _IDT_12H        0               /* time format: 12-hour */
#define _IDT_24H        1               /*              24-hour */

#define DEFAULT_DT_SEPARATOR    '/'
#define DEFAULT_DT_FORMAT   ((_IDT_12H<<12) + (_IDT_YMD<<8) + DEFAULT_DT_SEPARATOR)

/*
 * video stuff
 */
#define _VDO_COOKIE     0x5f56444fL     /* '_VDO' */
#define _VDO_ST         0x00000000L     /* ST */
#define _VDO_TT         0x00020000L     /* TT */
#define _VDO_VIDEL      0x00030000L     /* Falcon videl */
/* pt/libc's <mint/ostruct.h> has these too, with the values of the screen
 * mode word; the ones here are those of Getrez() */
#undef ST_LOW
#undef ST_MEDIUM
#undef ST_HIGH
#undef TT_MEDIUM
#undef TT_HIGH
#undef TT_LOW
#define ST_LOW          0               /* from Getrez() */
#define ST_MEDIUM       1
#define ST_HIGH         2
#define TT_MEDIUM       4
#define TT_HIGH         6
#define TT_LOW          7
#define BLACK           0x0000          /* for Setcolor() */

/*
 *  typedefs
 */
typedef struct {
    char    d_reserved[21];
    char    d_attrib;
    WORD    d_time;
    WORD    d_date;
    LONG    d_length;
    char    d_fname[14];
} DTA;

/* Type of function run by execute() */
typedef LONG FUNC(WORD argc,char **argv);

/*
 *  return codes from get_next_arg()
 */
#define ARG_NORMAL      1
#define NO_MORE_ARGS    0
#define QUOTING_ERROR   -1

/*
 *  manifest constants
 */
#define EFILNF          -33
#define EPTHNF          -34
#define ENHNDL          -35
#define EACCDN          -36
#define ENSMEM          -39
#define EDRIVE          -46
#define ENMFIL          -49
                                /* additional emucon-only error codes */
#define USER_BREAK      -100        /* user interrupted long output */
#define NOT_DIRECTORY   -101        /* path points to a file */
#define DISK_FULL       -102
#define CMDLINE_LENGTH  -103
#define DIR_NOT_EMPTY   -104        /* translated from EACCDN for folders */
#define CANT_DELETE     -105        /* translated from EACCDN for files */
#define CHANGE_RES      -125        /* returned by mode command */
#define INVALID_PARAM   -126        /* for builtin commands */
#define WRONG_NUM_ARGS  -127        /* for builtin commands */

#define ESC             0x1b
#define DBLQUOTE        0x22

#define CTL_C           ('C'-0x40)
#define CTL_Q           ('Q'-0x40)
#define CTL_S           ('S'-0x40)
/* Paged commands that inspect only the low byte treat console EOF as cancel. */
#define EMUCON_CONSOLE_CLOSED (0x100L | CTL_C)
#define LINE_INPUT_CLOSED (-2)

#define blank_line()    escape('l')
#define clear_screen()  escape('E')
#define cursor_left()   escape('D')
#define cursor_right()  escape('C')
#define enable_cursor() escape('e')
#ifdef CLI_USE_SSYSTEM
LONG emucon_editor_mode(void);
LONG emucon_command_mode(void);
LONG emucon_console_in(void);
LONG emucon_console_status(void);
void emucon_console_out(UBYTE byte);
#define conin()         emucon_console_in()
#define constat()       emucon_console_status()
#define conout(c)       emucon_console_out((UBYTE)(c))
#else
#define conin()         Bconin(2)
#define constat()       Bconstat(2)
#define emucon_editor_mode() 0L
#define emucon_command_mode() 0L
#define conout(c)       Bconout(2,(unsigned char)(c))
#endif

#define LOOKUP_EXIT     (FUNC *)-1L     /* special return values from lookup_builtin() */
#define LOOKUP_ARGS     (FUNC *)-2L

/*
 *  global variables
 */
extern LONG idt_value;
extern UWORD screen_cols, screen_rows;
extern WORD current_res, requested_res;
extern WORD linewrap;
extern WORD nflops_copy;
extern DTA *dta;
extern LONG redir_handle;
extern char user_path[MAXPATHLEN];     /* from PATH command */
extern WORD current_res, requested_res;
#if CLI_VECTOR_EXEC
extern char **environ;
#else
extern char *environment;              /* environment for classic command tails */
#endif

/*
 *  function prototypes
 */
/* cmdmain.c */
int valid_res(WORD res);

/* cmdedit.c */
WORD init_cmdedit(void);
void init_screen(void);
void insert_char(char *line,WORD pos,WORD len,char c);
WORD read_line(char *line);
void save_history(const char *line);
void term_cmdedit(void);

/* cmdexec.c */
LONG exec_program(WORD argc,char **argv,char *redir_name);

/* cmdint.c */
LONG get_path(char *buf,WORD drive);
LONG (*lookup_builtin(WORD argc,char **argv))(WORD,char **);

/* cmdparse.c */
WORD parse_line(char *line,char **argv,char *redir_name);

/* cmdutil.c */
void convulong(char *buf,ULONG n,WORD width,char filler);
WORD decode_date_time(char *s,UWORD date,UWORD time);
void errmsg(LONG rc);
void escape(char c);
WORD getcookie(LONG cookie,LONG *pvalue);
WORD getword(char *buf);
WORD get_path_component(const char **pp,char *dest);
WORD has_wildcard(const char *name);
void message(const char *msg);
void messagenl(const char *msg);
const char *program_extension(const DTA *dta);
WORD strequal(const char *s1,const char *s2);
char *strlower(char *str);
char *strupper(char *str);

/* cmdasm.S (m68k) or cmdgetwh.c (ARM) */
ULONG getwh(void);
WORD getht(void);
