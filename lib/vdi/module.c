/* Device assignment and native ELF driver lifetime.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "module.h"
#include "file_image.h"
#include "libdir.h"
#include <mint/osbind.h>

#ifdef __FASTCALL__
#define DRIVER_DIR DL_LIBDIR "VDIF\\"
#else
#define DRIVER_DIR DL_LIBDIR "VDI\\"
#endif
#define ASSIGN_LIMIT 4096
#define NAME_BYTES 12

struct vdi_module {
    DL_FILE_IMAGE file;
    const VDI_MODULE *manifest;
};

static void *allocate(unsigned long bytes)
{
    long address = Malloc(bytes);
    return address > 0 ? (void *)address : 0;
}

static int space(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
}

static int module_name(const char *p, const char *end, char *out)
{
    unsigned int n = 0;
    while (p < end && n < 8) {
        char c = lower(*p);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-')) break;
        out[n++] = c;
        p++;
    }
    if (!n || end - p < 3 || *p++ != '.' || lower(*p++) != 's' || lower(*p++) != 'o')
        return 0;
    while (p < end && space(*p)) p++;
    if (p < end && *p != ';' && *p != '#') return 0;
    out[n++] = '.'; out[n++] = 's'; out[n++] = 'o'; out[n] = 0;
    return 1;
}

static int assignment(short device, const char *p, const char *end, char name[NAME_BYTES])
{
    int found = 0;
    while (p < end) {
        unsigned int id = 0;
        const char *line = p;
        while (p < end && *p != '\n') p++;
        while (line < p && space(*line)) line++;
        while (line < p && *line >= '0' && *line <= '9') {
            if (id > 32767) break;
            id = id * 10 + (*line++ - '0');
        }
        if (id == (unsigned short)device && line < p && space(*line)) {
            while (line < p && space(*line)) line++;
            if (found || !module_name(line, p, name)) return 0;
            found = 1;
        }
        if (p < end) p++;
    }
    return found;
}

static int configured_name(char path[], short device, char name[NAME_BYTES])
{
    long fd, n, drive = dl_syscall(0x154, 11, 0x446, 0, 0, 0, 0);
    char *data;
    int found;
    if (drive < 0 || drive >= 26) return 0;
    path[0] = 'A' + drive;
    fd = Fopen(path, 0x20a0); /* read only, deny writers, close on exec/fork */
    if (fd < 0) return 0;
    data = allocate(ASSIGN_LIMIT + 1);
    found = 0;
    if (data) {
        n = Fread(fd, ASSIGN_LIMIT + 1, data);
        if (n > 0 && n <= ASSIGN_LIMIT)
            found = assignment(device, data, data + n, name);
        Mfree(data);
    }
    return Fclose(fd) == 0 && found;
}

/* Modules have explicit per-device hooks. ELF-level constructors and dependencies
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
    int rc;
    if (count > DL_MAX_RELOCATIONS) count = DL_MAX_RELOCATIONS;
    if (!count) count = 1;
    scratch = allocate(count * sizeof(*scratch));
    if (!scratch) return 0;
    rc = dl_relocate(o, (unsigned char *)o->image, &o, 1, f->writable, f->nwritable,
                     scratch, count, &used, &dl_reloc_backend);
    Mfree(scratch);
    return rc == DL_OK && dl_file_seal(f);
}

static int code(const DL_FILE_IMAGE *f, uintptr_t address)
{
#ifdef __arm__
    address &= ~(uintptr_t)1;           /* Thumb function pointer */
#endif
    return address >= f->object.bias &&
           dl_image_range(&f->plan, address - f->object.bias, 1, DL_PF_X);
}

static const VDI_MODULE *find_manifest(DL_FILE_IMAGE *f)
{
    const VDI_MODULE *m;
    DL_SYMBOL symbol;
    uint32_t address;
    if (dl_find_symbol(&f->object, "ptos_vdi_driver", &symbol, &address) != DL_OK ||
        (symbol.info & 15) != 1 || symbol.size < sizeof(*m) ||
        address % __alignof__(VDI_MODULE) || address < f->object.bias ||
        !dl_image_range(&f->plan, address - f->object.bias, sizeof(*m), DL_PF_R))
        return 0;
    m = (const VDI_MODULE *)(uintptr_t)address;
    if (m->call_abi != VDI_CALL_ABI || m->driver.version != VDI_DRIVER_ABI ||
        m->driver.bytes != sizeof(m->driver) ||
        !code(f, (uintptr_t)m->driver.open) || !code(f, (uintptr_t)m->driver.dispatch) ||
        !code(f, (uintptr_t)m->driver.close) ||
        (m->initialize && !code(f, (uintptr_t)m->initialize)) ||
        (m->teardown && !code(f, (uintptr_t)m->teardown))) return 0;
    return m;
}

struct vdi_module *vdi_module_open(short number, const VDI_DRIVER **driver)
{
    char path[sizeof("A:" DRIVER_DIR) + NAME_BYTES] = "A:" DRIVER_DIR "ASSIGN.SYS";
    char name[NAME_BYTES];
    struct vdi_module *m;
    unsigned int i;
    if (!configured_name(path, number, name)) return 0;
    for (i = 0; ; i++) {
        path[sizeof("A:" DRIVER_DIR) - 1 + i] = name[i];
        if (!name[i]) break;
    }
    m = allocate(sizeof(*m));
    if (!m) return 0;
    if (dl_file_open(&m->file, path, name, DL_PRIVATE_COPY) == DL_OK) {
        if (module_features(&m->file.object) && relocate(&m->file)) {
            m->manifest = find_manifest(&m->file);
            if (m->manifest && (!m->manifest->initialize || !m->manifest->initialize(number))) {
                *driver = &m->manifest->driver;
                return m;
            }
        }
        dl_file_close(&m->file);
    }
    Mfree(m);
    return 0;
}

void vdi_module_close(struct vdi_module *m, short number)
{
    if (m->manifest->teardown) m->manifest->teardown(number);
    dl_file_close(&m->file);
    Mfree(m);
}
