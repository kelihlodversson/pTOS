/* CPU state needed while a typed callback temporarily enters userspace. */
#ifndef USER_CALLBACK_ARCH_H
#define USER_CALLBACK_ARCH_H

#include "../../../bios/arch/x86_64/gdt.h"
#include "../../../bios/arch/x86_64/trap.h"

typedef struct {
    UQUAD kernel_stack, user_stack, irq_stack;
    int gs_swapped;
    UBYTE fpu[512] __attribute__((aligned(16)));
} USER_CALLBACK_ARCH;

#define USER_CALLBACK_ARCH_RETURN_PC 15
#define USER_CALLBACK_ARCH_CHAIN_PC 21

static inline void user_callback_arch_image(UBYTE *image)
{
    static const UBYTE chain[] = {
        0x89, 0xf2, 0x89, 0xfe, 0xbf, 0, 0, 0, 0,
        0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0x0f, 0x05, 0xc3
    };
    static const UBYTE finish[] = {
        0x89, 0xc6, 0x5f, 0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0x0f, 0x05, 0x0f, 0x0b
    };
    UQUAD call;
    ULONG i, offset;

    memset(image, 0xcc, 4096);
    memcpy(image, finish, sizeof(finish));
    call = (UQUAD)USER_CALLBACK_CLASS << 32 | USER_CALLBACK_RETURN;
    memcpy(image + 5, &call, sizeof(call));
    for (i = 0; i < USER_CALLBACK_CAPS; i++) {
        offset = USER_CALLBACK_STUBS + i * USER_CALLBACK_STUB_SIZE;
        memcpy(image + offset, chain, sizeof(chain));
        memcpy(image + offset + 5, &i, sizeof(i));
        call = (UQUAD)USER_CALLBACK_CLASS << 32 | USER_CALLBACK_CHAIN;
        memcpy(image + offset + 11, &call, sizeof(call));
    }
}

extern void x86_64_callback_enter(UQUAD entry, UQUAD rsp, LONG a, LONG b,
                                  const void *fpu) NORETURN;

static inline BOOL user_callback_arch_save(USER_CALLBACK_ARCH *state)
{
    state->kernel_stack = x86_64_get_kernel_stack();
    state->user_stack = x86_64_get_saved_user_rsp();
    state->irq_stack = x86_64_get_irq_stack();
    __asm__ volatile ("fxsave %0" : "=m"(state->fpu));
    return TRUE;
}

static inline void user_callback_arch_select(USER_CALLBACK_ARCH *state)
{
    state->gs_swapped = x86_64_gs_to_user();
}

static inline void user_callback_arch_launch(uintptr_t stack_top, VADDR entry,
                                             VADDR stack, LONG a, LONG b) NORETURN;
static inline void user_callback_arch_launch(uintptr_t stack_top, VADDR entry,
                                             VADDR stack, LONG a, LONG b)
{
    static const UBYTE initial_fpu[512] __attribute__((aligned(16))) = {
        0x7f, 0x03, [24] = 0x80, [25] = 0x1f
    };
    x86_64_set_kernel_stack(stack_top);
    /* The two entry paths have distinct stack tops so a callback IRQ can
     * arrive while an original syscall continuation is still live. */
    x86_64_set_irq_stack(stack_top + 8);
    x86_64_callback_enter(entry, stack, a, b, initial_fpu);
}

static inline void user_callback_arch_abandon(void)
{
    x86_64_syscall_abandoned();
}

static inline void user_callback_arch_restore(const USER_CALLBACK_ARCH *state)
{
    x86_64_set_kernel_stack(state->kernel_stack);
    x86_64_set_saved_user_rsp(state->user_stack);
    x86_64_set_irq_stack(state->irq_stack);
    if (state->gs_swapped) x86_64_gs_back_to_syscall();
    __asm__ volatile ("fxrstor %0" :: "m"(state->fpu));
}

static inline void user_callback_arch_enable_irq(void)
{
    __asm__ volatile ("sti" ::: "memory");
}

#endif
