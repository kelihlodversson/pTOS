/* Private ELF mapping and protection. SPDX-License-Identifier: GPL-2.0-or-later */
#include "file_image.h"
#include "../../include/mman.h"

#define FILE_LIMIT 0x00800000U
static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static uint32_t map(uint32_t size)
{
    int64_t at = dl_syscall(GEMDOS_MMAP, 0, size, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS, UINT64_MAX, 0);
    return at > 0 ? (uint32_t)at : 0;
}
static uint32_t map_file(uint32_t at, uint32_t size, uint32_t prot, int handle, uint32_t offset)
{
    int64_t result = dl_syscall(GEMDOS_MMAP, at, size, prot,
        MAP_PRIVATE | (at ? MAP_FIXED_NOREPLACE : 0), handle, offset);
    return result > 0 ? (uint32_t)result : 0;
}
static void unmap(uint32_t address, uint32_t size)
{
    if (address) dl_syscall(GEMDOS_MUNMAP, address, size, 0, 0, 0, 0);
}
static int protect(uint32_t address, uint32_t size, uint32_t prot)
{
    return !size || dl_syscall(GEMDOS_MPROT, address, size, prot, 0, 0, 0) == 0;
}
void dl_file_writable(DL_FILE_IMAGE *o)
{
    uint32_t i;
    o->nwritable = 0;
    for (i = 0; i < o->plan.nload; i++)
        if (o->plan.loads[i].flags & DL_PF_W) {
            o->writable[o->nwritable].address = o->plan.loads[i].address;
            o->writable[o->nwritable++].size = o->plan.loads[i].memsz;
        }
}

/* Map each unambiguous segment page from the retained file. Shared boundary
 * pages or non-page-congruent layouts use anonymous copies instead. Extra file
 * bytes outside a segment's logical extent may occupy its rounded file page,
 * as in ordinary ELF mappings; only actual BSS requires zeroing. */
static int populate(DL_FILE_IMAGE *o, uint32_t file, uint32_t address, int handle)
{
    uint32_t i, j, page, bias = address - o->plan.base;
    for (i = 0; i < o->plan.nload; i++) {
        DL_LOAD *l = &o->plan.loads[i];
        uint32_t file_end = l->address + l->filesz;
        for (page = l->address & ~4095U; l->filesz && page < file_end; page += 4096) {
            uint32_t begin = page > l->address ? page : l->address;
            uint32_t end = page + 4096 < file_end ? page + 4096 : file_end;
            uint32_t at, offset = l->offset + begin - l->address;
            int direct = (l->offset & 4095) == (l->address & 4095) &&
                         l->offset >= (l->address & 4095);
            for (j = 0; direct && j < o->plan.nload; j++) {
                DL_LOAD *other = &o->plan.loads[j];
                if (j != i && other->memsz && page < other->address + other->memsz &&
                    other->address < page + 4096) direct = 0;
            }
            if (direct) {
                uint32_t protection = PROT_READ;
                /* Partial-page BSS must be zeroed through private COW even
                 * for an ultimately read-only or executable segment. seal()
                 * installs the final permissions after population/binding. */
                if ((l->flags & DL_PF_W) ||
                    (l->memsz > l->filesz && file_end < page + 4096))
                    protection |= PROT_WRITE;
                offset -= begin - page;
                if (dl_syscall(GEMDOS_MUNMAP, bias + page, 4096, 0, 0, 0, 0) ||
                    map_file(bias + page, 4096, protection,
                             handle, offset) != bias + page) return 0;
            } else {
                const unsigned char *from = (const unsigned char *)(uintptr_t)(file + offset);
                unsigned char *to = (unsigned char *)(uintptr_t)(bias + begin);
                for (at = begin; at < end; at++) *to++ = *from++;
            }
        }
        if (l->memsz > l->filesz && (file_end & 4095)) {
            uint32_t end = (file_end + 4095) & ~4095U;
            if (end > l->address + l->memsz) end = l->address + l->memsz;
            for (page = file_end; page < end; page++)
                *(unsigned char *)(uintptr_t)(bias + page) = 0;
        }
    }
    return dl_image_view(&o->plan, (const unsigned char *)(uintptr_t)address, bias, &o->object) == DL_OK;
}
int dl_file_seal(DL_FILE_IMAGE *o)
{
    uint32_t i;
    if (o->reservation) {
        if (!protect(o->reservation, o->reservation_size, PROT_NONE)) return 0;
        for (i = 0; i < o->plan.nload; i++) {
            DL_LOAD *l = &o->plan.loads[i];
            uint32_t first = l->address & ~4095U;
            uint32_t end = (l->address + l->memsz + 4095) & ~4095U;
            uint32_t prot = PROT_READ;
            if (l->flags & DL_PF_W) prot |= PROT_WRITE;
            if (l->flags & DL_PF_X) prot |= PROT_EXEC;
            if (!protect(o->object.bias + first, end - first, prot)) return 0;
        }
    }
    return protect(o->object.bias + o->plan.relro, o->plan.relro_size, PROT_READ);
}

