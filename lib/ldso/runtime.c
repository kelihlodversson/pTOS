/*
 * runtime.c - initial freestanding userspace ELF interpreter (#660)
 * Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "runtime.h"
#include "namespace.h"
#include "libdir.h"           /* DL_LIBDIR: the directory of the architecture (lib/ldso/arch/) */

#define MAX_HOOKS 4096U

typedef struct {
    uint32_t init, fini, init_array, init_size, fini_array, fini_size, pre_array, pre_size;
} HOOKS;
typedef struct {
    DL_FILE_IMAGE file;
    uint64_t identity;
    char canonical[13];
    HOOKS hooks;
} OBJECT;

static OBJECT objects[DL_MAX_OBJECTS], self;
static DL_GRAPH graph;
static uint32_t used_objects, argc, rootdrive, initialized, finalized;
static const uint32_t *argv, *envp;
static const char *error_name;
static char error_buffer[64];
extern const uint64_t dl_self_pointer64;

const DL_GRAPH *dl_startup_scope(void) { return &graph; }
DL_FILE_IMAGE *dl_interpreter(void) { return &self.file; }
int dl_root_drive(void) { return rootdrive; }

/* LD.SO itself can be in the scope. Keep the relocation plan outside all
 * ELF images, including the interpreter's own data and BSS. */
static int bind_file(DL_FILE_IMAGE *f, const DL_OBJECT *const *scope, unsigned count,
                     const DL_IMAGE *const *copy_images)
{
    const DL_OBJECT *o = &f->object;
    uint32_t planned, capacity = o->relasz / 12 + o->relsz / 8 + o->pltrelsz / 8;
    DL_RELOC_WRITE *scratch = 0;
    int rc;
    if (capacity > DL_MAX_RELOCATIONS) capacity = DL_MAX_RELOCATIONS;
    if (capacity) {
        int64_t storage = dl_syscall(0x48, capacity * sizeof(*scratch), 0, 0, 0, 0, 0);
        if (storage <= 0) return 0;
        scratch = (DL_RELOC_WRITE *)(uintptr_t)storage;
    }
    rc = dl_relocate(o, (unsigned char *)o->image, scope, count, f->writable, f->nwritable,
                     scratch, capacity, &planned, &dl_reloc_backend, copy_images);
    if (scratch) dl_syscall(0x49, (uintptr_t)scratch, 0, 0, 0, 0, 0);
    return rc == DL_OK;
}

int dl_bind_file(DL_FILE_IMAGE *f, const DL_OBJECT *const *scope, unsigned count)
{
    return bind_file(f, scope, count, 0);
}

static uint32_t word(const unsigned char *p)
{
    uint32_t value, i;
    for (i = 0; i < 4; i++) ((unsigned char *)&value)[i] = p[i];
    return value;
}
static uint32_t half(const unsigned char *p)
{
    uint16_t value;
    unsigned char *to = (unsigned char *)&value;
    to[0] = p[0]; to[1] = p[1];
    return value;
}
static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void message(const char *text)
{
    dl_syscall(9, (uintptr_t)text, 0, 0, 0, 0, 0);
}
static uint32_t fail(void)
{
    message("\r\nLD.SO: cannot load ");
    message(error_name ? error_name : "ELF image");
    message("\r\n");
    return 0;
}
/* Kernel startup headers are immutable and already admitted. Reconstruct
 * views from PT_LOAD and the validated load bias, without reopening files
 * or requiring the optional PT_PHDR program header. */
