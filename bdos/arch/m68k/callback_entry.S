/* Relocation-free user bridges. Copied into the protected callback page. */
#include "asmdefs.h"
#include "user_callback.h"

        .section .rodata
        .balign 2
        .globl C_SYM(m68k_callback_finish)
        .globl C_SYM(m68k_callback_finish_after)
        .globl C_SYM(m68k_callback_finish_end)
C_SYM(m68k_callback_finish):
        move.l  d0,d3
        swap    d3
        move.w  d1,d3                    // classic motion result is D0.w/D1.w
        move.l  4(sp),d2                 // token below the optional timer word
        moveq   #USER_CALLBACK_RETURN,d1
        move.l  #USER_CALLBACK_M68K_SELECTOR,d0
        trap    #2
C_SYM(m68k_callback_finish_after):
        illegal
C_SYM(m68k_callback_finish_end):

        .globl C_SYM(m68k_callback_chain)
        .globl C_SYM(m68k_callback_chain_index)
        .globl C_SYM(m68k_callback_chain_after)
        .globl C_SYM(m68k_callback_chain_end)
C_SYM(m68k_callback_chain):
        movem.l d2-d4,-(sp)              // first caller stack argument now at 16(sp)
        move.l  d1,d4
        move.l  d0,d3
C_SYM(m68k_callback_chain_index):
        moveq   #0,d2                    // immediate patched to the capability number
        moveq   #USER_CALLBACK_CHAIN,d1
        move.l  #USER_CALLBACK_M68K_SELECTOR,d0
        trap    #2
C_SYM(m68k_callback_chain_after):
        move.w  d0,d1
        swap    d0
        movem.l (sp)+,d2-d4
        rts
C_SYM(m68k_callback_chain_end):
