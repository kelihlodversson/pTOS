/* Original AES form field search and keyboard decisions.
 * Copyright 1999, Caldera Thin Clients, Inc.
 * Copyright 2002-2026 The EmuTOS development team. GPL version 2 or later. */
#include "emutos.h"
#include "obdefs.h"
#include "scancode.h"
#include "gemformkey.h"
#include AES_FORMKEY_BINDINGS

#define FM_TREE OBJECT
#define FM_LINK
#define FM_FIND_FIELD fm_find_field
#define FM_READ_FIELD(tree,obj,flags,state) \
    ((flags) = (tree)[obj].ob_flags, (state) = (tree)[obj].ob_state, TRUE)
#include "gemformkey_impl.h"
