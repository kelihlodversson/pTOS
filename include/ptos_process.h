/*
 * Native pTOS GEMDOS bindings for typed launch and process observation.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PTOS_PROCESS_H
#define PTOS_PROCESS_H

#include <mint/mintbind.h>
#include "job_control.h"
#include "pexecve.h"
#include "process_fd_abi.h"

static __inline__ long Pfdopen(void)
{
    return trap_1_w(GEMDOS_PFDOPEN);
}

static __inline__ long PexecveStart(const PEXECVE_LAUNCH *launch)
{
    return trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_START_ATTRS, (long)launch, sizeof(*launch), 0);
}

static __inline__ long PexecveDefer(const PEXECVE_LAUNCH *launch)
{
    return trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_DEFER_ATTRS, (long)launch, sizeof(*launch), 0);
}

static __inline__ long PexecveCancelDeferred(void)
{
    return trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_CANCEL_DEFERRED, 0, 0, 0);
}

static __inline__ long Pjobcontrol(short operation, short pid, short pgid)
{
    return trap_1_wwww(GEMDOS_PJOBCONTROL, operation, pid, pgid);
}

#endif
