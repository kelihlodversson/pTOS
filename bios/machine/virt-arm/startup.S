/*
 * startup.S - EmuTOS startup module for QEMU's ARM 'virt' machine
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "asmdefs.h"
#include "cdis.h"
#include "cuis.h"
#include "header.h"
#include "arch/arm/fpusave.h"
#include "arch/arm/entry.h"
#if CONF_WITH_MULTITHREADING && CONF_WITH_USER_ASPACE
#include "arch/arm/irqframe.h"
#endif
#include "virt_memmap.h"

        .globl  C_SYM(os_entry)
        .extern C_SYM(stktop)
        .extern C_SYM(biosmain)
        .extern __ebss   // end of kernel BSS
        .extern C_SYM(virt_mmu_bootstrap)
        .extern C_SYM(phystop)
        .extern __bss
        .extern __ebss

        .text

/*
 * OSHEADER -- identical in shape to bios/machine/raspi/startup.S; see
 * that file for a field-by-field description.
 */

        .globl  C_SYM(main)
        .globl  C_SYM(os_beg)
        .globl  C_SYM(os_magic)
        .globl  C_SYM(os_date)
        .globl  C_SYM(os_conf)
        .globl  C_SYM(os_dosdate)
        .globl  C_SYM(root)
        .globl  C_SYM(shifty)
        .globl  C_SYM(run)

C_SYM(os_entry):
.p2align 5
arm_vectors:
    b   C_SYM(main)
    b   C_SYM(arm_dispatch_undef)
    b   C_SYM(arm_dispatch_svc)
    b   C_SYM(arm_dispatch_prefetch_abort)
    b   C_SYM(arm_dispatch_data_abort)
    b   C_SYM(arm_dispatch_undef)
    b   C_SYM(arm_dispatch_irq)
    b   C_SYM(arm_dispatch_fiq)

os_version:
    .word   TOS_VERSION
reseth:
    .word   C_SYM(main)
C_SYM(os_beg):
    .word   C_SYM(os_entry)
os_end:
    .word   __ebss   // end of kernel BSS
os_res1:
    .word   C_SYM(main)
C_SYM(os_magic):
    .word   0
C_SYM(os_date):
    .word   OS_DATE
C_SYM(os_conf):
#if CONF_MULTILANG
    .word   OS_CONF_MULTILANG
#else
    .word   (OS_COUNTRY << 1) + OS_PAL
#endif
C_SYM(os_dosdate):
    .word   OS_DOSDATE
os_root:
    .word   C_SYM(root)
os_kbshift:
    .word   C_SYM(shifty)
os_run:
    .word   C_SYM(run)
os_dummy:
    .ascii  "CAMELTOS"

/*
 * _main -- two-phase boot: a physical-mode "hello" (proves the CPU
 * reached here and the UART works before the MMU is on), then the
 * MMU bring-up (bios/machine/virt-arm/virt_mmu.c) using only literal
 * physical constants, then a long jump into the window, where the kernel
 * is linked, then a second "hello" plus a round-trip check of a kernel
 * variable using ordinary symbol-based addressing, then hands off to
 * _biosmain.
 *
 * Until the jump, the code runs at its physical address: it is linked in the
 * window (VIRT_WINDOW_VBASE and up), so everything before it has to be
 * position independent -- relative branches, adr, and literal pools holding
 * constants, never the address of a symbol -- and the C functions it calls
 * (virt_uart0_init(), virt_mmu_bootstrap()) touch no global.
 */
