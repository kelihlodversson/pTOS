/* VFAT slot order, alias checksum and UTF-16 fields from FreeMiNT fatfs.c,
 * Copyright 1998-2010 Frank Naumann. pTOS presents the name as UTF-8.
 * GPL-2.0-or-later. */
#include "emutos.h"
#include "vfat_name.h"
#include "vfat_casefold.h"
#include "vfs_utf8.h"
#include "gemerror.h"
#include "string.h"

#define LAST_SLOT 0x40
#define LFN_ATTR 0x0f

static const UBYTE offsets[VFAT_SLOT_UNITS] = {1,3,5,7,9,14,16,18,20,22,24,28,30};

UBYTE vfat_checksum(const UBYTE alias[11])
{
    unsigned i;
    UBYTE sum = 0;
    for (i = 0; i < 11; i++)
        sum = ((sum >> 1) | ((sum & 1) << 7)) + alias[i];
    return sum;
}

/* Consume a slot in physical directory order. A new LAST entry starts a
 * distinct run even if a previous chain was interrupted. */
BOOL vfat_read_slot(VFAT_NAME *name, const UBYTE slot[32])
{
    unsigned i, ordinal = slot[0] & ~LAST_SLOT;

    if (!ordinal || ordinal > VFAT_SLOT_LIMIT || slot[11] != LFN_ATTR ||
        slot[12] || slot[26] || slot[27])
        goto invalid;
    if (slot[0] & LAST_SLOT) {
        name->slots = name->next = ordinal;
        name->checksum = slot[13];
    }
    if (ordinal != name->next || slot[13] != name->checksum)
        goto invalid;
    name->next--;
    for (i = 0; i < VFAT_SLOT_UNITS; i++) {
        const UBYTE *p = slot + offsets[i];
        name->units[(ordinal - 1) * VFAT_SLOT_UNITS + i] = p[0] | ((UWORD)p[1] << 8);
    }
    return TRUE;
invalid:
    name->slots = name->next = 0;
    return FALSE;
}

static BOOL legal(ULONG scalar)
{
    return scalar >= 32 && scalar != 0xffff &&
           (scalar >= 128 || !strchr("\"*/:<>?\\|", (char)scalar));
}

/* Decode all units before the caller publishes the staging buffer. On a
 * malformed chain the owner can still enumerate the following short entry. */
LONG vfat_read_name(const VFAT_NAME *name, const UBYTE alias[11],
                    char *output, size_t capacity)
{
    unsigned i, end, count;
    size_t bytes = 0;
    if (!name->slots || name->slots > VFAT_SLOT_LIMIT || name->next ||
        name->checksum != vfat_checksum(alias))
        return EFILNF;
    end = name->slots * VFAT_SLOT_UNITS;
    for (count = 0; count < end && name->units[count]; count++) {}
    if (count > VFAT_UNIT_LIMIT || count <= end - VFAT_SLOT_UNITS)
        return EFILNF;
    for (i = count + 1; i < end; i++)
        if (name->units[i] != 0xffff)
            return EFILNF;
    for (i = 0; i < count; i++) {
        ULONG scalar = name->units[i];
        unsigned width, shift;
        if (scalar >= 0xd800 && scalar <= 0xdbff) {
            UWORD low;
            if (++i == count)
                return EFILNF;
            low = name->units[i];
            if (low < 0xdc00 || low > 0xdfff)
                return EFILNF;
            scalar = 0x10000 + ((scalar - 0xd800) << 10) + (low - 0xdc00);
        } else if (scalar >= 0xdc00 && scalar <= 0xdfff)
            return EFILNF;
        if (!legal(scalar))
            return EFILNF;
        width = scalar < 0x80 ? 1 : scalar < 0x800 ? 2 : scalar < 0x10000 ? 3 : 4;
        if (width >= capacity - bytes)
            return ERANGE;
        if (width == 1) {
            output[bytes++] = (char)scalar;
        } else {
            shift = 6 * (width - 1);
            output[bytes++] = (char)((width == 2 ? 0xc0 : width == 3 ? 0xe0 : 0xf0) |
                                     (scalar >> shift));
            while (shift) {
                shift -= 6;
                output[bytes++] = (char)(0x80 | ((scalar >> shift) & 63));
            }
        }
    }
    output[bytes] = 0;
    return E_OK;
}

