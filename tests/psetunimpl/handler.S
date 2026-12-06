/* The raw trap handler has a continuation at (sp), then packed trap words.
 * The test harness itself uses the standard m68k userspace C ABI. */
#define JOIN1(a,b) a##b
#define JOIN(a,b) JOIN1(a,b)
#define C(x) JOIN(__USER_LABEL_PREFIX__,x)

        .text
        .even
        .globl C(probe_handler)
C(probe_handler):
        cmpi.w  #0x7ffe,4(%sp)
        bne.s   other
        cmpi.l  #0x12345678,6(%sp)
        bne.s   bad
        cmpi.l  #0x13572468,%d0
        bne.s   bad
        cmpi.l  #0x76543210,%d1
        bne.s   bad
        cmpa.l  (%sp),%a0
        bne.s   bad
        /* An ordinary implemented syscall and a nested miss. */
        move.w  #0x10b,-(%sp)
        trap    #1
        addq.l  #2,%sp
        tst.l   %d0
        ble.s   bad
        move.w  #0x7ffd,-(%sp)
        trap    #1
        addq.l  #2,%sp
        cmpi.l  #42,%d0
        bne.s   bad
        moveq   #75,%d0
        rts
other:
        cmpi.w  #0x7ffc,4(%sp)
        bne.s   check_exit
        /* The caller supplied a child PID. Wait from inside the handler. */
        move.w  6(%sp),%d0
        clr.l   -(%sp)
        clr.w   -(%sp)
        move.w  %d0,-(%sp)
        move.w  #0x13a,-(%sp)
        trap    #1
        lea     10(%sp),%sp
        rts
check_exit:
        cmpi.w  #0x7ffb,4(%sp)
        bne.s   generic
        move.w  #37,-(%sp)
        move.w  #0x4c,-(%sp)
        trap    #1
generic:
        moveq   #42,%d0
        rts
bad:
        moveq   #-1,%d0
        rts

        .globl C(probe_gemdos)
C(probe_gemdos):
        move.l  %sp,%a1
        move.l  #0x12345678,-(%sp)
        move.w  #0x7ffe,-(%sp)
        move.l  #0x13572468,%d0
        move.l  #0x76543210,%d1
        lea     resumed(%pc),%a0
        trap    #1
resumed:
        addq.l  #6,%sp
        cmpa.l  %sp,%a1
        bne.s   bad
        rts

        .globl C(probe_bios)
C(probe_bios):
        move.l  #0x12345678,-(%sp)
        move.w  #0x7ffe,-(%sp)
        move.l  #0x13572468,%d0
        move.l  #0x76543210,%d1
        lea     bios_resumed(%pc),%a0
        trap    #13
bios_resumed:
        addq.l  #6,%sp
        rts

        .globl C(probe_stack)
C(probe_stack):
        move.l  %sp,%a0
        move.l  4(%sp),%sp
        trap    #1
        move.l  %a0,%sp
        rts

        .globl C(probe_overlap)
C(probe_overlap):
        move.l  4(%sp),%a0
        move.l  %sp,%a1
        lea     4(%a0),%sp             /* return slot overlaps the first two instructions */
        jmp     (%a0)

        /* Linux-style D0/D1-D5/A0 and original stack at 4(sp). */
        .globl C(probe_trap0)
C(probe_trap0):
        movem.l %d2-%d5,-(%sp)
        moveq   #96,%d0
        moveq   #1,%d1
        moveq   #2,%d2
        moveq   #3,%d3
        moveq   #4,%d4
        moveq   #5,%d5
        lea     1f(%pc),%a0
        move.l  #0x12345678,-(%sp)
        trap    #0
1:      lea     4(%sp),%sp
        movem.l (%sp)+,%d2-%d5
        rts

        .globl C(probe_linux_handler)
C(probe_linux_handler):
        cmpi.l  #96,%d0
        bne.s   bad_regs
        cmpa.l  (%sp),%a0
        bne.s   bad_regs
        cmpi.l  #0x12345678,4(%sp)
        bne.s   bad_regs
        move.l  %d1,%d0
        add.l   %d2,%d0
        add.l   %d3,%d0
        add.l   %d4,%d0
        add.l   %d5,%d0
        rts
bad_regs:
        moveq   #-2,%d0
        rts

        .globl C(probe_trap2)
C(probe_trap2):
        move.l  4(%sp),%d0
        move.l  8(%sp),%d1
        trap    #2
        rts

        .macro  register_trap number
        moveq   #\number,%d0
        move.l  #0x12345678,%d1
        trap    #\number
        cmpi.l  #0x12345678+\number,%d0
        bne     bad_regs
        .endm

        .globl C(probe_other_traps)
C(probe_other_traps):
        register_trap 3
        register_trap 4
        register_trap 5
        register_trap 6
        register_trap 7
        register_trap 8
        register_trap 9
        register_trap 10
        register_trap 11
        register_trap 12
        register_trap 15
        moveq   #0,%d0
        rts

        .globl C(probe_register_handler)
C(probe_register_handler):
        add.l   %d1,%d0
        rts

        .globl C(probe_constant_handler)
C(probe_constant_handler):
        moveq   #42,%d0
        rts

        .globl C(probe_fpu)
C(probe_fpu):
        moveq   #39,%d0
        .word   0xf200,0x4000          /* fmove.l d0,fp0 */
        .word   0xa9ab
        .word   0xf200,0x6000          /* fmove.l fp0,d0 */
        rts

        .globl C(probe_mac_word)
C(probe_mac_word):
        .word   0xa9ab
        rts

        .globl C(probe_mac_handler)
C(probe_mac_handler):
        move.l  (%sp),%a1
        moveq   #0,%d0
        move.w  -2(%a1),%d0
        rts

        .globl C(probe_atari_word)
C(probe_atari_word):
        move.l  #0x12345678,-(%sp)
        moveq   #67,%d0
        lea     1f(%pc),%a0
        move.w  #0x14,%ccr             /* X and Z on entry */
        .word   0xa000
1:      illegal                        /* handler must replace the continuation */
        bcc.s   atari_bad              /* handler must return a carry result */
        cmpi.l  #0x12345678,(%sp)
        bne.s   atari_bad
        addq.l  #4,%sp
        rts
atari_bad:
        addq.l  #4,%sp
        bra     bad_regs

        .globl C(probe_atari_handler)
C(probe_atari_handler):
        bne     bad_regs               /* first instruction observes original CCR */
        cmpi.l  #67,%d0
        bne     bad_regs
        cmpa.l  (%sp),%a0
        bne     bad_regs
        cmpi.w  #0xa000,-2(%a0)
        bne     bad_regs
        cmpi.l  #0x12345678,4(%sp)
        bne     bad_regs
        .word   0xa9ab                 /* nested instruction fallback */
        addq.l  #2,(%sp)
        move.w  #1,%ccr
        rts