.balign 4
C_SYM(main):
    /*
     * The boot loader hands us r0 = 0, r1 = the ARM Linux machine type
     * (or 0xffffffff for "use the device tree") and r2 = the address of
     * the ATAG list or of a flattened device tree, per the standard ARM
     * Linux boot protocol -- see bios/machine/raspi/startup.S, which
     * does the same thing.  r0-r2 are needed for the MMU bring-up call
     * below and are not preserved across it, so stash them in
     * callee-saved registers (AAPCS guarantees virt_uart0_init() and
     * _virt_mmu_bootstrap() leave r8-r10 alone) until BSS has been
     * cleared and arm_boot_regs can actually be written to.
     */
    mov r8, r0
    mov r9, r1
    mov r10, r2
    mov r7, #0                  /* 1: a restart, not the first boot */

    /*
     * A software reset (cold_reset/warm_reset in bios/arch/arm/panicasm.S)
     * branches here with the MMU on and the code running at its virtual
     * address, where the early stack and the device tree below do not
     * exist.  Take over what the first boot found (the RAM size, from
     * _phystop, and the registers saved in arm_boot_regs), then switch
     * to the physical alias of this code, which the identity mapping of
     * the start of the RAM keeps, and turn the MMU and the caches off, as
     * they are at power on.  r3-r6 only: r0-r2 hold the boot loader's.
     */
    mrc p15, 0, r3, c1, c0, 0
    tst r3, #1                 /* SCTLR.M */
    beq 1f
    mov r7, #1
    bl  C_SYM(flush_data_cache_all)
    ldr r4, =C_SYM(phystop)
    ldr r11, [r4]
    sub r11, r11, #(VIRT_WINDOW_VBASE & 0xff000000)     /* phystop is in the window */
    add r11, r11, #0x100000     /* the RAM window */
    ldr r4, =C_SYM(arm_boot_regs)
    ldmia r4, {r8-r10}
    ldr r4, =0f
    sub r4, r4, #(VIRT_WINDOW_VBASE - VIRT_RAM_BASE)
    bx  r4
0:  mrc p15, 0, r3, c1, c0, 0
    ldr r4, =0x1805             /* M, C, Z and I */
    bic r3, r3, r4
    mcr p15, 0, r3, c1, c0, 0
    mov r3, #0
    mcr p15, 0, r3, c8, c7, 0   /* invalidate the TLB */
    mcr p15, 0, r3, c7, c5, 0   /* invalidate the instruction cache */
    mcr p15, 0, r3, c7, c5, 6   /* and the branch predictor */
    dsb
    isb
1:

    /*
     * How much RAM there is: QEMU's -m, from the memory node of the device
     * tree in r2.  virt_fdt_ram_size() needs no stack, which matters here:
     * the early stack goes at the top of the RAM, so it can only be set
     * up once the size is known.  Without a device tree, assume the
     * 128 MiB the port was written for.  The size is limited to what
     * VIRT_MAX_RAM_SIZE allows and rounded down to whole megabytes.  r11
     * (callee-saved) keeps it until the MMU is set up.
     */
    cmp r7, #0
    movne r0, r11               /* a restart: the size is known */
    bne 5f
    mov r0, r10
    bl  virt_fdt_ram_size
    mov r7, #0                  /* (the walker uses it) */
5:  cmp r0, #0
    ldreq r0, =VIRT_DEFAULT_RAM_SIZE
    ldr r1, =VIRT_MAX_RAM_SIZE
    cmp r0, r1
    movhi r0, r1
    ldr r1, =0x00800000
    cmp r0, r1
    movlo r0, r1                /* 8 MiB at least */
    lsr r0, r0, #20
    lsl r11, r0, #20

    /*
     * The early stack has to be inside the part of the RAM that is also
     * mapped where it physically is (see virt_mmu.c): the MMU is switched
     * on while it is in use.  8 MiB up is the smallest RAM there is, so
     * the end of the first 8 MiB is always in it.
     */
    ldr sp, =VIRT_RAM_BASE + 0x00800000
    bl  C_SYM(virt_uart0_init)
    adr r4, hello_msg_phys     /* PC-relative: correct at the physical PC we're
                                 * actually executing at pre-MMU, unlike
                                 * "ldr r4, =symbol" which loads the linked
                                 * (virtual) address -- not valid yet. */
    bl  print_string

    /* MMU bring-up: literal physical constants only, no linked symbols */
    mov r0, r11                 /* the RAM window */
    ldr r1, =VIRT_RAM_BASE
    add r1, r1, r11
    sub r1, r1, #0x100000       /* page table: the last megabyte of the RAM */
    bl  C_SYM(virt_mmu_bootstrap)

    ldr pc, =virt_arm_post_mmu