static int loaded(OBJECT *o, const unsigned char *ph, uint32_t count, uint32_t bias)
{
    uint32_t i, low = UINT32_MAX, high = 0;
    o->file.plan.align = 4096;
    if (!count || count > DL_MAX_PHDRS) return 0;
    for (i = 0; i < count; i++, ph += 32) {
        uint32_t type = word(ph), va = word(ph + 8), fs = word(ph + 16), ms = word(ph + 20);
        if (type == 2) { o->file.plan.dynamic = va; o->file.plan.dynamic_size = fs; }
        if (type == 0x6474e552UL) {
            if ((uint64_t)va + ms > UINT32_MAX) return 0;
            o->file.plan.relro = va & ~4095U;
            o->file.plan.relro_size = ((va + ms) & ~4095U) - o->file.plan.relro;
        }
        if (type == 1 && ms) {
            DL_LOAD *l;
            if (o->file.plan.nload == DL_MAX_LOADS || fs > ms ||
                (uint64_t)va + ms + bias >= UINT32_MAX) return 0;
            l = &o->file.plan.loads[o->file.plan.nload++];
            l->offset = word(ph + 4); l->address = va; l->filesz = fs;
            l->memsz = ms; l->flags = word(ph + 24); l->align = word(ph + 28);
            if (va < low) low = va;
            if (va + ms > high) high = va + ms;
        }
    }
    if (!o->file.plan.nload || !o->file.plan.dynamic_size || high > UINT32_MAX - 4095) return 0;
    o->file.plan.base = low & ~4095U;
    o->file.plan.size = ((high + 4095) & ~4095U) - o->file.plan.base;
    dl_file_writable(&o->file);
    return dl_image_view(&o->file.plan, (const unsigned char *)(uintptr_t)(o->file.plan.base + bias),
                          bias, &o->file.object) == DL_OK;
}

/* Strict 8.3 names match the uppercase files in the boot library directory.
 * ELF dependency names still require an exact SONAME. Each process uses
 * its first retained mapping and never reopens that name during discovery.
 * Hash collisions between different canonical names are rejected below. */
static uint64_t canonical(const char *name, char *out)
{
    uint32_t i, base = 0, extension = 0, dot = 0;
    uint64_t key = 14695981039346656037ULL;
    for (i = 0; name[i]; i++) {
        unsigned char c = name[i];
        if (i >= 12) return 0;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c == '.') { if (dot || !base) return 0; dot = 1; }
        else {
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
            if (dot) { if (++extension > 3) return 0; }
            else if (++base > 8) return 0;
        }
        out[i] = c;
        key = (key ^ c) * 1099511628211ULL;
    }
    out[i] = 0;
    return dot && extension && key > 1 ? key : 0;
}

static int acquire(void *context, const char *name, DL_MAPPING *mapping)
{
    OBJECT *o;
    char path[40], canon[13] = { 0 };
    uint64_t identity = canonical(name, canon);
    uint32_t i, j;
    int rc;
    (void)context;
    for (i = 0; i < sizeof(error_buffer) - 1 && name[i]; i++) error_buffer[i] = name[i];
    error_buffer[i] = 0;
    error_name = error_buffer;
    if (equal(name, "ld.so")) {
        mapping->object = self.file.object;
        mapping->identity = 0; /* reserved for the interpreter mapped by the kernel */
        mapping->cookie = &self;
        return DL_OK;
    }
    if (!identity || used_objects == DL_MAX_OBJECTS) return DL_UNSUPPORTED;
    for (i = 1; i < used_objects; i++)
        if (objects[i].identity == identity && !equal(objects[i].canonical, canon))
            return DL_BAD_ELF;
    path[0] = 'A' + rootdrive; path[1] = ':';
    for (i = 0; DL_LIBDIR[i]; i++) path[i + 2] = DL_LIBDIR[i];
    for (j = 0; ; j++) { path[i + 2 + j] = canon[j]; if (!canon[j]) break; }
    o = &objects[used_objects];
    rc = dl_file_open(&o->file, path, name);
    if (rc) return rc;
    o->identity = identity;
    for (i = 0; i < sizeof(canon); i++) o->canonical[i] = canon[i];
    mapping->object = o->file.object; mapping->identity = identity; mapping->cookie = o;
    used_objects++;
    return DL_OK;
}
static void release(void *context, const DL_MAPPING *mapping)
{
    OBJECT *o = mapping->cookie;
    (void)context;
    if (o != &self) dl_file_close(&o->file);
}
static const DL_GRAPH_OPS operations = { acquire, release };

