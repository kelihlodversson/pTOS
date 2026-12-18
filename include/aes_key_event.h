/* Native AES keyboard result. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_AES_KEY_EVENT_H
#define PTOS_AES_KEY_EVENT_H
#include "kbd.h"

#define AES_KEY_DOWN   0x01
#define AES_KEY_UP     0x02
#define AES_KEY_CANCEL 0x04
#define AES_KEY_REPEAT 0x08
#define AES_KEY_GLOBAL 0x10

#define AES_KEY_META   0x20

typedef struct {
    uint16_t flags, physical, modifiers, logical;
    KBD_STATE chord;
} AES_KEY_EVENT;

#endif
