/* Typed native callback ABI. All addresses in this interface are user addresses. */
#ifndef USER_CALLBACK_H
#define USER_CALLBACK_H

#define USER_CALLBACK_CLASS 0x102
#define USER_CALLBACK_ARM_SVC 24
#define USER_CALLBACK_M68K_SELECTOR 0x5543414c /* "UCAL" in D0 */
#define USER_CALLBACK_RETURN 0
#define USER_CALLBACK_CHAIN 1
#define USER_CALLBACK_ALTSTACK 2
#define USER_CALLBACK_TIMER_EXCHANGE 3
#define USER_CALLBACK_POINTER_EXCHANGE 4
#define USER_POINTER_BUTTON 0
#define USER_POINTER_MOTION 1
#define USER_POINTER_CURSOR 2
#define USER_POINTER_WHEEL  3
#define USER_POINTER_CHANNELS 4
#define USER_CALLBACK_IMAGE 0x0ffc0000
#define USER_CALLBACK_STUBS 0x100
#define USER_CALLBACK_STUB_SIZE 32
#define USER_CALLBACK_CAPS 64
#define USER_CALLBACK_DEPTH 8
#define USER_CALLBACK_MIN_STACK 16384
#define USER_CALLBACK_SS_ONSTACK 1
#define USER_CALLBACK_SS_DISABLE 2

#if !defined(__ASSEMBLER__) && !defined(ASM_SOURCE)
#include "portab.h"

/* ss_sp is the bottom of the allocation; ss_size is its length. */
typedef struct {
    ULONG ss_sp, ss_size, ss_flags;
} USER_CALLBACK_STACK;
typedef char user_callback_stack_size[(sizeof(USER_CALLBACK_STACK) == 12) ? 1 : -1];
typedef char user_callback_stack_flags[(offsetof(USER_CALLBACK_STACK, ss_flags) == 8) ? 1 : -1];

/* Timer vector exchange returns a callable previous handler and cadence.
 * The callback receives the elapsed-tick interval in milliseconds. */
typedef struct {
    ULONG old_handler;
    WORD tick_ms, reserved;
} USER_CALLBACK_TIMER_RESULT;
typedef char user_callback_timer_size[(sizeof(USER_CALLBACK_TIMER_RESULT) == 8) ? 1 : -1];

#if defined(__ILP32__) && defined(__x86_64__)
static inline LONG user_callback_call(ULONG function, ULONG a, ULONG b, ULONG c)
{
    UQUAD result = ((UQUAD)USER_CALLBACK_CLASS << 32) | function;
    __asm__ volatile ("syscall" : "+a"(result)
                      : "D"((UQUAD)a), "S"((UQUAD)b), "d"((UQUAD)c)
                      : "rcx", "r11", "memory", "cc");
    return (LONG)result;
}
#elif defined(__arm__)
static inline LONG user_callback_call(ULONG function, ULONG a, ULONG b, ULONG c)
{
    register ULONG r0 __asm__("r0") = function;
    register ULONG r1 __asm__("r1") = a, r2 __asm__("r2") = b, r3 __asm__("r3") = c;
    __asm__ volatile ("svc %c4" : "+r"(r0)
                      : "r"(r1), "r"(r2), "r"(r3), "i"(USER_CALLBACK_ARM_SVC)
                      : "memory", "cc");
    return (LONG)r0;
}
#elif defined(__m68k__)
static inline LONG user_callback_call(ULONG function, ULONG a, ULONG b, ULONG c)
{
    register ULONG d0 __asm__("d0") = USER_CALLBACK_M68K_SELECTOR;
    register ULONG d1 __asm__("d1") = function;
    register ULONG d2 __asm__("d2") = a, d3 __asm__("d3") = b, d4 __asm__("d4") = c;
    __asm__ volatile ("trap #2" : "+d"(d0)
                      : "d"(d1), "d"(d2), "d"(d3), "d"(d4) : "memory", "cc");
    return (LONG)d0;
}
#endif

#if defined(__arm__) || defined(__m68k__) || (defined(__ILP32__) && defined(__x86_64__))
static __inline__ LONG Psigaltstack(const USER_CALLBACK_STACK *stack,
                                   USER_CALLBACK_STACK *old)
{
    return user_callback_call(USER_CALLBACK_ALTSTACK,(ULONG)(uintptr_t)stack,(ULONG)(uintptr_t)old,0);
}
#endif
#endif
#endif
