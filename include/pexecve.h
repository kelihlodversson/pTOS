/*
 * pexecve.h - pTOS vector launch ABI constants
 *
 * Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PEXECVE_H
#define PEXECVE_H

/* pTOS extension beyond the FreeMiNT table and pTOS's 0x190-0x192 calls. */
#define GEMDOS_PEXECVE      0x193
#define PEXECVE_PATH_MAX    1024UL
#define PEXECVE_ARG_MAX     65536UL
#define PEXECVE_MAX_ENTRIES 1024UL

/* These modes take (record address, record size, zero) in the three
 * pointer slots of Pexecve. CANCEL_DEFERRED takes three zero slots. */
#define PEXECVE_START_ATTRS 101
#define PEXECVE_DEFER_ATTRS 300
#define PEXECVE_CANCEL_DEFERRED 301
#define PEXECVE_ACCESSORY 1UL
#define PEXECVE_STDIO     2UL /* Duplicate stdio_fd onto child descriptors 0 through 2. */
#define PEXECVE_DETACHED  4UL /* Auto-reap on exit without a parent wait or SIGCHLD. */
#define PEXECVE_CTTY      8UL /* Create a session and acquire the stdio PTY slave. */

#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>
typedef struct {
    uint32_t path, argv, envp;
    uint32_t directory;    /* Optional child-only CWD and default drive. */
    uint32_t classic_tail; /* Optional address of the original 128-byte tail. */
    uint32_t flags;
    int32_t process_fd;   /* Pfdopen descriptor, or -1. Deferred mode requires -1. */
    union {
        uint32_t reserved;
        int32_t stdio_fd; /* Caller descriptor, valid with PEXECVE_STDIO on start. */
    };
} __attribute__((aligned(4))) PEXECVE_LAUNCH;
typedef char PEXECVE_LAUNCH_LAYOUT[sizeof(PEXECVE_LAUNCH) == 32 &&
    __alignof__(PEXECVE_LAUNCH) == 4 && offsetof(PEXECVE_LAUNCH,process_fd) == 24 ? 1 : -1];
#endif

#endif
