/* Interrupt backend for CUIS input. */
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
void cuis_compose_run(void);
BOOL cuis_scanout_publishing(void);
/* Supply one private work buffer at boot for a device that uploads scanout. */
void cuis_set_composition_buffer(UBYTE *buffer, ULONG bytes);
BOOL cuis_scanout_tracks_damage(void);
#endif
/* Snapshot the BIOS key modifiers while IRQs are masked. */
ULONG cuis_input_modifiers(void);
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
