/* Process-local eager ELF module loading. SPDX-License-Identifier: GPL-2.0-or-later */
#include "namespace.h"
#include "libdir.h"
#pragma GCC visibility push(default)
#include "../../include/dlfcn.h"
#pragma GCC visibility pop

#define PATH_BYTES 128

/* Each open handle retains its breadth-first dependency closure. Startup
 * images are process-owned. Late images live until the last closure drops
 * them, including dependencies shared between independently opened roots. */
typedef struct library {
    struct library *next;
    DL_FILE_IMAGE file;
    unsigned references;
    int sealed;
    char path[PATH_BYTES];
} LIBRARY;

typedef struct handle {
    struct handle *next;
    unsigned references, count;
    DL_FILE_IMAGE *scope[];
} HANDLE;

static LIBRARY *libraries;
static HANDLE *handles;
static unsigned char busy;

static void lock(void)
{
    while (__atomic_test_and_set(&busy, __ATOMIC_ACQUIRE))
        dl_syscall(0xff, 0, 0, 0, 0, 0, 0); /* Syield */
}
static void unlock(void) { __atomic_clear(&busy, __ATOMIC_RELEASE); }

static void *allocate(unsigned bytes)
{
    int64_t p = dl_syscall(0x48, bytes, 0, 0, 0, 0, 0);
    return p > 0 ? (void *)(uintptr_t)p : 0;
}
static void discard(void *p) { dl_syscall(0x49, (uintptr_t)p, 0, 0, 0, 0, 0); }

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static char upper(char c)
{
    if (c >= 'a' && c <= 'z') return c - 'a' + 'A';
    return c == '/' ? '\\' : c;
}

/* The only search directory is the architecture's system library directory.
 * Explicit paths may select a driver subdirectory there. Fold case and both
 * GEMDOS separators so a bare library and its full path share one mapping. */
static const char *library_path(const char *name, char path[PATH_BYTES], int *system)
{
    const char prefix[] = "A:" DL_LIBDIR;
    const char *leaf = name;
    unsigned i, start = sizeof(prefix) - 1, n = start, component = 0, extension = 0;
    int absolute = name[0] && name[1] == ':';
    for (i = 0; i < start; i++) path[i] = prefix[i];
    path[0] += dl_root_drive();
    if (absolute) {
        for (i = 0; i < start; i++)
            if (!*name || upper(*name++) != path[i]) return 0;
        leaf = name;
    }
    *system = 1;
    while (*name) {
        char c = upper(*name++);
        if (n + 1 >= PATH_BYTES) return 0;
        if (c == '\\') {
            if (!absolute || !component || extension) return 0;
            component = 0;
            *system = 0;
            leaf = name;
        } else if (c == '.') {
            if (!component || extension) return 0;
            extension = 1;
        } else {
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
                return 0;
            if (extension) {
                if (++extension > 4) return 0;
            } else if (++component > 8) return 0;
        }
        path[n++] = c;
    }
    path[n] = 0;
    return extension > 1 ? leaf : 0;
}

static LIBRARY *late_image(const DL_FILE_IMAGE *f)
{
    LIBRARY *l;
    for (l = libraries; l; l = l->next) if (&l->file == f) return l;
    return 0;
}
static void drop(DL_FILE_IMAGE *f)
{
    LIBRARY **slot;
    for (slot = &libraries; *slot; slot = &(*slot)->next) {
        LIBRARY *l = *slot;
        if (&l->file != f) continue;
        if (!--l->references) {
            *slot = l->next;
            dl_file_close(f);
            discard(l);
        }
        return;
    }
}
static void release(void *context, const DL_MAPPING *m)
{
    (void)context;
    drop(m->cookie);
}
static DL_FILE_IMAGE *resident(const char *name)
{
    const DL_GRAPH *g = dl_startup_scope();
    unsigned i;
    if (equal(name, "ld.so")) return dl_interpreter();
    for (i = 1; i < g->count; i++)
        if (equal(name, g->nodes[i].name)) return g->nodes[i].mapping.cookie;
    return 0;
}

/* Late drivers use explicit activation/teardown. Refuse ELF lifecycle
 * hooks until they can run reentrantly and unwind in the correct order. */
static int has_hooks(const DL_OBJECT *o)
{
    const unsigned char *p = o->image + (o->dynamic - o->link_base);
    uint32_t i, tag;
    for (i = 0; i < o->dynamic_size; i += 8) {
        __builtin_memcpy(&tag, p + i, sizeof(tag));
        if (!tag) break;
        if (tag == 12 || tag == 13 || (tag >= 25 && tag <= 28) || tag == 32 || tag == 33)
            return 1;
    }
    return 0;
}
static int acquire(void *context, const char *name, DL_MAPPING *m)
{
    const char *leaf;
    char path[PATH_BYTES];
    int system, rc;
    LIBRARY *l;
    DL_FILE_IMAGE *f;
    unsigned i;
    (void)context;
    leaf = library_path(name, path, &system);
    if (!leaf) return DL_UNSUPPORTED;
    f = system ? resident(leaf) : 0;
    if (!f) {
        for (l = libraries; l && !equal(l->path, path); l = l->next) ;
        if (!l) {
            l = allocate(sizeof(*l));
            if (!l) return DL_NO_SPACE;
            rc = dl_file_open_late(&l->file, path, leaf);
            if (rc) { discard(l); return rc; }
            if (has_hooks(&l->file.object)) {
                dl_file_close(&l->file); discard(l); return DL_UNSUPPORTED;
            }
            for (i = 0; (l->path[i] = path[i]) != 0; i++) ;
            l->references = 0;
            l->sealed = 0;
            l->next = libraries;
            libraries = l;
        }
        if (!equal(leaf, dl_string(&l->file.object, l->file.object.soname))) return DL_UNSUPPORTED;
        if (l->references == UINT32_MAX) return DL_OVERFLOW;
        l->references++;
        f = &l->file;
    }
    m->object = f->object;
    m->cookie = f;
    m->identity = (uintptr_t)f;
    return DL_OK;
}
static const DL_GRAPH_OPS ops = { acquire, release };

