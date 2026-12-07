/* Classic m68k register callbacks and protected userspace thunks. */
#ifndef USER_CALLBACK_ARCH_H
#define USER_CALLBACK_ARCH_H

#include "syscall_return.h"
#include "arch/m68k/fpuctx.h"
#include "../../../bios/processor.h"

typedef struct {
    ULONG user_sp;
    struct fpuctx fpu;
} USER_CALLBACK_ARCH;

extern const UBYTE m68k_callback_finish[], m68k_callback_finish_after[], m68k_callback_finish_end[];
extern const UBYTE m68k_callback_chain[], m68k_callback_chain_index[], m68k_callback_chain_after[], m68k_callback_chain_end[];
#define USER_CALLBACK_ARCH_RETURN_PC ((ULONG)(m68k_callback_finish_after - m68k_callback_finish))
#define USER_CALLBACK_ARCH_CHAIN_PC ((ULONG)(m68k_callback_chain_after - m68k_callback_chain))

LONG m68k_fpu_save_complete(void *state);
void m68k_fpu_restore_complete(const void *state);
void m68k_enter_saved_user(const SYSCALL_USER_IMAGE *image, uintptr_t stack_top) NORETURN;

static inline void user_callback_arch_image(UBYTE *image)
{
    ULONG i, offset, index = m68k_callback_chain_index - m68k_callback_chain;

    memset(image, 0, 4096);
    memcpy(image,m68k_callback_finish,m68k_callback_finish_end - m68k_callback_finish);
    for (i = 0; i < USER_CALLBACK_CAPS; i++) {
        offset = USER_CALLBACK_STUBS + i * USER_CALLBACK_STUB_SIZE;
        memcpy(image + offset,m68k_callback_chain,m68k_callback_chain_end - m68k_callback_chain);
        image[offset + index + 1] = i;
    }
}

static inline void user_callback_arch_stack(UQUAD words[2], ULONG token, LONG argument, UWORD signature)
{
    ULONG stack[4] = {USER_CALLBACK_IMAGE,0,token,0};
    if (signature == USER_CALLBACK_I32_VOID)
        stack[1] = (ULONG)(UWORD)argument << 16;  /* packed classic timer WORD */
    memcpy(words,stack,sizeof(stack));
}

static inline BOOL user_callback_arch_save(USER_CALLBACK_ARCH *state)
{
    __asm__ volatile ("move.l %%usp,%0" : "=a"(state->user_sp) : : "memory");
    return !fputype || (mcpu == 40 && m68k_fpu_save_complete(&state->fpu) == E_OK);
}

static inline void user_callback_arch_select(USER_CALLBACK_ARCH *state) { UNUSED(state); }
static inline void user_callback_arch_abandon(void) { }

static inline void user_callback_arch_launch(uintptr_t stack_top, VADDR entry,
                                             VADDR stack, LONG a, LONG b) NORETURN;
static inline void user_callback_arch_launch(uintptr_t stack_top, VADDR entry,
                                             VADDR stack, LONG a, LONG b)
{
    SYSCALL_USER_IMAGE initial = {0};
    initial.frame.usp = stack;
    initial.frame.pc = entry;
    initial.frame.d[0] = a;
    initial.frame.d[1] = b;
    m68k_enter_saved_user(&initial,stack_top);
}

static inline void user_callback_arch_restore(const USER_CALLBACK_ARCH *state)
{
    __asm__ volatile ("move.l %0,%%usp" : : "a"(state->user_sp) : "memory");
    if (fputype) m68k_fpu_restore_complete(&state->fpu);
}

static inline void user_callback_arch_enable_irq(void)
{
    __asm__ volatile ("andi.w #0xf8ff,%%sr" ::: "memory", "cc");
}

#endif
