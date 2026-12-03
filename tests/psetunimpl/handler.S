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
