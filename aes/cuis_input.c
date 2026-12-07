/* Interrupt masking, atomic check/sleep and BIOS events for CUIS. */
#include "emutos.h"
#include "fpoll_kernel.h"
#include "cuis_input.h"
#include "tosvars.h"
#include "../bios/bios.h"
#include "../bios/ikbd.h"
#include "../bdos/native_sched_backend.h"
#if CONF_WITH_USER_CALLBACKS
#include "../bdos/user_callback.h"
void cuis_input_pointer_callback(PD *owner, UWORD channel, LONG a, LONG b, UQUAD packet)
{
    user_callback_pointer_event(owner,channel,a,b,packet);
}
#endif
#if CONF_WITH_X86_64_MEMTEST
#include "../bios/machine/pc-x86_64/pc_x86_64_memtest.h"
void cuis_input_test_wait(ULONG events) { x86_64_memtest_cuis_wait(events); }
#endif
UQUAD cuis_input_lock(void)
{
    return native_sched_irq_save();
}
void cuis_input_unlock(UQUAD flags)
{
#if ARCH_X86_64
    if (!(flags & 0x200)) native_sched_irq_disable();
#endif
    native_sched_irq_restore(flags);
}
void cuis_input_idle(void)
{
#if ARCH_X86_64 && CONF_WITH_CDIS_SURFACES
    cuis_compose_tick();
#endif
    native_sched_wait_irq();
}
ULONG cuis_input_ticks(void)
{
    return (ULONG)fpoll_now();
}

ULONG cuis_input_modifiers(void)
{
    return shifty & 15;
}

void cuis_input_call_pointer(SBYTE *packet)
{
#if ARCH_M68K
    bios_call_mousevec(packet);
#else
    kbdvecs.mousevec((UBYTE *)packet);
#endif
}
