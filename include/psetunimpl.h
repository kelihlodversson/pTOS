/* Native m68k MMU GEMDOS trap registration ABI. */
#ifndef PTOS_PSETUNIMPL_H
#define PTOS_PSETUNIMPL_H
#define GEMDOS_PSETUNIMPL 0x195
#define PTOS_TRAP_FIRST   0x00
#define PTOS_TRAP_LAST    0x0f
#define PTOS_LINE_A_FIRST 0xa0
#define PTOS_LINE_A_LAST  0xaf
#define PTOS_LINE_F_FIRST 0xf0
#define PTOS_LINE_F_LAST  0xff
#define PTOS_TRAP_VIRTUAL_SUPER 0x100
#if defined(__m68k__) && !defined(__ASSEMBLER__)
typedef void (*ptos_trap_handler)(void);

/* The return value is the previous raw entry address, zero, or a negative
 * GEMDOS error. Handlers use the trap ABI documented in doc/psetunimpl.txt. */
static __inline__ ptos_trap_handler Psetunimpl(unsigned long trap_class, ptos_trap_handler handler)
{
    register long result __asm__("d0");
    __asm__ volatile ("move.l %2,-(%%sp)\n\t"
                      "move.l %1,-(%%sp)\n\t"
                      "move.w %3,-(%%sp)\n\t"
                      "trap #1\n\tlea 10(%%sp),%%sp"
                      : "=d"(result)
                      : "r"(trap_class), "r"(handler), "i"(GEMDOS_PSETUNIMPL)
                      : "cc", "memory");
    return (ptos_trap_handler)result;
}
#endif
#endif
