#ifndef FPOLL_KERNEL_H
#define FPOLL_KERNEL_H

#if CONF_WITH_FPOLL_TIME64
#include "fpoll_abi.h"

LONG xfpoll_time64(UQUAD address, UQUAD nfds, QUAD timeout);
LONG xfpoll_legacy(UQUAD address, UQUAD nfds, LONG timeout);
LONG xfselect_legacy(UWORD timeout, UQUAD read, UQUAD write, UQUAD except);

/* Single boot CPU. Timer C publishes the monotonic tick in IRQ context.
 * A provider may notify after publishing a change to its readiness level.
 * Notification retains no driver pointer and never dispatches a waiter. */
void fpoll_tick(void);
void fpoll_notify(void);
struct ksched_wait_observation;
void fpoll_observe(struct ksched_wait_observation *);
UQUAD fpoll_now(void);
#endif
#endif
