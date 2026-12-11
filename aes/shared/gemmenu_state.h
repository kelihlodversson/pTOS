/* Compute the next GEM object state without painting. */
#ifndef GEMMENU_STATE_H
#define GEMMENU_STATE_H
#include "portab.h"

static inline UWORD gem_menu_state(UWORD state, UWORD mask, BOOL set)
{
    return set ? state | mask : state & ~mask;
}
#endif
