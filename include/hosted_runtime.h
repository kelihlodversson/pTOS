/* Native GEMDOS interfaces used by hosted C and C++. GPL-2.0-or-later. */
#ifndef HOSTED_RUNTIME_H
#define HOSTED_RUNTIME_H

#include "portab.h"

#define GEMDOS_FSTAT64      0x14b
#define GEMDOS_FFSTAT64     0x15d
#define GEMDOS_TGETTIMEOFDAY 0x155
#define GEMDOS_TSETTIMEOFDAY 0x156
#define GEMDOS_FLINK 0x12d
#define GEMDOS_FSYMLINK 0x12e
#define GEMDOS_FREADLINK 0x12f
#define GEMDOS_TCLOCK_GETTIME64 0x1c0
#define GEMDOS_PWAITWORD       0x1c1
#define GEMDOS_PWAKEWORD       0x1c2
#define GEMDOS_PSETTHREADPTR   0x1c3
#define GEMDOS_PGETTHREADPTR   0x1c4

#define PTOS_CLOCK_REALTIME  0
#define PTOS_CLOCK_MONOTONIC 1

/* The 68k FreeMiNT STAT offsets are also used by ARM and x32. */
typedef struct __attribute__((packed, aligned(2))) {
    QUAD seconds;
    ULONG nanoseconds;
} GEMDOS_STAT_TIME;

typedef struct __attribute__((packed, aligned(2))) {
    QUAD device;
    ULONG inode, mode, links, uid, gid;
    QUAD special_device;
    GEMDOS_STAT_TIME access, modification, change;
    QUAD size, blocks;
    ULONG block_size, flags, generation;
    LONG reserved[7];
} GEMDOS_STAT64;

_Static_assert(sizeof(GEMDOS_STAT64) == 128, "FreeMiNT STAT size");
_Static_assert(offsetof(GEMDOS_STAT64, special_device) == 28, "FreeMiNT STAT rdev");
_Static_assert(offsetof(GEMDOS_STAT64, access) == 36, "FreeMiNT STAT timestamps");
_Static_assert(offsetof(GEMDOS_STAT64, size) == 72, "FreeMiNT STAT size field");

typedef struct {
    LONG seconds, microseconds;
} GEMDOS_TIMEVAL32;

typedef struct {
    LONG minutes_west, dst_time;
} GEMDOS_TIMEZONE32;

typedef struct {
    QUAD seconds;
    ULONG nanoseconds;
    ULONG reserved;
} GEMDOS_TIMESPEC64;

_Static_assert(sizeof(GEMDOS_TIMESPEC64) == 16, "native time64 size");

LONG gemdos_gettimeofday(uintptr_t, uintptr_t);
LONG gemdos_settimeofday(uintptr_t, uintptr_t);
LONG gemdos_clock_gettime(WORD, uintptr_t);
GEMDOS_TIMESPEC64 gemdos_realtime(void);
LONG gemdos_wait_word(uintptr_t, ULONG, uintptr_t, WORD);
LONG gemdos_wake_word(uintptr_t, ULONG);
LONG gemdos_set_thread_pointer(uintptr_t);
LONG gemdos_get_thread_pointer(uintptr_t);

#endif
