/*
 * relocate.c - userspace ELF32 RELA planning and eager binding (#660)
 * Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "relocate.h"

typedef struct {
    uint32_t offset, info;
    int32_t addend;
} DL_RELA;

#define DL_REL_SIZE 8                    /* offset and info: the addend is in the place */

static void copy_bytes(void *dst, const void *src, uint32_t bytes)
{
    unsigned char *d = dst;
    const unsigned char *s = src;

    while (bytes--)
        *d++ = *s++;
}

static const unsigned char *at(const DL_OBJECT *o, uint32_t va, uint32_t size)
{
    if (va < o->link_base || va - o->link_base > o->image_size ||
        size > o->image_size - (va - o->link_base))
        return 0;
    return o->image + (va - o->link_base);
}

static int overlap(uint32_t a, uint32_t n, uint32_t b, uint32_t m)
{
    return n && m && (uint64_t)a < (uint64_t)b + m &&
           (uint64_t)b < (uint64_t)a + n;
}

static int metadata(const DL_OBJECT *o, uint32_t va, uint32_t size)
{
    return overlap(va, size, o->dynamic, o->dynamic_size) ||
           overlap(va, size, o->strtab, o->strsz) ||
           overlap(va, size, o->symtab, o->nchain * sizeof(DL_SYMBOL)) ||
           overlap(va, size, o->hash, 8 + (o->nbucket + o->nchain) * 4) ||
           overlap(va, size, o->rela, o->relasz) ||
           overlap(va, size, o->rel, o->relsz) ||
           overlap(va, size, o->jmprel, o->pltrelsz);
}

static int host_overlap(const void *image, uint32_t size,
                         const void *other, uint32_t bytes)
{
    uintptr_t a = (uintptr_t)image, b = (uintptr_t)other;

    return size && bytes && (a <= b ? b - a < size : a - b < bytes);
}

static int plan_copy(const DL_OBJECT *o, const DL_RELA *rel,
                     const DL_OBJECT *const *scope, uint32_t count,
                     const DL_IMAGE *const *images, uint32_t *width,
                     const unsigned char **source)
{
    DL_SYMBOL target, definition;
    const char *name;
    uint32_t i, address;
    unsigned int bind;
    int rc;

    if (!images || !count || scope[0]->image != o->image)
        return DL_UNSUPPORTED;
    if (!(rel->info >> 8) || dl_read_symbol(o, rel->info >> 8, &target))
        return DL_BAD_ELF;
    name = dl_string(o, target.name);
    bind = target.info >> 4;
    if (!name || !*name || target.value != rel->offset || !target.size ||
        !target.shndx || target.shndx >= 0xff00 || (target.other & 3) ||
        (target.info & 15) != 1 || (bind != 1 && bind != 2))
        return DL_BAD_ELF;

    /* Skip the executable's copy. Ordinary references from dependencies
     * still resolve against that destination through the normal scope. */
    for (i = 1; i < count; i++) {
        rc = dl_find_symbol(scope[i], name, &definition, &address);
        if (rc == DL_NOT_FOUND)
            continue;
        if (rc)
            return rc;
        if ((definition.info & 15) != 1 || definition.shndx >= 0xff00 ||
            (definition.other & 3) || definition.size != target.size)
            return DL_UNSUPPORTED;
        if (!images[i] ||
            !dl_image_range(images[i], definition.value, definition.size, DL_PF_R))
            return DL_BAD_ELF;
        *source = at(scope[i], definition.value, definition.size);
        if (!*source || host_overlap(o->image, o->image_size, *source, definition.size))
            return DL_BAD_ELF;
        *width = target.size;
        return DL_OK;
    }
    return DL_UNRESOLVED;
}

