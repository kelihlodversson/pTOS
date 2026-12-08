/* Packed scanout cursor presentation. */
#ifndef PTOS_CDIS_CURSOR_H
#define PTOS_CDIS_CURSOR_H
#include "portab.h"
struct mform;

void cdis_cursor_set(LONG x, LONG y, const struct mform *form, BOOL hidden);
void cdis_cursor_pause(BOOL pause);
BOOL cdis_cursor_intersects(LONG left, LONG top, LONG right, LONG bottom);
#if CONF_WITH_VIRTIO_GPU
void cdis_cursor_refresh(void);
#endif

#endif