/* A reused library must not acquire relocations into an unrelated local
 * root that could close independently. Its local relocation scope consists
 * of its own DT_NEEDED closure, following the permanent process scope. */
static int bind_image(const DL_GRAPH *g, unsigned node, DL_FILE_IMAGE *f)
{
    const DL_GRAPH *startup = dl_startup_scope();
    const DL_OBJECT *scope[DL_MAX_OBJECTS];
    unsigned short queue[DL_MAX_OBJECTS];
    unsigned char seen[DL_MAX_OBJECTS] = {0};
    unsigned i, j, count = startup->count, pending = 1, edge;
    for (i = 0; i < count; i++) scope[i] = startup->scope[i];
    queue[0] = node;
    seen[node] = 1;
    for (i = 0; i < pending; i++) {
        const DL_GRAPH_NODE *n = &g->nodes[queue[i]];
        for (j = 0; j < startup->count; j++)
            if (startup->nodes[j].mapping.cookie == n->mapping.cookie) break;
        if (j == startup->count) {
            if (count == DL_MAX_OBJECTS) return 0;
            scope[count++] = &n->mapping.object;
        }
        for (j = 0; j < n->mapping.object.needed_count; j++) {
            edge = n->edges[j];
            if (!seen[edge]) { queue[pending++] = edge; seen[edge] = 1; }
        }
    }
    return dl_bind_file(f, scope, count) && dl_file_seal(f);
}

static HANDLE *open_handle(const char *name)
{
    const DL_GRAPH *startup = dl_startup_scope();
    const DL_GRAPH *scope = startup;
    DL_GRAPH *g = 0;
    DL_MAPPING root;
    HANDLE *h;
    unsigned i;
    if (!startup->count) return 0;
    if (name) {
        if (acquire(0, name, &root)) return 0;
    } else {
        root = startup->nodes[0].mapping;
    }
    for (h = handles; h; h = h->next) {
        if (h->scope[0] != root.cookie) continue;
        drop(root.cookie);
        if (h->references == UINT32_MAX) return 0;
        h->references++;
        return h;
    }
    if (name) {
        g = allocate(sizeof(*g));
        if (!g || dl_graph_open(g, &root, &ops, 0)) goto fail;
        for (i = 0; i < g->count; i++) {
            LIBRARY *l = late_image(g->nodes[i].mapping.cookie);
            if (l && !l->sealed) {
                if (!bind_image(g, i, &l->file)) goto fail;
                l->sealed = 1;
            }
        }
        scope = g;
    }
    h = allocate(sizeof(*h) + scope->count * sizeof(*h->scope));
    if (!h) goto fail;
    h->references = 1; h->count = scope->count;
    for (i = 0; i < h->count; i++) h->scope[i] = scope->nodes[i].mapping.cookie;
    h->next = handles; handles = h;
    if (g) discard(g); /* transfer its retained nodes to h */
    return h;
fail:
    if (g) { dl_graph_close(g, &ops, 0); discard(g); }
    drop(root.cookie);
    return 0;
}

void *PTOS_DL_CALL dlopen(const char *name, int mode)
{
    HANDLE *h;
    if (mode != RTLD_NOW) return 0;
    lock(); h = open_handle(name); unlock();
    return h;
}
static HANDLE *lookup(void *handle)
{
    HANDLE *h;
    for (h = handles; h && h != handle; h = h->next) ;
    return h;
}
void *PTOS_DL_CALL dlsym(void *handle, const char *name)
{
    HANDLE *h;
    DL_SYMBOL symbol;
    unsigned i;
    uint32_t addr = 0;
    if (!name || !*name) return 0;
    lock();
    h = lookup(handle);
    if (h) for (i = 0; i < h->count; i++)
        if (dl_find_symbol(&h->scope[i]->object, name, &symbol, &addr) != DL_NOT_FOUND)
            break;
    unlock();
    return (void *)(uintptr_t)addr;
}
int PTOS_DL_CALL ptos_dlvalidate(void *handle, const char *name, const void *address,
                                 unsigned long bytes, int type)
{
    HANDLE *h;
    DL_SYMBOL s;
    uint32_t value, at = (uintptr_t)address;
    int valid = 0;
    lock(); h = lookup(handle);
    if (h && address && bytes) {
        const DL_FILE_IMAGE *f = h->scope[0];
        if (!name || (dl_find_symbol(&f->object, name, &s, &value) == DL_OK && value == at &&
                      (s.info & 15) == type && (type != PTOS_DL_OBJECT || s.size >= bytes))) {
            if (type == PTOS_DL_FUNCTION && bytes == 1) valid = dl_file_code(f, at);
            if (type == PTOS_DL_OBJECT && at >= f->object.bias)
                valid = dl_image_range(&f->plan, at - f->object.bias, bytes, DL_PF_R);
        }
    }
    unlock();
    return valid;
}
int PTOS_DL_CALL dlclose(void *handle)
{
    HANDLE **slot, *h;
    unsigned i;
    int rc = -1;
    lock();
    for (slot = &handles; (h = *slot) != 0; slot = &h->next) {
        if (h != handle) continue;
        if (!--h->references) {
            *slot = h->next;
            for (i = h->count; i; i--) drop(h->scope[i-1]);
            discard(h);
        }
        rc = 0;
        break;
    }
    unlock();
    return rc;
}
