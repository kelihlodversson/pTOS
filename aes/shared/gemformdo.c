/* Original modal GEM form loop, shared with the userspace bindings.
 * Copyright 1999, Caldera Thin Clients, Inc.
 * Copyright 2002-2026 The EmuTOS development team. GPL version 2 or later. */
#include "aescontext.h"
#include "emutos.h"
#include "obdefs.h"
#include "gemformkey.h"
#include AES_MODAL_BINDINGS

#define FM_DO_LINK
#define FM_DO_TREE OBJECT
#define FM_DO_FIRST_FIELD(tree) fm_find_field(tree,0,FM_FORWARD)
#include "gemformdo_impl.h"
