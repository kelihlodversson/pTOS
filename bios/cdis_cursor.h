/* Packed scanout cursor presentation. */
#ifndef PTOS_CDIS_CURSOR_H
#define PTOS_CDIS_CURSOR_H
#include "portab.h"
struct mform;

void cdis_cursor_set(LONG x, LONG y, const struct mform *form, BOOL hidden);
void cdis_cursor_pause(BOOL pause);
void vdi_legacy_scanout_pointer(BOOL hide);

#endif
