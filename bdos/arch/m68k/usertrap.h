/* Software USP/GPR save followed by the common hardware frame prefix. */
#ifndef M68K_USERTRAP_H
#define M68K_USERTRAP_H
#include "portab.h"
#include <stddef.h>

typedef struct {
    ULONG usp, d[8], a[7];
    UWORD sr;
    ULONG pc;
    UWORD format;
} PACKED SYSCALL_M68K_FRAME;
typedef char m68k_trap_layout[(sizeof(SYSCALL_M68K_FRAME) == 72 &&
    offsetof(SYSCALL_M68K_FRAME, sr) == 64 && offsetof(SYSCALL_M68K_FRAME, pc) == 66 &&
    offsetof(SYSCALL_M68K_FRAME, format) == 70) ? 1 : -1];

long m68k_osif(short *pw, BOOL *missing);
BOOL m68k_user_trap(SYSCALL_M68K_FRAME *frame);
void m68k_trap_miss(SYSCALL_M68K_FRAME *frame, UWORD trap, LONG ordinary);
BOOL m68k_virtual_super_trap(SYSCALL_M68K_FRAME *frame, UWORD trap);
void m68k_user_biosxbios(SYSCALL_M68K_FRAME *frame, UWORD trap);
#endif