LONG vfat_prepare_name(VFAT_NAME *name, const char *input, const UBYTE alias[11])
{
    const UBYTE *p = (const UBYTE *)input;
    size_t bytes = strlen(input);
    unsigned used = 0, end;

    name->next = name->slots = 0;
    if (!bytes || !vfs_valid_utf8(p, bytes))
        return EACCDN;
    while (*p) {
        ULONG scalar = *p++;
        unsigned tail = 0;
        if (scalar >= 0xc0) {
            tail = scalar < 0xe0 ? 1 : scalar < 0xf0 ? 2 : 3;
            scalar &= 0x3f >> tail;
        }
        while (tail--)
            scalar = (scalar << 6) | (*p++ & 63);
        if (!legal(scalar))
            return EACCDN;
        if (used + (scalar > 0xffff ? 2 : 1) > VFAT_UNIT_LIMIT)
            return ERANGE;
        if (scalar > 0xffff) {
            scalar -= 0x10000;
            name->units[used++] = 0xd800 | (scalar >> 10);
            scalar = 0xdc00 | (scalar & 0x3ff);
        }
        name->units[used++] = scalar;
    }
    name->slots = (used + VFAT_SLOT_UNITS - 1) / VFAT_SLOT_UNITS;
    end = name->slots * VFAT_SLOT_UNITS;
    if (used < end) {
        name->units[used++] = 0;
        while (used < end)
            name->units[used++] = 0xffff;
    }
    name->checksum = vfat_checksum(alias);
    return E_OK;
}

void vfat_write_slot(const VFAT_NAME *name, unsigned ordinal, UBYTE slot[32])
{
    unsigned i;
    slot[0] = ordinal | (ordinal == name->slots ? LAST_SLOT : 0);
    slot[11] = LFN_ATTR;
    slot[12] = slot[26] = slot[27] = 0;
    slot[13] = name->checksum;
    for (i = 0; i < VFAT_SLOT_UNITS; i++) {
        UWORD unit = name->units[(ordinal - 1) * VFAT_SLOT_UNITS + i];
        slot[offsets[i]] = (UBYTE)unit;
        slot[offsets[i] + 1] = (UBYTE)(unit >> 8);
    }
}


/* Input is a validated UTF-8 component or a path assembled from such
 * components. The same scalar folding feeds both lookup and cookie hashing. */
ULONG vfat_fold_next(const char **name)
{
    const UBYTE *p = (const UBYTE *)*name;
    ULONG cp = *p++;
    unsigned tails, lo = 0, hi = ARRAY_SIZE(fold_ranges);
    if (cp < 128) {
        *name = (const char *)p;
        return cp >= 'A' && cp <= 'Z' ? cp + ('a' - 'A') : cp;
    }
    tails = cp < 0xe0 ? 1 : cp < 0xf0 ? 2 : 3;
    cp &= 0x3f >> tails;
    while (tails--)
        cp = (cp << 6) | (*p++ & 63);
    *name = (const char *)p;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        const struct fold_range *range = &fold_ranges[mid];
        if (cp < range->first)
            hi = mid;
        else if (cp > range->last)
            lo = mid + 1;
        else {
            if (range->step == 2 && ((cp - range->first) & 1))
                break;
            return cp + range->delta;
        }
    }
    return cp;
}

BOOL vfat_equal(const char *a, const char *b)
{
    while (*a && *b)
        if (vfat_fold_next(&a) != vfat_fold_next(&b))
            return FALSE;
    return !*a && !*b;
}
