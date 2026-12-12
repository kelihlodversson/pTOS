/* Userspace eager ELF32 RELA and REL relocation planning (#660). */
#ifndef LDSO_RELOCATE_H
#define LDSO_RELOCATE_H

#include "image.h"

#define DL_MAX_RELOCATIONS 4096
#define DL_MAX_WRITE_RANGES 32
#define DL_RELOC_SYMBOL   1
#define DL_RELOC_RELATIVE 2
#define DL_RELOC_PLT      4
#define DL_RELOC_COPY     8

typedef struct {
    uint32_t address, size;           /* link-time virtual addresses */
} DL_WRITE_RANGE;

typedef struct {
    uint32_t offset, width;           /* byte range in the destination image */
    uint64_t value;
    const unsigned char *source;      /* COPY source, or NULL for a scalar */
} DL_RELOC_WRITE;

typedef struct {
    uint32_t width, flags;
} DL_RELOC_KIND;

/* rel selects the encoding of the architecture's tables: 0, DT_RELA with an
 * explicit addend (12 bytes per entry), or 1, DT_REL where the addend is the
 * word already at the place (8 bytes per entry, as on ARM); in both value()
 * gets the addend as an argument. */
typedef struct {
    int (*kind)(uint32_t type, DL_RELOC_KIND *kind);
    int (*value)(uint32_t type, uint32_t bias, uint32_t symbol,
                 int32_t addend, uint32_t place, uint64_t *value);
    uint32_t rel;
} DL_RELOC_BACKEND;

extern const DL_RELOC_BACKEND dl_reloc_backend;

/* Eagerly process DT_RELA and DT_JMPREL without section headers or libc.
 * image must be the mutable backing of object->image. ranges must come from
 * validated private writable segments, never shared text. Caller-owned scratch
 * must be disjoint from every loaded image, scope and metadata. All views,
 * strings, ranges and scope must remain stable for the duration of this call.
 *
 * Validate and plan every write before committing any. Failure leaves images
 * unchanged and sets *written to zero; scratch may be overwritten. Reject
 * overlapping destinations and writes into ELF metadata/relocation tables.
 * A DT_JMPREL subrange of DT_RELA is processed once, eagerly. Capacity and
 * resource-limit failures are explicit. The caller later applies RELRO/cache
 * operations and transfers control; this function does not call constructors.
 * Only the startup executable supplies copy_images, the load plans in scope
 * order. Library relocations must be committed before copying their data.
 */
int dl_relocate(const DL_OBJECT *object, unsigned char *image,
                const DL_OBJECT *const *scope, uint32_t scope_count,
                const DL_WRITE_RANGE *ranges, uint32_t range_count,
                DL_RELOC_WRITE *scratch, uint32_t capacity, uint32_t *written,
                const DL_RELOC_BACKEND *backend,
                const DL_IMAGE *const *copy_images);

#endif