int dl_relocate(const DL_OBJECT *o, unsigned char *image,
                const DL_OBJECT *const *scope, uint32_t scope_count,
                const DL_WRITE_RANGE *ranges, uint32_t range_count,
                DL_RELOC_WRITE *work, uint32_t capacity, uint32_t *written,
                const DL_RELOC_BACKEND *backend,
                const DL_IMAGE *const *copy_images)
{
    uint32_t i, j, table, start, size, pos, used = 0, symbol, place;
    uint32_t total, entry, main_va, main_size, main_ent, seen, other, pltrel;
    uint64_t value;
    const unsigned char *source;
    DL_RELA rel;
    DL_RELOC_KIND kind;
    int rc, writable;

    *written = 0;
    if (!o || !image || image != o->image || !backend ||
        !backend->kind || !backend->value || scope_count > DL_MAX_OBJECTS ||
        (scope_count && !scope) || (range_count && !ranges))
        return DL_BAD_ELF;
    if (range_count > DL_MAX_WRITE_RANGES)
        return DL_UNSUPPORTED;
    if (o->features || (o->flags & ~8U) || (o->flags1 & ~0x08000001U))
        return DL_UNSUPPORTED;
    /* The table kind is the architecture's: the other one must not be there. */
    entry = backend->rel ? DL_REL_SIZE : sizeof(DL_RELA);
    main_va = backend->rel ? o->rel : o->rela;
    main_size = backend->rel ? o->relsz : o->relasz;
    main_ent = backend->rel ? o->relent : o->relaent;
    seen = backend->rel ? (o->reloc_seen >> 6) & 7 : o->reloc_seen & 7;
    other = backend->rel ? o->reloc_seen & 7 : (o->reloc_seen >> 6) & 7;
    pltrel = backend->rel ? 17 : 7;         /* DT_REL, DT_RELA */
    if (other)
        return DL_UNSUPPORTED;
    /* The table triplets and PLT metadata must be complete.  The entry size
     * alone is allowed for PLT-only output, whose encoding DT_PLTREL identifies. */
    if ((seen & 3 && seen != 7) || ((seen & 4) && main_ent != entry) ||
        ((o->reloc_seen & 56) && (o->reloc_seen & 56) != 56))
        return DL_BAD_ELF;
    if ((o->reloc_seen & 56) && o->pltrel != pltrel)
        return DL_UNSUPPORTED;
    if (main_size % entry || o->pltrelsz % entry ||
        (main_size && !at(o, main_va, main_size)) ||
        (o->pltrelsz && !at(o, o->jmprel, o->pltrelsz)))
        return DL_BAD_ELF;
    total = main_size / entry;
    if (overlap(main_va, main_size, o->jmprel, o->pltrelsz)) {
        if (o->jmprel < main_va || o->pltrelsz > main_size ||
            o->jmprel - main_va > main_size - o->pltrelsz ||
            (o->jmprel - main_va) % entry)
            return DL_BAD_ELF;
    } else {
        total += o->pltrelsz / entry;
    }
    if (total > DL_MAX_RELOCATIONS)
        return DL_UNSUPPORTED;
    if (capacity > DL_MAX_RELOCATIONS)
        capacity = DL_MAX_RELOCATIONS;
    if ((capacity && !work) ||
        host_overlap(image, o->image_size, work, capacity * sizeof(*work)))
        return DL_BAD_ELF;
    for (i = 0; i < scope_count; i++)
        if (!scope[i] || host_overlap(scope[i]->image, scope[i]->image_size,
                                       work, capacity * sizeof(*work)))
            return DL_BAD_ELF;
    for (i = 0; i < range_count; i++)
        if (!ranges[i].size || !at(o, ranges[i].address, ranges[i].size))
            return DL_BAD_ELF;

    for (table = 0; table < 2; table++) {
        start = table ? o->jmprel : main_va;
        size = table ? o->pltrelsz : main_size;
        for (pos = 0; pos < size; pos += entry) {
            if (!table && overlap(start + pos, entry, o->jmprel, o->pltrelsz))
                continue;              /* PLT subset handled once below */
            rel.addend = 0;
            copy_bytes(&rel, at(o, start + pos, entry), entry);
            rc = backend->kind(rel.info & 255, &kind);
            if (rc)
                return rc;
            source = 0;
            if (kind.flags & DL_RELOC_COPY) {
                if (table) return DL_UNSUPPORTED;
                rc = plan_copy(o, &rel, scope, scope_count, copy_images, &kind.width, &source);
                if (rc) return rc;
            } else {
                if (!kind.width)
                    continue;          /* R_*_NONE */
                if (kind.width != 4 && kind.width != 8)
                    return DL_UNSUPPORTED;
            }
            if (table && !(kind.flags & DL_RELOC_PLT))
                return DL_UNSUPPORTED;
            if (!at(o, rel.offset, kind.width) ||
                metadata(o, rel.offset, kind.width) ||
                (uint64_t)rel.offset + o->bias + kind.width - 1 > UINT32_MAX)
                return DL_BAD_ELF;
            writable = 0;
            for (i = 0; i < range_count; i++)
                if (rel.offset >= ranges[i].address &&
                    rel.offset - ranges[i].address <= ranges[i].size &&
                    kind.width <= ranges[i].size - (rel.offset - ranges[i].address))
                    writable = 1;
            if (!writable)
                return DL_BAD_ELF;
            value = 0;
            if (!source) {
                if ((kind.flags & DL_RELOC_RELATIVE) && (rel.info >> 8))
                    return DL_BAD_ELF;
                if (backend->rel)       /* the addend is what the place holds */
                    copy_bytes(&rel.addend, at(o, rel.offset, 4), 4);
                symbol = 0;
                if (kind.flags & DL_RELOC_SYMBOL) {
                    rc = dl_resolve_symbol(o, rel.info >> 8, scope, scope_count, &symbol);
                    if (rc)
                        return rc;
                }
                place = rel.offset + o->bias;
                rc = backend->value(rel.info & 255, o->bias, symbol,
                                     rel.addend, place, &value);
                if (rc)
                    return rc;
            }
            if (used == capacity)
                return DL_NO_SPACE;
            for (j = 0; j < used; j++)
                if (overlap(rel.offset - o->link_base, kind.width,
                             work[j].offset, work[j].width))
                    return DL_BAD_ELF;
            work[used].offset = rel.offset - o->link_base;
            work[used].width = kind.width;
            work[used].source = source;
            work[used++].value = value;
        }
    }
    /* No operation above has written an object byte. Source tables and all
     * destinations are validated, and the plan is separate from the images. */
    for (i = 0; i < used; i++) {
        if (work[i].source) {
            copy_bytes(image + work[i].offset, work[i].source, work[i].width);
        } else if (work[i].width == 4) {
            uint32_t word = (uint32_t)work[i].value;

            copy_bytes(image + work[i].offset, &word, 4);
        } else {
            copy_bytes(image + work[i].offset, &work[i].value, 8);
        }
    }
    *written = used;
    return DL_OK;
}
