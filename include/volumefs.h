/* XFS volume directory. GPL-2.0-or-later. */
#ifndef PTOS_VOLUMEFS_H
#define PTOS_VOLUMEFS_H

#include "portab.h"

#define VOLUMEFS_DRIVE ('V' - 'A')
#define VOLUMEFS_RAM_PATH "V:\\ram"

void volumefs_init(void);

#endif
