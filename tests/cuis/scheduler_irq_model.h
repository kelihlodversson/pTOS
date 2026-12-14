/* Hosted ownership tests do not execute privileged local IRQ instructions.
 * Keep the production CPU/root helpers and model only IRQ exclusion. */
#define native_sched_irq_save scheduler_privileged_irq_save
#define native_sched_irq_restore scheduler_privileged_irq_restore
#define native_sched_irq_disable scheduler_privileged_irq_disable
#include "../../bdos/native_sched_backend.h"
#undef native_sched_irq_save
#undef native_sched_irq_restore
#undef native_sched_irq_disable
static uintptr_t scheduler_model_flags=0x200;
static inline uintptr_t native_sched_irq_save(void)
{ uintptr_t old=scheduler_model_flags; scheduler_model_flags=0; return old; }
static inline void native_sched_irq_restore(uintptr_t flags) { scheduler_model_flags=flags; }
static inline void native_sched_irq_disable(void) { scheduler_model_flags=0; }

#include "ksched_cleanup.h"
static PD *legacy_cleanup_process;
static KSCHED_CLEANUP_STATE legacy_cleanup_state;
KSCHED_CLEANUP_STATE *kproc_legacy_cleanup(PD *pd, UQUAD *identity)
{
    BOOL tracked = pd && pd == legacy_cleanup_process;

    if (identity) *identity = tracked ? 101 : 0;
    return tracked ? &legacy_cleanup_state : NULL;
}

#if CONF_WITH_CDIS_SURFACES
#include "cdis_console.h"
void cdis_scanout_run(void) { }
#if CONF_WITH_CUIS
#include "../../bdos/cdis_service.h"
/* The scheduler model has no CDIS backings to reclaim. */
void cdis_reap_images(void) { }
#endif
#endif
