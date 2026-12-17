/*
 * mman.h - native GEMDOS private mapping ABI (#660)
 *
 * Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PTOS_MMAN_H
#define PTOS_MMAN_H

/* FreeMiNT reserves 0x17e/0x17f for mmap/munmap, without signatures.
 * Mprot at 0x17c is a pTOS extension using a currently unassigned slot. */
/* m68k Mbindalloc(base, bytes, related), three LONG arguments. A positive
 * size binds contiguous complete private mmap runs as one Mfree/Mshrink
 * allocation. The public base can be inside the first page. A nonzero
 * related names a previously bound block immediately above this one.
 * The relationship uses its birth identity, including in a private clone.
 * A query with related set verifies that relationship. */
#define GEMDOS_MBINDALLOC 0x196
#define MBLOCK_SIZE          0 /* logical bytes */
#define MBLOCK_IDLE_SIZE    -1 /* also require that no lease pins the range */
/* Query a writable range within one allocation. The third argument points
 * to an ULONG[3]: byte count in, followed by the birth identity (high, low)
 * out. A mapping recreated at the same address has a new identity. */
#define MBLOCK_IDENTITY     -2
#define GEMDOS_MPROT  0x17c
#define GEMDOS_MMAP   0x17e
#define GEMDOS_MUNMAP 0x17f

#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4
/* m68k Mprot selector for one private mmap page containing code and data. */
#define PROT_M68K_TEXTDATA 0x100

#define MAP_SHARED          0x01
#define MAP_PRIVATE         0x02
#define MAP_FIXED           0x10
#define MAP_ANONYMOUS       0x20
#define MAP_ANON            MAP_ANONYMOUS
#define MAP_FIXED_NOREPLACE 0x100000
/* The mapping follows the creating process and any descendants that retain
 * it. Other processes sharing the VM do not retain it merely by sharing VM. */
#define MAP_SCOPED          0x200000

/* Preferred automatic placement; explicit mappings use the broader user
 * ranges of include/procmem.h, avoiding images and other reservations. */
#define PTOS_MMAP_BASE  0x01000000UL
#define PTOS_MMAP_LIMIT 0x0f000000UL
#define PTOS_MMAP_MIN   0x00010000UL

/* The low m68k window is opt-in via MAP_FIXED_NOREPLACE. */
#ifdef __m68k__
#include "m68k_lowmem.h"
#define PTOS_MMAP_FIXED_MIN M68K_LOW_KERNEL_LIMIT
#else
#define PTOS_MMAP_FIXED_MIN PTOS_MMAP_MIN
#endif

/* Native calls, all scalar arguments in syscall slots:
 * Mmap(address, length, protection, flags, fd, offset) -> address or error
 * Munmap(address, length) -> E_OK or error
 * Mprot(address, length, protection) -> E_OK or error
 *
 * MAP_PRIVATE|MAP_ANONYMOUS ignores fd and requires offset 0.
 * Private file mappings accept byte offsets. RAMFS MAP_SHARED is page-aligned
 * and data-only. Every mapped page must begin before EOF
 * and at a signed 32-bit file offset. The final partial page is zero-filled.
 * Mappings retain the open backing independently of Fclose/unlink. Clean
 * pages share backing; private writes copy before modifying a page.
 * MAP_FIXED is unsupported; MAP_FIXED_NOREPLACE never replaces a mapping.
 * An ordinary address is a hint. Lengths are rounded up to pages. Munmap
 * and Mprot require page-aligned addresses. Mprot supports NONE, R, RW, RX;
 * hardware read access is implied by WRITE/EXEC. Ordinary W+X is refused.
 * On m68k, Mprot accepts PROT_M68K_TEXTDATA alone for exactly one page
 * of a caller-owned mmap reservation after the loader has populated it.
 * Anonymous pages and the final file-page tail are zero-filled. All
 * mappings are reclaimed on process exit. Shared writes require a read/write
 * open and update RAMFS directly.
 * These are GEMDOS error returns, not libc's MAP_FAILED/errno convention.
 */

#endif
