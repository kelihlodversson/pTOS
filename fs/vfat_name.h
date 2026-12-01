/* VFAT long names on disk, shared by the directory reader and writer.
 * The caller owns the scratch space for one name across sector boundaries.
 * GPL-2.0-or-later. */
#ifndef VFAT_NAME_H
#define VFAT_NAME_H

#include "portab.h"

#define VFAT_UNIT_LIMIT 255
#define VFAT_SLOT_UNITS 13
#define VFAT_SLOT_LIMIT 20

typedef struct {
    UWORD units[VFAT_SLOT_LIMIT * VFAT_SLOT_UNITS];
    UBYTE slots, next, checksum;
} VFAT_NAME;

ULONG vfat_fold_next(const char **name);
BOOL vfat_equal(const char *a, const char *b);
UBYTE vfat_checksum(const UBYTE alias[11]);
BOOL vfat_read_slot(VFAT_NAME *name, const UBYTE slot[32]);
LONG vfat_read_name(const VFAT_NAME *name, const UBYTE alias[11],
                    char *output, size_t capacity);
LONG vfat_prepare_name(VFAT_NAME *name, const char *input, const UBYTE alias[11]);
void vfat_write_slot(const VFAT_NAME *name, unsigned ordinal, UBYTE slot[32]);

#endif