virt_arm_post_mmu:
    /*
     * Running in the window now, with the RAM also at virtual 0 (the pool):
     * the scratch stack is a new one, growing down from 64 KiB below the top
     * of the RAM as the pool sees it (not the early stack of the first
     * 8 MiB, which is only mapped for the MMU switch itself), until the
     * switch to C_SYM(stktop) below.  The physical alias of the start of the
     * RAM is not needed any more, except for a reset.
     */
    ldr sp, =VIRT_WINDOW_VBASE  /* no pool: the kernel is all there is in the window */
    add sp, sp, r11
    sub sp, sp, #0x10000
    ldr r4, =hello_msg_virt
    bl  print_string

    /* round-trip: _phystop is just an ordinary global on ARM (see
     * kelihlodversson/pTOS#219), a convenient, already-linked address to
     * sanity-check that the window actually maps the kernel's addresses
     * onto real RAM before anything else here relies on memory access
     * working at all. */
    ldr r0, =C_SYM(phystop)
    ldr r1, =0x12345678
    str r1, [r0]
    ldr r2, [r0]
    cmp r1, r2
    bne window_check_failed

    ldr r4, =window_ok_msg
    bl  print_string

    /* Clear the BSS segment now that virtual addressing is live. */
    ldr r0, =__bss
    ldr r1, =__ebss
    mov r2, #0
1:  cmp r0, r1
    bge 2f
    str r2, [r0], #4
    b   1b
2:

    /*
     * _phystop lives in that BSS range now (bios/arch/arm/tosvars.c),
     * so it must be set to its real value *after* clearing BSS, not
     * before -- otherwise the clear loop above would immediately
     * zero it back out. bios/biosmem.c's bmem_init() reads it
     * directly ("memtop = phystop") to size the entire free-memory
     * pool; leaving it at 0 (or the 0x12345678 test pattern, before
     * this was reordered to run after the clear) produced corrupt,
     * out-of-range stack pointers that crashed GEMDOS process
     * dispatch.
     *
     * The real top of usable RAM is the top of the low MMU window built
     * by virt_mmu_bootstrap() (the RAM size found from the device tree
     * above, in r11), minus the 1MB reserved at its very top for the MMU
     * page table itself -- the same "reserve the last megabyte"
     * convention bios/machine/raspi/memory.c uses for the same reason.
     */
    ldr r0, =C_SYM(phystop)
    sub r1, r11, #0x100000
    ldr r2, =VIRT_WINDOW_VBASE  /* the top of the RAM in the window */
    add r1, r1, r2
    ldr r0, =C_SYM(boot_ttbr0)  /* the table the MMU was switched on with: for a reset */
    ldr r2, =VIRT_RAM_BASE
    add r2, r2, r11
    sub r2, r2, #0x100000
    add r2, r2, #0x4000         /* behind the 16 KiB of the kernel half */
    str r2, [r0]
    ldr r0, =C_SYM(phystop)
    str r1, [r0]

    /*
     * Now that BSS is cleared (arm_boot_regs lives there, like every
     * other global) and virtual addressing is live, store the boot
     * loader registers saved in r8-r10 above.  Mirrors
     * bios/machine/raspi/startup.S.
     */
    /*
     * r10 is the physical address of the device tree (or ATAG list), which
     * was reached through the physical alias of the start of the RAM
     * (dropped above); the same bytes are in the low window, at the address
     * minus VIRT_RAM_BASE.  If it is not in the window, there is nothing
     * the code could read, so say there is none.
     */
    cmp r7, #0
    bne 3f                      /* a restart: translated by the first boot */
    cmp r10, #0
    beq 3f
    ldr r0, =VIRT_RAM_BASE
    sub r0, r10, r0
    cmp r0, r11
    movhs r10, #0
    ldrlo r2, =VIRT_WINDOW_VBASE
    addlo r10, r0, r2           /* the window address of the same bytes */