static int executable(uint32_t address)
{
    uint32_t i;
    for (i = 0; i < used_objects; i++) {
        OBJECT *o = &objects[i];
        if (address >= o->file.object.bias &&
            dl_image_range(&o->file.plan, address - o->file.object.bias, 1, DL_PF_X)) return 1;
    }
    return 0;
}
static int hooks(OBJECT *o, int root)
{
    uint32_t i, seen = 0, tag, value, *slot = 0, bit;
    HOOKS *h = &o->hooks;
    const unsigned char *dynamic = o->file.object.image + o->file.object.dynamic - o->file.object.link_base;
    for (i = 0; i < o->file.object.dynamic_size; i += 8) {
        tag = word(dynamic + i); value = word(dynamic + i + 4); bit = 0;
        if (!tag) break;
        switch (tag) {
        case 12: slot = &h->init; bit = 1; break;
        case 13: slot = &h->fini; bit = 2; break;
        case 25: slot = &h->init_array; bit = 4; break;
        case 27: slot = &h->init_size; bit = 8; break;
        case 26: slot = &h->fini_array; bit = 16; break;
        case 28: slot = &h->fini_size; bit = 32; break;
        case 32: slot = &h->pre_array; bit = 64; break;
        case 33: slot = &h->pre_size; bit = 128; break;
        }
        if (seen & bit) return 0;
        seen |= bit;
        if (bit) *slot = value;
    }
    if (((seen & 12) && (seen & 12) != 12) || ((seen & 48) && (seen & 48) != 48) ||
        ((seen & 192) && ((seen & 192) != 192 || !root))) return 0;
    if ((h->init && (uint64_t)h->init + o->file.object.bias > UINT32_MAX) ||
        (h->fini && (uint64_t)h->fini + o->file.object.bias > UINT32_MAX)) return 0;
    if ((h->init && !executable(h->init + o->file.object.bias)) ||
        (h->fini && !executable(h->fini + o->file.object.bias))) return 0;
    for (i = 0; i < 3; i++) {
        uint32_t at = i == 0 ? h->init_array : i == 1 ? h->fini_array : h->pre_array;
        uint32_t size = i == 0 ? h->init_size : i == 1 ? h->fini_size : h->pre_size;
        uint32_t j;
        if (size % 4 || size / 4 > MAX_HOOKS ||
            (size && !dl_image_file_range(&o->file.plan, at, size, DL_PF_R))) return 0;
        for (j = 0; j < size; j += 4)
            if (!executable(word(o->file.object.image + at - o->file.object.link_base + j))) return 0;
    }
    return 1;
}
static void init_call(uint32_t address)
{
    ((void (*)(uint32_t, const uint32_t *, const uint32_t *))(uintptr_t)address)(argc, argv, envp);
}
static void init_array(OBJECT *o, uint32_t at, uint32_t size)
{
    uint32_t i;
    for (i = 0; i < size; i += 4) init_call(word(o->file.object.image + at - o->file.object.link_base + i));
}
void dl_runtime_fini(void)
{
    uint32_t i, j;
    if (finalized) return;
    finalized = 1;
    for (i = initialized; i; i--) {
        OBJECT *o = graph.nodes[graph.order[i - 1]].mapping.cookie;
        for (j = o->hooks.fini_size; j; j -= 4)
            ((void (*)(void))(uintptr_t)word(o->file.object.image + o->hooks.fini_array - o->file.object.link_base + j - 4))();
        if (o->hooks.fini) ((void (*)(void))(uintptr_t)(o->file.object.bias + o->hooks.fini))();
    }
}
/* Executable TLS must exist before a preinit or library constructor runs.
 * With no TLS segment, an older libc remains usable. */
static int start_tls(const uint32_t *phdr, uint32_t count, uint32_t bias)
{
    uint32_t i, address;
    DL_SYMBOL symbol;

    for (i = 0; i < count; i++)
        if (phdr[i * 8] == 7)
            break;
    if (i == count)
        return 1;
    for (i = 0; i < graph.count; i++) {
        if (dl_find_symbol(graph.scope[i], "__ptos_tls_start", &symbol, &address) == DL_OK &&
            (symbol.info & 15) == 2 && executable(address))
            return ((int (*)(const uint32_t *, uint32_t, uint32_t))(uintptr_t)address)(phdr, count, bias) == 0;
    }
    return 0;
}

