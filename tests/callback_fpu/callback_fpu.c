/* A timer vector must preserve the interrupted m68k application's FPU. */
#include "test.h"
#include "../../include/user_callback.h"

/* The harness compiles for the soft-float ABI. These instructions are
 * shared by the external coprocessors and the 68040/68060. */
__asm__(".cpu 68040");

static volatile unsigned int ticks;

static void timer_vector(void)
{
    ULONG different = 321;

    __asm__ volatile ("fmove.l %0,%%fp0" : : "d"(different) : "memory");
    ticks++;
}

void test_callback_fpu(void);
void test_callback_fpu(void)
{
    USER_CALLBACK_TIMER_RESULT previous, reply;
    ULONG pattern = 123, after;
    volatile unsigned long spins;
    ptest_begin("m68k typed callback FPU preservation");
    ticks = 0;
    if (user_callback_call(USER_CALLBACK_TIMER_EXCHANGE,(ULONG)timer_vector,
                           (ULONG)&previous,0) != 0) {
        ptest_fail("timer exchange failed");
        return;
    }
    __asm__ volatile ("fmove.l %0,%%fp0" : : "d"(pattern) : "memory");
    for (spins = 0; spins < 10000000UL && ticks < 2; spins++) { }
    __asm__ volatile ("fmove.l %%fp0,%0" : "=d"(after) : : "memory");
    ptest_assert_msg(user_callback_call(USER_CALLBACK_TIMER_EXCHANGE,previous.old_handler,
                                       (ULONG)&reply,0) == 0,
                     "timer restoration failed");
    ptest_assert_msg(ticks >= 2, "timer did not deliver callbacks with an active FPU");
    ptest_assert_msg(after == pattern, "callback changed the interrupted FP0");
    ptest_pass();
}
