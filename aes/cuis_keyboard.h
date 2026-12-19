/* Keyboard stream and focus policy. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CUIS_KEYBOARD_H
#define CUIS_KEYBOARD_H

#include "../fs/xfs.h"
#include "aspace_types.h"

struct cuis_client;
struct cuis_client *cuis_keyboard_context(ULONG handle);
void cuis_keyboard_focus(struct cuis_client *client, BOOL console);
void cuis_keyboard_retire(struct cuis_client *client);
ULONG cuis_keyboard_pointer_modifiers(void); /* Input IRQs excluded. */
extern const DEVDRV cuis_keyboard_device;
LONG cuis_keyboard_read(FILEPTR *file, VADDR address, LONG bytes);
LONG cuis_keyboard_ready(const FILEPTR *file, UWORD events);
long _cdecl cuis_keyboard_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec);
long _cdecl cuis_keyboard_ioctl(FILEPTR *file, UWORD command, void *data, ULONG bytes);

#endif
