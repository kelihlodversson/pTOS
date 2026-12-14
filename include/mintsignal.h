#ifndef PTOS_MINTSIGNAL_H
#define PTOS_MINTSIGNAL_H

#define GEMDOS_PKILL        0x111
#define GEMDOS_PSIGNAL      0x112
#define GEMDOS_PSIGBLOCK    0x116
#define GEMDOS_PSIGSETMASK  0x117
#define GEMDOS_PSIGRETURN   0x11a
#define GEMDOS_TALARM       0x120
#define GEMDOS_PAUSE        0x121
#define GEMDOS_PSIGPENDING  0x123
#define GEMDOS_PSIGPAUSE    0x136
#define GEMDOS_PSIGACTION   0x137
#define GEMDOS_TMALARM      0x13d
#define GEMDOS_TSETITIMER   0x149

#define MINT_ITIMER_REAL    0

#define MINT_NSIG       32
#define MINT_SIGNULL     0
#define MINT_SIGHUP      1
#define MINT_SIGINT      2
#define MINT_SIGQUIT     3
#define MINT_SIGILL      4
#define MINT_SIGTRAP     5
#define MINT_SIGABRT     6
#define MINT_SIGPRIV     7
#define MINT_SIGFPE      8
#define MINT_SIGKILL     9
#define MINT_SIGBUS      10
#define MINT_SIGSEGV     11
#define MINT_SIGSYS      12
#define MINT_SIGPIPE     13
#define MINT_SIGALRM     14
#define MINT_SIGTERM     15
#define MINT_SIGURG      16
#define MINT_SIGSTOP     17
#define MINT_SIGTSTP     18
#define MINT_SIGCONT     19
#define MINT_SIGCHLD     20
#define MINT_SIGTTIN     21
#define MINT_SIGTTOU     22
#define MINT_SIGIO       23
#define MINT_SIGXCPU     24
#define MINT_SIGXFSZ     25
#define MINT_SIGVTALRM   26
#define MINT_SIGPROF     27
#define MINT_SIGWINCH    28
#define MINT_SIGUSR1     29
#define MINT_SIGUSR2     30
#define MINT_SIGPWR      31

#define MINT_SIG_DFL 0
#define MINT_SIG_IGN 1

#define MINT_SA_NOCLDSTOP 0x0001
#define MINT_SA_NODEFER   0x0010
#define MINT_SA_RESETHAND 0x8000

#ifndef __ASSEMBLER__
#include <stdint.h>

/* Psigaction wire layout on m68k, ARM and x32. */
typedef struct {
    uint32_t handler; /* 32-bit user address or MINT_SIG_DFL / MINT_SIG_IGN */
    uint32_t mask;
    uint16_t flags;
} __attribute__((packed)) MINT_SIGACTION;
typedef char MINT_SIGACTION_ABI_SIZE[sizeof(MINT_SIGACTION) == 10 ? 1 : -1];
#endif

#endif
