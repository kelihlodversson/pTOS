/* Interrupt backend for the currently x32-only CUIS input path. */
#ifndef CUIS_INPUT_H
#define CUIS_INPUT_H
#include "portab.h"
UQUAD cuis_input_lock(void);
void cuis_input_unlock(UQUAD flags);
/* Called with IRQs masked; returns with IRQs masked after one interrupt. */
void cuis_input_idle(void);
ULONG cuis_input_ticks(void);
#if CONF_WITH_CDIS_SURFACES
void cuis_compose_tick(void);
void cuis_scanout_pointer(BOOL hide);
#endif
BOOL cuis_input_standard_pointer(void);
BOOL cuis_input_pointer_state(LONG *x, LONG *y, ULONG *buttons);
/* IRQs masked; platform state without callbacks or event consumption.
 * The core reconciles initialized custom-vector CUIS position/buttons. */
void cuis_input_snapshot(LONG *x, LONG *y, ULONG *buttons, ULONG *modifiers);
void cuis_input_clip_pointer(LONG *x, LONG *y);
void cuis_input_call_pointer(SBYTE *packet);
#if CONF_WITH_USER_CALLBACKS
#include "bdosdefs.h"
/* Applies the returned coordinates only while that routed packet still
 * owns the active pointer region. Returns the current coordinates. */
void cuis_pointer_callback_result(PD *owner, UQUAD packet, LONG *x, LONG *y);
void cuis_input_pointer_callback(PD *owner, UWORD channel, LONG a, LONG b, UQUAD packet);
#endif
#if CONF_WITH_X86_64_MEMTEST
void cuis_input_test_wait(ULONG events);
#endif
#endif
