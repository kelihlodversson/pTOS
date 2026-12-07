/*
 * entry.h - ARM user-process entry contract
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef ARM_ENTRY_H
#define ARM_ENTRY_H

/*
 * Legacy C/accessory entry receives the BASEPAGE pointer in r0. Standard ELF
 * entry receives an optional finalizer in r0 (zero from the kernel). r1
 * identifies the entry kind for ordinary C and accessory startup.
 */
#define ARM_ENTRY_PROGRAM       0
#define ARM_ENTRY_ACCESSORY     1

/*
 * Desk accessories replace this temporary stack during startup.  It must be
 * retained in their loaded basepage allocation because pstart()/gotopgm()
 * enters them without proc_go()'s normal process stack setup.
 */
#define ARM_ACCESSORY_STARTUP_STACK_SIZE 1024UL

#ifdef ASM_SOURCE
#include "user_callback.h"
#endif

#if defined(ASM_SOURCE) && CONF_WITH_USER_CALLBACKS
/* IP holds the SVC immediate, r0 the chosen handler. Other selector classes
 * can block. An active callback only uses GEMDOS's restricted allowlist and
 * the typed callback entry. The dispatch frame preserves the original IP. */
.macro ARM_CALLBACK_FILTER_SVC
    cmp ip,#USER_CALLBACK_ARM_SVC
    ldreq r0,=C_SYM(arm_callback_svc)
    beq .Lcallback_route_done\@
    cmp ip,#1
    beq .Lcallback_route_done\@
    ldr ip,=C_SYM(arm_callback_active_flag)
    ldr ip,[ip]
    cmp ip,#0
    ldrne r0,=C_SYM(arm_callback_denied_svc)
.Lcallback_route_done\@:
.endm
#endif

#endif /* ARM_ENTRY_H */