3:
    ldr r3, =C_SYM(arm_boot_regs)
    stmia r3, {r8-r10}

    /*
     * Install the exception vector table above.  Nothing has touched VBAR
     * up to this point, so it still holds its reset value of 0, and the
     * CPU vectors every exception into the low TOS system variables --
     * which are data, so the first exception of any kind (an SVC from
     * trap1(), or the generic timer IRQ) executes garbage and turns into
     * an endless Undefined Instruction loop at address 0x04.  The linked
     * address of arm_vectors is valid here because the low MMU window
     * maps virtual 0..RAM_SIZE onto physical VIRT_RAM_BASE..  See
     * bios/machine/raspi/startup.S, which does the same thing.
     */
    ldr r0, =arm_vectors
    mcr p15, 0, r0, c12, c0, 0

    ldr sp, =C_SYM(stktop)
    b   C_SYM(biosmain)

/*
 * virt_fdt_ram_size -- the size of the RAM, from a flattened device tree
 *
 * In:  r0 = address of the device tree
 * Out: r0 = the size in bytes found in the "reg" property of the first
 *      memory node ("memory" or "memory@..."), or 0 if there is no valid
 *      tree or no such node, or if the tree is not consistent with its own
 *      size (an offset or a length that leaves it).  r1-r7, r11 and r12 are
 *      used; there is no stack, since this runs before the RAM size, and so
 *      the stack, is known.
 *
 * Just enough of the format (see the Devicetree Specification, "Flattened
 * Devicetree (DTB) Format") to do that.  The header and the structure block
 * are big-endian 32-bit words.  The structure block is a sequence of tokens:
 * 1 = begin node (then the node's name, a NUL terminated string padded to a
 * multiple of 4), 2 = end node, 3 = property (then the length and the offset
 * of its name in the strings block, and the data padded to a multiple of 4),
 * 4 = nop, 9 = end.  Everything is read in aligned words or bytes, as the
 * MMU is not on yet, and nothing is read from beyond the end of the tree
 * (r11, header field totalsize): a damaged tree must give 0, not a data abort
 * before the exception vectors are installed.  "reg" has 2 address and 2 size
 * cells on this board (4 words, the size being the last two), or 1 and 1
 * (2 words).
 */
