/* GEMDOS process observation descriptor ABI. */
#ifndef PROCESS_FD_ABI_H
#define PROCESS_FD_ABI_H

#include "process_completion.h"

#define GEMDOS_PFDOPEN 0x19a
#define PFD_INFO 0x5050 /* Fcntl: copy one PROCESS_COMPLETION, even before ready. */

#endif
