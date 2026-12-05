/* Shared defaults for new GEM windows. Existing window colours stay local. */
#ifndef LIBAES_WINDOW_SETTINGS_H
#define LIBAES_WINDOW_SETTINGS_H

#include "portab.h"
#include "gemframeids.h"

typedef struct {
    WORD top[NUM_ELEM], bottom[NUM_ELEM];
} AES_WINDOW_COLOURS;

LONG aes_window_defaults_load(AES_WINDOW_COLOURS *colours);
LONG aes_window_defaults_set(WORD gadget, WORD top, WORD bottom);

#endif