virt_fdt_ram_size:
    ldr r1, [r0]
    rev r1, r1
    ldr r2, =0xd00dfeed         /* FDT_MAGIC */
    cmp r1, r2
    bne fdt_none
    ldr r11, [r0, #4]           /* totalsize */
    rev r11, r11
    cmp r11, #0x28              /* the header is 40 bytes */
    blo fdt_none
    ldr r1, [r0, #8]            /* off_dt_struct */
    rev r1, r1
    ldr r3, [r0, #12]           /* off_dt_strings */
    rev r3, r3
    cmp r1, r11
    bhs fdt_none
    cmp r3, r11
    bhs fdt_none
    tst r1, #3                  /* the structure block is word aligned */
    bne fdt_none
    add r1, r0, r1              /* r1: the next token */
    add r3, r0, r3              /* r3: the strings block */
    add r11, r0, r11            /* r11: the end of the tree */
    mov r4, #0                  /* r4: depth of the node we are in */
    mov r5, #0                  /* r5: depth of the memory node, 0 if not in it */
fdt_token:
    add r2, r1, #4              /* room for the token? */
    cmp r2, r11
    bhi fdt_none
    ldr r2, [r1], #4
    rev r2, r2
    cmp r2, #1
    beq fdt_begin
    cmp r2, #2
    beq fdt_end
    cmp r2, #3
    beq fdt_prop
    cmp r2, #4
    beq fdt_token               /* nop */
fdt_none:
    mov r0, #0                  /* the end of the tree, or garbage */
    bx  lr

fdt_begin:
    add r4, r4, #1
    add r2, r1, #8              /* room to look at the start of the name? */
    cmp r2, r11
    bhi fdt_none
    cmp r5, #0
    bne fdt_skip_name           /* already inside the memory node */
    ldr r6, [r1]                /* is the name "memory" + NUL or '@'? */
    ldr r7, =0x6f6d656d         /* "memo" */
    cmp r6, r7
    bne fdt_skip_name
    ldrh r6, [r1, #4]
    ldr r7, =0x7972             /* "ry" */
    cmp r6, r7
    bne fdt_skip_name
    ldrb r6, [r1, #6]
    cmp r6, #0
    cmpne r6, #'@'
    moveq r5, r4
fdt_skip_name:
    cmp r1, r11                 /* the name must end inside the tree */
    bhs fdt_none
    ldrb r6, [r1], #1
    cmp r6, #0
    bne fdt_skip_name
    add r1, r1, #3
    bic r1, r1, #3
    b   fdt_token

fdt_end:
    cmp r5, r4
    moveq r5, #0                /* leaving the memory node */
    sub r4, r4, #1
    b   fdt_token

fdt_prop:
    add r2, r1, #8              /* room for the length and the name offset? */
    cmp r2, r11
    bhi fdt_none
    ldr r6, [r1], #4            /* length of the data */
    rev r6, r6
    ldr r7, [r1], #4            /* offset of the name */
    rev r7, r7
    sub r2, r11, r1             /* the data must be inside the tree */
    cmp r6, r2
    bhi fdt_none
    cmp r5, #0
    beq fdt_next_prop
    cmp r5, r4
    bne fdt_next_prop           /* not a property of the memory node itself */
    sub r2, r11, r3             /* its name: inside the strings, with room */
    cmp r7, r2                  /* for "reg" and its NUL? */
    bhs fdt_next_prop
    sub r2, r2, r7
    cmp r2, #4
    blo fdt_next_prop
    add r7, r3, r7              /* is it "reg"? */
    ldrb r12, [r7]
    cmp r12, #'r'
    bne fdt_next_prop
    ldrb r12, [r7, #1]
    cmp r12, #'e'
    bne fdt_next_prop
    ldrb r12, [r7, #2]
    cmp r12, #'g'
    bne fdt_next_prop
    ldrb r12, [r7, #3]
    cmp r12, #0
    bne fdt_next_prop
    cmp r6, #16
    ldreq r0, [r1, #8]          /* 2+2 cells: the size is the last two words */
    ldreq r12, [r1, #12]
    beq fdt_have_size
    cmp r6, #8
    bne fdt_next_prop
    mov r0, #0                  /* 1+1 cells: a single word */
    ldr r12, [r1, #4]
fdt_have_size:
    rev r0, r0                  /* the high word, big-endian */
    rev r12, r12                /* the low word */
    cmp r0, #0
    mvnne r12, #0               /* 4 GiB or more: say 4 GiB - 1 */
    mov r0, r12
    bx  lr
fdt_next_prop:
    add r6, r6, #3
    bic r6, r6, #3
    add r1, r1, r6
    b   fdt_token

print_string:
    push {r4, lr}
1:  ldrb r0, [r4], #1
    cmp r0, #0
    beq 2f
    bl  C_SYM(virt_uart0_write_byte)
    b   1b
2:  pop {r4, lr}
    bx  lr

/*
 * If the window is wrong, ordinary memory access doesn't
 * actually reach real RAM the way everything from here on depends on.
 * Continuing (BSS clear, _biosmain) would silently corrupt or misread
 * memory instead of failing loudly, so halt here instead.
 */
window_check_failed:
    ldr r4, =window_fail_msg
    bl  print_string
1:  b   1b

hello_msg_phys:
    .asciz "virt-arm: pre-MMU boot OK\r\n"
hello_msg_virt:
    .asciz "virt-arm: post-MMU boot OK\r\n"
window_ok_msg:
    .asciz "virt-arm: kernel window OK\r\n"
window_fail_msg:
    .asciz "virt-arm: kernel window FAILED\r\n"
    .align 2

    .globl C_SYM(arm_dispatch_undef)
C_SYM(arm_dispatch_undef):
    srsfd  sp!, #0x13
    cps    #0x13
    sub    sp, #4*15
    stmia  sp, {r0-r14}^
    ldr    r3, [sp, #+4*15]
    sub    r3, r3, #4
    ldr    r2, [r3]
    ldr    r0, =0xfff000f0
    ldr    r1, =0xe7f000f0
    and    r0, r0, r2
    cmp    r0, r1
    moveq  r0, #0x28
    movne  r0, #0x10
    mov    r1, sp
    sub    sp, sp, #4      /* pad: srs (8) + frame (60) leave sp 4 mod 8 (AAPCS) */
    FPU_PUSH_SCRATCH ip             /* below the frame r1 points to (keeps the flags) */
    ldreq  ip, =C_SYM(tos_vec_linea)
    ldrne  ip, =C_SYM(tos_vec_undef)
    ldr    ip, [ip]
    blx ip
    FPU_POP_SCRATCH ip
    add    sp, sp, #4              /* the pad */
    ldmfd  sp, {r0-r14}^
    nop                            /* (nothing may touch a banked register right after) */
    add    sp, sp, #4*15           /* then the frame is gone */
    rfefd  sp!

    .globl C_SYM(arm_dispatch_svc)
C_SYM(arm_dispatch_svc):
    // See the matching comment in bios/machine/raspi/startup.S: taking the
    // svc exception already masked IRQ (architectural), and unlike m68k
    // TRAP #n this would leave any handler that blocks waiting for an
    // interrupt (e.g. bconin2()'s stop_until_interrupt() loop) unable to
    // ever be woken (#185).
    // The handler of TRAP #n is tos_vec_svc[n] (bios/arch/arm/vectors.c):
    // Keep the user registers intact while selecting the handler.
    /* Preserve every user register while selecting the handler. The active
     * stack word becomes the branch target only after original IP is loaded. */
    push {r0,r12}
    mrs ip, spsr
    tst ip, #0x20
    ldrneh ip, [lr, #-2]
    ldreq ip, [lr, #-4]
    andne ip, ip, #0xff            // Thumb has an eight-bit SVC immediate
    biceq ip, ip, #0xff000000      // A32 has a 24-bit immediate
    cmp ip, #16
    ldrlo r0, =C_SYM(tos_vec_svc)
    ldrlo r0, [r0, ip, lsl #2]
    ldrhs r0, =C_SYM(arm_svc_unhandled)
#if CONF_WITH_USER_ASPACE
    cmp ip, #CDIS_ARM_SVC
    ldreq r0, =C_SYM(arm_cdis_svc)
#endif
    cmp ip, #CUIS_ARM_SVC
#if CONF_WITH_CUIS
    ldreq r0, =C_SYM(arm_cuis_svc)
#else
    ldreq r0, =C_SYM(arm_svc_unavailable)
#endif
#if CONF_WITH_USER_CALLBACKS
    ARM_CALLBACK_FILTER_SVC
#else
    cmp ip, #USER_CALLBACK_ARM_SVC
    ldreq r0, =C_SYM(arm_svc_unavailable)
#endif
    ldr ip, [sp, #4]
    str r0, [sp, #4]
    /* Keep the eight-byte routing frame aligned while IRQs are enabled.
     * Restore original r0 and transfer control in one instruction. */
    cpsie i
    pop {r0,pc}
    bx  ip

    .globl C_SYM(arm_dispatch_prefetch_abort)
C_SYM(arm_dispatch_prefetch_abort):
    sub    lr, lr, #4
    srsfd  sp!, #0x13
    cps    #0x13
    sub    sp, #4*15
    stmia  sp, {r0-r14}^
    mrc p15, 0, r2, c5, c0,  1
    mrc p15, 0, r3, c6, c0,  2
    mov r0, #0x08
    mov r1, sp
    sub    sp, sp, #4      /* pad: srs (8) + frame (60) leave sp 4 mod 8 (AAPCS) */
    FPU_PUSH_SCRATCH ip    /* the FPU registers the handler may change: the process runs again */
    ldr ip, =C_SYM(tos_vec_prefetch)
    ldr ip, [ip]
    blx ip
    FPU_POP_SCRATCH ip
    add    sp, sp, #4              /* the pad */
    ldmfd  sp, {r0-r14}^
    nop                            /* (nothing may touch a banked register right after) */
    add    sp, sp, #4*15           /* then the frame is gone */
    rfefd  sp!

    .globl C_SYM(arm_dispatch_data_abort)
C_SYM(arm_dispatch_data_abort):
    sub lr, lr, #8
    srsfd  sp!, #0x13
    cps    #0x13
    sub    sp, #4*15
    stmia  sp, {r0-r14}^
    mrc p15, 0, r2, c5, c0,  0      /* DFSR, then DFAR: the order of any_vec() */
    mrc p15, 0, r3, c6, c0,  0
    mov r0, #0x0c
    mov r1, sp
    sub    sp, sp, #4      /* pad: srs (8) + frame (60) leave sp 4 mod 8 (AAPCS) */
    FPU_PUSH_SCRATCH ip    /* the FPU registers the handler may change: the process runs again */
    ldr ip, =C_SYM(tos_vec_data)
    ldr ip, [ip]
    blx ip
    FPU_POP_SCRATCH ip
    add    sp, sp, #4              /* the pad */
    ldmfd  sp, {r0-r14}^
    nop                            /* (nothing may touch a banked register right after) */
    add    sp, sp, #4*15           /* then the frame is gone */
    rfefd  sp!

    .extern C_SYM(virt_int_handler)
    .globl C_SYM(arm_dispatch_irq)
C_SYM(arm_dispatch_irq):
    sub    lr, lr, #4
    srsfd  sp!, #0x13
    cps    #0x13
#if CONF_WITH_MULTITHREADING && CONF_WITH_USER_ASPACE
    ARM_IRQ_PUSH_CAPTURE
#else
    stmfd  sp!, {r0-r3, ip, lr}
    FPU_PUSH_ALL r0                 /* the interrupted code's FPU state */
#endif
    /* An IRQ can interrupt SVC code with SP only word-aligned. Keep
     * the saved frame intact, but align SP for the C calls (AAPCS). */
    push   {r4}
    add    r4, sp, #4
    bic    sp, sp, #7
    bl     C_SYM(virt_int_handler)
#if CONF_WITH_IRQ_RESTART
    mov    r0,r4
    bl     C_SYM(arm_restart_user_irq)
#endif
#if CONF_WITH_USER_CALLBACKS
    mov    r0,r4
    bl     C_SYM(arm_callback_irq_return)
#endif
    sub    sp, r4, #4
    pop    {r4}
#if CONF_WITH_MULTITHREADING && CONF_WITH_USER_ASPACE
    ARM_IRQ_POP_CAPTURE
#else
    FPU_POP_ALL r0
    ldmfd  sp!, {r0-r3, ip, lr}
#endif
    rfefd  sp!

    .globl C_SYM(arm_dispatch_fiq)
C_SYM(arm_dispatch_fiq):
    sub    lr, lr, #4
    srsfd  sp!, #0x13
    cps    #0x13
    rfefd  sp!

/* bios/kprint.c's dopanic() reads this, unconditionally, on every machine
 * built with __arm__.  This machine never enters HYP mode (see the comment
 * at the top of _main), so it is always 0. */
    .globl C_SYM(start_in_hyp)
C_SYM(start_in_hyp): .word 0

/*
 * r0, r1 and r2 as saved near the top of _main.  This is BSS, so it is
 * cleared by the loop above _before_ _main stores into it (unlike
 * bios/machine/raspi/startup.S, which has to preserve it across a
 * bzero() called much later from C).  The layout matches arm_boot_regs_t
 * in include/arch/arm/arm_boot.h.
 */
.bss
.balign 4
.global C_SYM(arm_boot_regs)
C_SYM(arm_boot_regs): .ds.l 3
/* the physical address of the table of the lower half that the MMU was
 * switched on with (identity mapping of the start of the RAM), which a
 * reset needs back (CONF_WITH_PROCESS_ASPACES) */
.global C_SYM(boot_ttbr0)
C_SYM(boot_ttbr0): .ds.l 1
