/* Save and restore the banked userspace registers and native VFP context. */
#include "asmdefs.h"
#include "arch/arm/fpusave.h"

        .text
        .globl  C_SYM(arm_callback_cpu_save)
C_SYM(arm_callback_cpu_save):
        stmia   r0,{sp,lr}^
        nop
#if FPU_ALL_BYTES
        push    {r4,lr}
        mov     r4,sp
        add     sp,r0,#(8 + FPU_ALL_BYTES)
        FPU_PUSH_ALL r1
        mov     sp,r4
        pop     {r4,pc}
#else
        bx      lr
#endif

        .globl  C_SYM(arm_callback_cpu_restore)
C_SYM(arm_callback_cpu_restore):
        ldmia   r0,{sp,lr}^
        nop
#if FPU_ALL_BYTES
        add     r0,r0,#8
        FPU_LOAD_ALL r0,r1
#endif
        bx      lr
