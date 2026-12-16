/* Native GEMDOS job-control ABI. GPL-2.0-or-later. */
#ifndef PTOS_JOB_CONTROL_H
#define PTOS_JOB_CONTROL_H

#define GEMDOS_PGETPGRP 0x10d
#define GEMDOS_PSETPGRP 0x10e
#define GEMDOS_PJOBCONTROL 0x1c5

/* Pjobcontrol takes three WORDs on m68k (operation, PID, group). */
#define PTOS_JOB_GETSID  0
#define PTOS_JOB_SETSID  1
#define PTOS_JOB_GETPGID 2
#define PTOS_JOB_SETPGID 3

/* Terminal job-control requests carried by GEMDOS Fcntl. */
#define PTOS_TIOCGPGRP 0x540f
#define PTOS_TIOCSPGRP 0x5410
#define PTOS_TIOCGSID  0x5429

#define PTOS_WAIT_NOHANG    1
#define PTOS_WAIT_UNTRACED  2
#define PTOS_WAIT_CONTINUED 4
/* Status is the low WORD of Pwaitpid's PID/status result. */
#define PTOS_WAIT_STOPPED(sig) (((sig) << 8) | 0x7f)
#define PTOS_WAIT_RESUMED 0xffff

#endif