uint32_t dl_runtime(const uint32_t *stack)
{
    const uint32_t *aux, *v;
    uint32_t i, phdr = 0, phnum = 0, entry = 0, base = 0, bias = UINT32_MAX;
    uint32_t bootdrive = UINT32_MAX;
    const unsigned char *header;
    const DL_IMAGE *copy_images[DL_MAX_OBJECTS];
    DL_MAPPING root;
    DL_LAUNCH *launch = 0;
    const DL_LAUNCH_VECTORS *launch_vectors = 0;
    const char *execfn = 0;
    if (dl_self_pointer64 != (uint64_t)(uintptr_t)dl_runtime_fini) return fail();
    argc = stack[0]; argv = stack + 1;
    if (argc > 16384 || argv[argc]) return fail();
    envp = argv + argc + 1;
    for (v = envp, i = 0; i < 16384 && *v; i++, v++) ;
    if (i == 16384) return fail();
    aux = v + 1; rootdrive = UINT32_MAX;
    for (i = 0; i < 32 && aux[0]; i++, aux += 2) {
        switch (aux[0]) {
        case 3: phdr = aux[1]; break;
        case 4: if (aux[1] != 32) return fail(); break;
        case 5: phnum = aux[1]; break;
        case 6: if (aux[1] != 4096) return fail(); break;
        case 7: base = aux[1]; break;
        case 9: entry = aux[1]; break;
        case 31: execfn = (const char *)(uintptr_t)aux[1]; break;
        case DL_AT_PTOS_LAUNCH: launch = (DL_LAUNCH *)(uintptr_t)aux[1]; break;
        case DL_AT_PTOS_LAUNCH_VECTORS: launch_vectors = (const DL_LAUNCH_VECTORS *)(uintptr_t)aux[1]; break;
        case DL_AT_PTOS_BOOTDRIVE: bootdrive = aux[1]; break;
        case DL_AT_PTOS_ROOTDRIVE: rootdrive = aux[1]; break;
        case DL_AT_PTOS_LOADBIAS: bias = aux[1]; break;
        }
    }
    if (rootdrive == UINT32_MAX) rootdrive = bootdrive;
    if (i == 32 || !phdr || !phnum || phnum > DL_MAX_PHDRS || !base || !entry || rootdrive >= 26) return fail();
    if (bias == UINT32_MAX || !loaded(&objects[0], (const unsigned char *)(uintptr_t)phdr, phnum, bias)) return fail();
    header = (const unsigned char *)(uintptr_t)base;
    if (!loaded(&self, header + word(header + 28), half(header + 44), base)) return fail();
    /* A relocated backend function table is used below; bootstrap must have
     * completed before these pointers can be called. */
    root.object = objects[0].file.object; root.identity = 1; root.cookie = &objects[0];
    used_objects = 1;
    if (dl_graph_open(&graph, &root, &operations, 0)) return fail();
    /* Relocate library data before copying its initial value into the
     * executable. Symbol resolution still uses the executable-first scope. */
    copy_images[0] = &objects[0].file.plan;
    for (i = 1; i < graph.count; i++) {
        OBJECT *o = graph.nodes[i].mapping.cookie;
        copy_images[i] = &o->file.plan;
        if (o == &self) continue;
        error_name = dl_string(&o->file.object, o->file.object.soname);
        if (!dl_bind_file(&o->file, graph.scope, graph.count)) goto error;
    }
    error_name = "main executable";
    if (!bind_file(&objects[0].file, graph.scope, graph.count, copy_images)) goto error;
    for (i = 0; i < graph.count; i++) {
        OBJECT *o = graph.nodes[i].mapping.cookie;
        if (o == &self) continue;
        error_name = i ? dl_string(&o->file.object, o->file.object.soname) : "main executable";
        if (!hooks(o, i == 0) || !dl_file_seal(&o->file)) goto error;
    }
    if (!dl_file_seal(&self.file) || !executable(entry)) goto error;
    error_name = "main executable TLS";
    if (!start_tls((const uint32_t *)(uintptr_t)phdr, phnum, bias)) goto error;
    dl_capture_launch(launch,launch_vectors,execfn);
    init_array(&objects[0], objects[0].hooks.pre_array, objects[0].hooks.pre_size);
    for (i = 0; i < graph.order_count; i++) {
        OBJECT *o = graph.nodes[graph.order[i]].mapping.cookie;
        if (o->hooks.init) init_call(o->file.object.bias + o->hooks.init);
        init_array(o, o->hooks.init_array, o->hooks.init_size);
        initialized++;
    }
    return entry;
error:
    /* Print before releasing mappings that own the diagnostic name. */
    fail(); dl_graph_close(&graph, &operations, 0);
    return 0;
}
