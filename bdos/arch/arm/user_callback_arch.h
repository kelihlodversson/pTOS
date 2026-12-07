/* CPU state and protected userspace thunks for A32 typed callbacks. */
#ifndef USER_CALLBACK_ARCH_H
#define USER_CALLBACK_ARCH_H

#include "arch/arm/fpusave.h"

typedef struct {
    ULONG user_sp, user_lr;
#if FPU_ALL_BYTES
    ULONG fpu[FPU_ALL_BYTES / sizeof(ULONG)];
#endif
    ULONG previous_active;
} USER_CALLBACK_ARCH;

/* A32 return PCs immediately after the trusted SVC instructions. */
#define USER_CALLBACK_ARCH_RETURN_PC 16
#define USER_CALLBACK_ARCH_CHAIN_PC 20

void arm_callback_cpu_save(USER_CALLBACK_ARCH *state);
void arm_callback_cpu_restore(const USER_CALLBACK_ARCH *state);
void arm_callback_enter(uintptr_t stack_top, VADDR entry, VADDR stack, LONG a, LONG b) NORETURN;
extern volatile ULONG arm_callback_active_flag;

static inline void user_callback_arch_image(UBYTE *image)
{
    static const ULONG finish[] = {
        0xe1a02000,                   /* mov r2,r0, the result */
        0xe59d1008,                   /* ldr r1,[sp,#8], the token */
        0xe3a00000 | USER_CALLBACK_RETURN,
        0xef000000 | USER_CALLBACK_ARM_SVC,
        0xe7f000f0                    /* udf on unexpected return */
    };
    static const ULONG chain[] = {
        0xe1a03001, 0xe1a02000,        /* shift the two native arguments */
        0xe3a01000,                   /* mov r1,#index */
        0xe3a00000 | USER_CALLBACK_CHAIN,
        0xef000000 | USER_CALLBACK_ARM_SVC,
        0xe12fff1e                    /* bx lr */
    };
    ULONG i, offset, capability;

    memset(image, 0, 4096);
    memcpy(image, finish, sizeof(finish));
    for (i = 0; i < USER_CALLBACK_CAPS; i++) {
        offset = USER_CALLBACK_STUBS + i * USER_CALLBACK_STUB_SIZE;
        capability = chain[2] | i;
        memcpy(image + offset, chain, sizeof(chain));
        memcpy(image + offset + 2 * sizeof(ULONG), &capability, sizeof(capability));
    }
}

#define user_callback_arch_launch arm_callback_enter

static inline BOOL user_callback_arch_save(USER_CALLBACK_ARCH *state)
{
    arm_callback_cpu_save(state);
    return TRUE;
}
static inline void user_callback_arch_select(USER_CALLBACK_ARCH *state)
{
    state->previous_active = arm_callback_active_flag;
    arm_callback_active_flag = TRUE;
}
static inline void user_callback_arch_restore(const USER_CALLBACK_ARCH *state)
{
    arm_callback_active_flag = state->previous_active;
    arm_callback_cpu_restore(state);
}
static inline void user_callback_arch_abandon(void) { }
static inline void user_callback_arch_enable_irq(void)
{
    __asm__ volatile ("cpsie i" ::: "memory", "cc");
}

#endif
