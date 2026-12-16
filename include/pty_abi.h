/* Unix98 PTY controls carried by GEMDOS Fcntl. GPL-2.0-or-later. */
#ifndef PTOS_PTY_ABI_H
#define PTOS_PTY_ABI_H

#include <stdint.h>

#define PTOS_TCGETS     0x5401
#define PTOS_TCSETS     0x5402
#define PTOS_TCSETSW    0x5403
#define PTOS_TCSETSF    0x5404
#define PTOS_TCSBRK     0x5409
#define PTOS_TCFLSH     0x540b
#define PTOS_TIOCSCTTY  0x540e
#define PTOS_TIOCGPGRP  0x540f
#define PTOS_TIOCSPGRP  0x5410
#define PTOS_TIOCGWINSZ 0x5413
#define PTOS_TIOCSWINSZ 0x5414
#define PTOS_TIOCNOTTY  0x5422
#define PTOS_TIOCGSID   0x5429
#define PTOS_TIOCGPTN   0x5430
#define PTOS_TIOCSPTLCK 0x5431
#define PTOS_TIOCGPTLCK 0x5439
#define PTOS_TIOCGPTINFO 0x5470

#define PTOS_PTY_MASTER 1u
#define PTOS_PTY_SLAVE_OPENED 2u /* Master only, sticky until the PTY is closed. */

#define PTOS_TCIFLUSH  0
#define PTOS_TCOFLUSH  1
#define PTOS_TCIOFLUSH 2

#define PTOS_PTY_INLCR  0x0040
#define PTOS_PTY_IGNCR  0x0080
#define PTOS_PTY_ICRNL  0x0100
#define PTOS_PTY_OPOST  0x0001
#define PTOS_PTY_ONLCR  0x0004
#define PTOS_PTY_ISIG   0x0001
#define PTOS_PTY_ICANON 0x0002
#define PTOS_PTY_ECHO   0x0008
#define PTOS_PTY_ECHOE  0x0010
#define PTOS_PTY_ECHOK  0x0020
#define PTOS_PTY_ECHONL 0x0040
#define PTOS_PTY_NOFLSH 0x0080
#define PTOS_PTY_TOSTOP 0x0100

enum {
    PTOS_PTY_VINTR = 0,
    PTOS_PTY_VQUIT = 1,
    PTOS_PTY_VERASE = 2,
    PTOS_PTY_VKILL = 3,
    PTOS_PTY_VEOF = 4,
    PTOS_PTY_VTIME = 5,
    PTOS_PTY_VMIN = 6,
    PTOS_PTY_VSUSP = 10,
    PTOS_PTY_VEOL = 11,
    PTOS_PTY_NCCS = 19
};

struct ptos_termios {
    uint32_t iflag, oflag, cflag, lflag;
    uint8_t line;
    uint8_t cc[PTOS_PTY_NCCS];
};

struct ptos_winsize {
    uint16_t rows, cols, xpixel, ypixel;
};

struct ptos_pty_info {
    uint32_t number;
    uint32_t flags;
};

#endif