void dl_file_close(DL_FILE_IMAGE *o)
{
    unmap(o->reservation, o->reservation_size);
    o->reservation = 0;
}

static int open_image(DL_FILE_IMAGE *o, const char *path, const char *name, int copy)
{
    uint32_t file = 0, size = 0, address, reserve;
    int64_t handle, length;
    int populated, rc = DL_BAD_ELF;
    handle = dl_syscall(0x3d, (uintptr_t)path, 0, 0, 0, 0, 0);
    if (handle < 0) return DL_NOT_FOUND;
    length = dl_syscall(0x42, 0, handle, 2, 0, 0, 0);
    if (length < 52 || length > FILE_LIMIT) goto done;
    size = length; file = map_file(0, size, PROT_READ, handle, 0);
    if (!file) { rc = DL_NO_SPACE; goto done; }
    if (dl_image_read(&o->plan, (const unsigned char *)(uintptr_t)file, size,
                        DL_IMAGE_DSO, &dl_image_abi) || o->plan.base > PTOS_MMAP_BASE ||
        (uint64_t)o->plan.size + o->plan.align - 4096 > PTOS_MMAP_LIMIT - PTOS_MMAP_BASE) goto done;
    reserve = o->plan.size + o->plan.align - 4096;
    o->reservation = map(reserve); o->reservation_size = reserve;
    if (!o->reservation) { rc = DL_NO_SPACE; goto done; }
    address = o->plan.base + ((o->reservation - o->plan.base + o->plan.align - 1) & ~(o->plan.align - 1));
    if ((uint64_t)address + o->plan.size > (uint64_t)o->reservation + reserve) {
        dl_file_close(o); goto done;
    }
    /* After startup, threads can map concurrently. Keep the entire private
     * reservation continuously occupied while admitting a late-loaded image. */
    if (copy)
        populated = dl_image_copy(&o->plan, (const unsigned char *)(uintptr_t)file, size,
                                   (unsigned char *)(uintptr_t)address, o->plan.size,
                                   address - o->plan.base, &o->object) == DL_OK;
    else
        populated = populate(o, file, address, handle);
    if (!populated ||
        !o->object.has_soname || !equal(dl_string(&o->object, o->object.soname), name)) {
        dl_file_close(o); goto done;
    }
    dl_file_writable(o);
    rc = DL_OK;
done:
    unmap(file, size);
    if (dl_syscall(0x3e, handle, 0, 0, 0, 0, 0) < 0 && rc == DL_OK) {
        dl_file_close(o);
        return DL_BAD_ELF;
    }
    return rc;
}

int dl_file_open(DL_FILE_IMAGE *o, const char *path, const char *name)
{
    return open_image(o, path, name, 0);
}

/* Standalone modules use explicit lifetime hooks. ELF-level constructors and dependencies
 * require a process-wide link namespace and are outside this module ABI. */
static int module_features(const DL_OBJECT *o)
{
    const unsigned char *p = o->image + (o->dynamic - o->link_base);
    uint32_t i, tag;
    if (o->needed_count || o->features || (o->flags & ~8U) || (o->flags1 & ~1U))
        return 0;
    for (i = 0; i < o->dynamic_size; i += 8) {
        __builtin_memcpy(&tag, p + i, sizeof(tag));
        if (!tag) break;
        if (tag == 12 || tag == 13 || (tag >= 25 && tag <= 28) || tag == 32 || tag == 33)
            return 0;
    }
    return 1;
}

static int relocate(DL_FILE_IMAGE *f)
{
    const DL_OBJECT *o = &f->object;
    uint32_t used, count = o->relasz / 12 + o->relsz / 8 + o->pltrelsz / 8;
    DL_RELOC_WRITE *scratch;
    int64_t storage;
    int rc;
    if (count > DL_MAX_RELOCATIONS) count = DL_MAX_RELOCATIONS;
    if (!count) count = 1;
    storage = dl_syscall(0x48, count * sizeof(*scratch), 0, 0, 0, 0, 0);
    if (storage <= 0) return 0;
    scratch = (DL_RELOC_WRITE *)(uintptr_t)storage;
    rc = dl_relocate(o, (unsigned char *)o->image, &o, 1, f->writable, f->nwritable,
                     scratch, count, &used, &dl_reloc_backend);
    dl_syscall(0x49, (uintptr_t)scratch, 0, 0, 0, 0, 0);
    return rc == DL_OK && dl_file_seal(f);
}

int dl_file_code(const DL_FILE_IMAGE *f, uintptr_t address)
{
#ifdef __arm__
    address &= ~(uintptr_t)1;           /* Thumb function pointer */
#endif
    return address >= f->object.bias &&
           dl_image_range(&f->plan, address - f->object.bias, 1, DL_PF_X);
}

int dl_file_open_standalone(DL_FILE_IMAGE *o, const char *path, const char *name)
{
    int rc = open_image(o, path, name, 1);
    if (rc != DL_OK) return rc;
    if (module_features(&o->object) && relocate(o)) return DL_OK;
    dl_file_close(o);
    return DL_UNSUPPORTED;
}
