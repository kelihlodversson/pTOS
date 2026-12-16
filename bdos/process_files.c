/* One PROCESS-local descriptor namespace over the canonical SFT owner.
 * Serialized cooperative publication; never a lock across backend callbacks. */
#include "emutos.h"
#include "process_files.h"
#include "unix_socket_abi.h"
#include "fpoll_kernel.h"
#include "kproc.h"
#include "kheap.h"
#include "kowner.h"
#include "gemerror.h"
#include "console.h"
#include "string.h"
#include "biosext.h"
#include "bdosstub.h"
#include "ksched.h"

#define FILE_EMPTY 0
#define FILE_LIVE 1
#define FILE_OPENING 2
typedef struct snapshot_binding {
    PROCESS_FD descriptor;
    PROCESS_FILE_BINDING binding;
    FS_FILE_REFERENCE reference;
    struct snapshot_binding *next_directory;
    UQUAD pending_close;
} SNAPSHOT_BINDING;

#define SNAPSHOT_BLOCK_SIZE 48
typedef struct snapshot_block {
    struct snapshot_block *next;
    unsigned count;
    SNAPSHOT_BINDING entries[SNAPSHOT_BLOCK_SIZE];
} SNAPSHOT_BLOCK;

struct kproc_file_snapshot {
    KPROC *source,*target;
    PROCESS_FILES *table;
    UQUAD number,ticket,epoch,execution,target_epoch,target_before;
    UWORD policy;
    BOOL prepared,sealed,committed,preparing,cancelled;
    PROCESS_FILES staged;
    SNAPSHOT_BLOCK *bindings;
};
static UQUAD file_id;
static BOOL next_id(UQUAD *out)
{
    if (file_id==~(UQUAD)0) return FALSE;
    *out=++file_id;return TRUE;
}
static UQUAD execution_id(void)
{
    return ksched_context_id();
}
/* Each page covers 32 numbers. The sorted index contains only allocated
 * pages, and its entries can move without moving an admitted binding. */
#define FD_PAGE_SHIFT 5
#define FD_PAGE_SIZE (1U << FD_PAGE_SHIFT)
#define FD_PAGE_MASK (FD_PAGE_SIZE - 1U)

typedef struct process_file_page {
    ULONG number, used, pins;
    PROCESS_FILE_BINDING binding[FD_PAGE_SIZE];
} PROCESS_FILE_PAGE;

static ULONG page_index(const PROCESS_FILES *table, ULONG number)
{
    ULONG lo = 0, hi = table->page_count;

    while (lo < hi) {
        ULONG middle = lo + (hi - lo) / 2;

        if (table->pages[middle]->number < number)
            lo = middle + 1;
        else
            hi = middle;
    }
    return lo;
}

static PROCESS_FILE_PAGE *file_page(const PROCESS_FILES *table, PROCESS_FD fd)
{
    ULONG number = (ULONG)fd >> FD_PAGE_SHIFT;
    ULONG i = page_index(table, number);

    return i < table->page_count && table->pages[i]->number == number ? table->pages[i] : NULL;
}

static PROCESS_FILE_PAGE *allocate_page(PROCESS_FILES *table, PROCESS_FD fd)
{
    ULONG number = (ULONG)fd >> FD_PAGE_SHIFT;
    ULONG i = page_index(table, number);
    PROCESS_FILE_PAGE *page = kalloc(sizeof(*page));

    if (!page)
        return NULL;
    memset(page, 0, sizeof(*page));
    if (table->page_count == table->page_capacity) {
        ULONG capacity = table->page_capacity ? table->page_capacity * 2 : 4;
        PROCESS_FILE_PAGE **pages;

        if (capacity > UINT32_MAX / sizeof(*pages) || !(pages = kalloc(capacity * sizeof(*pages)))) {
            kfree(page);
            return NULL;
        }
        if (i)
            memcpy(pages, table->pages, i * sizeof(*pages));
        if (i < table->page_count)
            memcpy(pages + i + 1, table->pages + i, (table->page_count - i) * sizeof(*pages));
        kfree(table->pages);
        table->pages = pages;
        table->page_capacity = capacity;
    } else {
        memmove(table->pages + i + 1, table->pages + i, (table->page_count - i) * sizeof(*table->pages));
    }
    page->number = number;
    table->pages[i] = page;
    table->page_count++;
    return page;
}

static void prune_page(PROCESS_FILES *table, PROCESS_FILE_PAGE *page)
{
    ULONG i;

    if (!page || page->used || page->pins)
        return;
    i = page_index(table, page->number);
    table->page_count--;
    memmove(table->pages + i, table->pages + i + 1, (table->page_count - i) * sizeof(*table->pages));
    kfree(page);
    if (!table->page_count) {
        kfree(table->pages);
        table->pages = NULL;
        table->page_capacity = 0;
    }
}

static void discard_pages(PROCESS_FILES *table)
{
    ULONG i;

    for (i = 0; i < table->page_count; i++) {
        if (table->pages[i]->pins)
            panic("descriptor table discarded with an admitted page");
        kfree(table->pages[i]);
    }
    kfree(table->pages);
    table->pages = NULL;
    table->page_count = table->page_capacity = 0;
    table->first_free = NUMSTD;
}

static PROCESS_FILE_BINDING *find_binding(const PROCESS_FILES *table, PROCESS_FD fd)
{
    PROCESS_FILE_PAGE *page;

    if (fd == PROCESS_CONSOLE_FD)
        return (PROCESS_FILE_BINDING *)&table->console_binding;
    if (fd < 0)
        return NULL;
    if (fd < NUMSTD)
        return (PROCESS_FILE_BINDING *)&table->standard_binding[fd];
    page = file_page(table, fd);
    return page ? &page->binding[(ULONG)fd & FD_PAGE_MASK] : NULL;
}

/* A close or a replacement can yield while its descriptor is free. Keep
 * the empty generation until the callback returns, even on an empty page. */
static PROCESS_FILE_BINDING *pin_binding(PROCESS_FILES *table, PROCESS_FD fd, BOOL create)
{
    PROCESS_FILE_PAGE *page;

    if (fd < NUMSTD)
        return find_binding(table, fd);
    page = file_page(table, fd);
    if (!page && create)
        page = allocate_page(table, fd);
    if (!page)
        return NULL;
    if (page->pins == UINT32_MAX)
        panic("descriptor page pin count exhausted");
    page->pins++;
    return &page->binding[(ULONG)fd & FD_PAGE_MASK];
}

static void unpin_binding(PROCESS_FILES *table, PROCESS_FD fd)
{
    PROCESS_FILE_PAGE *page;

    if (fd < NUMSTD)
        return;
    page = file_page(table, fd);
    if (!page || !page->pins)
        panic("descriptor page pin lost");
    page->pins--;
    prune_page(table, page);
}

static void set_binding_state(PROCESS_FILES *table, PROCESS_FD fd, PROCESS_FILE_BINDING *binding, UBYTE state)
{
    binding->state = state;
    if (fd >= NUMSTD) {
        PROCESS_FILE_PAGE *page = file_page(table, fd);
        ULONG bit = 1UL << ((ULONG)fd & FD_PAGE_MASK);

        if (state == FILE_EMPTY) {
            page->used &= ~bit;
            if (fd < table->first_free)
                table->first_free = fd;
        } else {
            page->used |= bit;
        }
    }
}

static unsigned first_set(ULONG bits)
{
    unsigned offset = 0;

    while (!(bits & 1U)) {
        bits >>= 1;
        offset++;
    }
    return offset;
}

BOOL process_files_next(const PROCESS_FILES *table, PROCESS_FD *previous,
                        const PROCESS_FILE_BINDING **out)
{
    ULONG fd, number, i;

    if (*previous == INT32_MAX)
        return FALSE;
    if (*previous == PROCESS_FILES_BEFORE_FIRST && table->console_binding.state != FILE_EMPTY) {
        *previous = PROCESS_CONSOLE_FD;
        *out = &table->console_binding;
        return TRUE;
    }
    fd = *previous < 0 ? 0 : (ULONG)(*previous + 1);
    for (; fd < NUMSTD; fd++) {
        const PROCESS_FILE_BINDING *binding = &table->standard_binding[fd];

        if (binding->state != FILE_EMPTY) {
            *out = binding;
            *previous = (PROCESS_FD)fd;
            return TRUE;
        }
    }
    number = fd >> FD_PAGE_SHIFT;
    for (i = page_index(table, number); i < table->page_count; i++) {
        const PROCESS_FILE_PAGE *page = table->pages[i];
        ULONG bits = page->used;

        if (page->number == number)
            bits &= ~(ULONG)0 << (fd & FD_PAGE_MASK);
        if (bits) {
            unsigned offset = first_set(bits);

            *out = &page->binding[offset];
            *previous = (PROCESS_FD)((page->number << FD_PAGE_SHIFT) + offset);
            return TRUE;
        }
    }
    return FALSE;
}

/* Allocation searches only allocated pages up to the first gap. The hint
 * is a lower bound for the first free nonstandard descriptor. */
static PROCESS_FD lowest_free(PROCESS_FILES *table, PROCESS_FD minimum, PROCESS_FD max_fd)
{
    ULONG start, number, i;
    unsigned offset;

    if (max_fd < minimum)
        return ENHNDL;
    start = (ULONG)(minimum > table->first_free ? minimum : table->first_free);
    number = start >> FD_PAGE_SHIFT;
    i = page_index(table, number);
    offset = start & FD_PAGE_MASK;
    while (start <= (ULONG)max_fd) {
        ULONG available;

        if (i == table->page_count || table->pages[i]->number != number)
            break;
        available = ~table->pages[i]->used & (~(ULONG)0 << offset);
        if (available) {
            start = (number << FD_PAGE_SHIFT) + first_set(available);
            break;
        }
        start = ++number << FD_PAGE_SHIFT;
        offset = 0;
        i++;
    }
    if (start > (ULONG)max_fd)
        return ENHNDL;
    if (minimum == NUMSTD)
        table->first_free = (PROCESS_FD)start;
    return (PROCESS_FD)start;
}
static BOOL legacy_handle(WORD handle)
{
    return handle >= NUMSTD && handle < NUMHANDLES;
}

static void write_standard(PROCESS_FILES *table, PROCESS_FD descriptor, WORD handle)
{
    if (descriptor >= 0 && descriptor < NUMSTD && table->standard)
        table->standard[descriptor] = (SBYTE)handle;
}

static void mirror(PROCESS_FILES *table, PROCESS_FD descriptor, const PROCESS_FILE_BINDING *binding)
{
    WORD handle = 0;

    if (descriptor < 0 || descriptor >= NUMSTD)
        return;
    if (binding->state != FILE_EMPTY)
        handle = binding->file ? fs_owner_legacy_handle(binding->file) : binding->bios;
    write_standard(table, descriptor, handle);
}
static LONG mutate(PROCESS_FILES *table,UQUAD *generation)
{
    if (!table || table->retiring || table->snapshot ||
        !kproc_file_references_allowed(kproc_live_pd(table->owner))) return EACCDN;
    if (table->exhausted || !next_id(generation) || !next_id(&table->epoch)) {
        table->exhausted=TRUE;return EAGAIN;
    }
    return E_OK;
}
/* A legacy owner carries at most one explicit reference beyond the
 * canonical bindings, its original UFT aliases and the internal holds. */
static void classic_reference_counts(const SBYTE *standard, ULONG *references)
{
    WORD i;

    kproc_standard_file_refs(references);
    for (i = 0; i < NUMSTD; i++)
        if (legacy_handle(standard[i]))
            references[standard[i] - NUMSTD]++;
}

static BOOL classic_explicit(const FTAB *slot, const PD *pd, ULONG aliases)
{
    return slot->f_own == pd && slot->f_use > 0 &&
           (ULONG)slot->f_use > aliases + slot->f_staged_refs + slot->f_cleanup_refs;
}

BOOL process_files_prepare(PROCESS_FILES *table, PD *pd)
{
    BOOL needed[(NUMHANDLES + FD_PAGE_MASK) / FD_PAGE_SIZE] = {0};
    ULONG references[OPNFILES];
    KOWNER_GUARD guard;
    unsigned i;

    memset(table, 0, sizeof(*table));
    table->first_free = NUMSTD;
    kowner_enter(&guard, KOWNER_PROCESS);
    for (i = 0; i < OPNFILES && sft[i].f_own != pd; i++) { }
    if (i < OPNFILES) {
        classic_reference_counts(pd->p_uft, references);
        for (; i < OPNFILES; i++)
            if (classic_explicit(&sft[i], pd, references[i]))
                needed[(i + NUMSTD) >> FD_PAGE_SHIFT] = TRUE;
    }
    kowner_leave(&guard);

    for (i = 0; i < ARRAY_SIZE(needed); i++)
        if (needed[i] && !allocate_page(table, (PROCESS_FD)i << FD_PAGE_SHIFT))
            return FALSE;
    return TRUE;
}

void process_files_discard_unpublished(PROCESS_FILES *table)
{
    discard_pages(table);
}

BOOL process_files_init(PROCESS_FILES *table,KPROC *owner,SBYTE *standard)
{
    WORD i;
    ULONG page;
    ULONG references[OPNFILES];
    PD *pd=kproc_live_pd(owner);
    table->owner=owner;
    table->number=kproc_ref_number(owner);table->standard=standard;
    if (!pd || !next_id(&table->epoch)) return FALSE;
    /* A retained PE_GO basepage can already own legacy explicit descriptors.
     * Existing canonical bindings and its own standard aliases explain all
     * other ordinary references; f_own alone is never an ownership proof. */
    classic_reference_counts(standard, references);
    for (i=0;i<NUMSTD;i++) {
        PROCESS_FILE_BINDING *binding=&table->standard_binding[i];
        WORD h=standard[i];
        if (!h) continue;
        if (h>=0) {
            if (!legacy_handle(h) || !sft[h-NUMSTD].f_incarnation || !fs_sft_accessible(h-NUMSTD)) return FALSE;
            binding->file = &sft[h - NUMSTD];
            binding->incarnation = binding->file->f_incarnation;
        } else {
            if (!IS_BIOS_HANDLE(h)) return FALSE;
            binding->bios = h;
        }
        if (!next_id(&binding->generation)) return FALSE;
        binding->state = FILE_LIVE;
    }
    for (i=0;i<OPNFILES;i++) if (references[i] && (sft[i].f_use<=0 ||
        (ULONG)sft[i].f_use<references[i]+sft[i].f_staged_refs+sft[i].f_cleanup_refs)) return FALSE;
    for (i=0;i<OPNFILES;i++) {
        FTAB *slot=&sft[i];
        PROCESS_FILE_BINDING *binding;
        if (!classic_explicit(slot, pd, references[i])) continue;
        if (!slot->f_incarnation || !fs_sft_accessible(i)) return FALSE;
        binding = find_binding(table, i + NUMSTD);
        if (!binding || !next_id(&binding->generation)) return FALSE;
        /* Legacy Fdup uses a separate SFT slot, so one residual ordinary
         * reference is the sole explicit binding for this legacy owner. */
        binding->file=slot;binding->incarnation=slot->f_incarnation;
        set_binding_state(table, i + NUMSTD, binding, FILE_LIVE);
    }
    for (page = 0; page < table->page_count; page++)
        if (!table->pages[page]->used) return FALSE;
    return TRUE;
}
BOOL process_files_managed(PD *pd) { return kproc_files(pd)!=NULL; }
LONG process_files_change_admission(PD *pd)
{
    PROCESS_FILES *table=kproc_files(pd);
    if (!table) return E_OK;
    if (table->retiring || table->snapshot || !kproc_file_references_allowed(pd)) return EACCDN;
    return table->exhausted?EAGAIN:E_OK;
}
LONG process_files_operation_begin(PD *pd,PROCESS_FILE_OPERATION *operation)
{
    PROCESS_FILES *table=kproc_files(pd);
    KPROC *owner;
    UQUAD generation;
    LONG error;
    if (!operation || operation->table || operation->owner) return EINVAL;
    if (!table) return E_OK; /* established boot/legacy caller */
    if (table->operations==~(ULONG)0) return EAGAIN;
    owner=kproc_retain_live(table->owner);
    if (!owner) return EACCDN;
    error=mutate(table,&generation);
    if (error) { kproc_release(owner);return error; }
    table->operations++;
    operation->table=table;operation->owner=owner;
    return E_OK;
}
LONG process_files_search_begin(PD *pd,PROCESS_FILE_OPERATION *operation)
{
    PROCESS_FILES *table=kproc_files(pd);
    LONG error;
    if (table && table->search_busy) return EACCDN;
    error=process_files_operation_begin(pd,operation);
    if (!error && table) {
        table->search_busy=TRUE;operation->search=TRUE;
    }
    return error;
}
void process_files_operation_end(PROCESS_FILE_OPERATION *operation)
{
    PROCESS_FILES *table;
    KPROC *owner;
    if (!operation || !(table=operation->table)) return;
    owner=operation->owner;operation->table=NULL;operation->owner=NULL;
    if (!table->operations) panic("PROCESS operation underflow");
    if (operation->search) {
        if (!table->search_busy) panic("PROCESS search operation lost");
        operation->search=FALSE;table->search_busy=FALSE;
    }
    table->operations--;
    kproc_release(owner);
}
void process_files_invalidate_epoch(PROCESS_FILES *table)
{
    /* Authoritative invalidation cannot wait for or respect a snapshot freeze. */
    if (!table || table->retiring) return;
    if (!next_id(&table->epoch)) { table->epoch=0;table->exhausted=TRUE; }
}

static LONG live_binding(const PROCESS_FILES *table, PROCESS_FD descriptor,
                         const PROCESS_FILE_BINDING **out)
{
    const PROCESS_FILE_BINDING *binding;
    if (!table || descriptor < PROCESS_CONSOLE_FD) return EIHNDL;
    if (table->retiring) return EACCDN;
    binding=find_binding(table,descriptor);
    if (!binding) return EIHNDL;
    if (binding->state==FILE_OPENING) return EACCDN;
    if (binding->state!=FILE_LIVE || !binding->generation) return EIHNDL;
    *out = binding;
    return E_OK;
}

LONG process_files_fdflags(PD *pd, PROCESS_FD descriptor, BOOL set, UQUAD flags)
{
    PROCESS_FILES *table = kproc_files(pd);
    const PROCESS_FILE_BINDING *binding;
    UQUAD generation;
    LONG rc = live_binding(table, descriptor, &binding);
    if (rc) return rc;
    if (!set) return binding->fd_flags;
    if (flags & ~(UQUAD)(GEMDOS_FD_CLOEXEC | GEMDOS_FD_CLOFORK)) return EINVAL;
    rc = mutate(table, &generation);
    if (!rc) find_binding(table, descriptor)->fd_flags = (UBYTE)flags;
    return rc;
}

LONG process_files_resolve(PD *pd, PROCESS_FD descriptor, FS_HANDLE *out)
{
    PROCESS_FILES *table = kproc_files(pd);
    const PROCESS_FILE_BINDING *binding;
    FTAB *file;
    LONG error;

    if (!out)
        return EIHNDL;
    error = live_binding(table, descriptor, &binding);
    if (error == EIHNDL && table && descriptor == PROCESS_CONSOLE_FD) {
        *out = (FS_HANDLE){ .bios = PROCESS_CONSOLE_FD };
        return E_OK;
    }
    if (error)
        return error;
    file = binding->file;
    if (file && (!binding->incarnation || file->f_incarnation != binding->incarnation ||
                 !fs_owner_accessible(file) || (!file->f_bios && !file->f_ofd && !file->f_xfs)))
        return EIHNDL;
    out->slot = file;
    out->bios = file ? file->f_bios : binding->bios;
    out->incarnation = binding->incarnation;
    return E_OK;
}

BOOL process_files_binding_matches(const PROCESS_FILES *table, PROCESS_FD descriptor, UQUAD generation)
{
    const PROCESS_FILE_BINDING *binding;

    return generation && !live_binding(table, descriptor, &binding) && binding->generation == generation;
}

UQUAD process_files_binding_generation(PD *pd, PROCESS_FD descriptor)
{
    const PROCESS_FILE_BINDING *binding;

    return live_binding(kproc_files(pd), descriptor, &binding) ? 0 : binding->generation;
}

void process_files_close_exact(PD *pd, PROCESS_FD descriptor, UQUAD generation)
{
    PROCESS_FILES *table = kproc_files(pd);
    const PROCESS_FILE_BINDING *binding;
    FS_CLOSE_REPORT report;

    if (descriptor < NUMSTD || !generation || live_binding(table, descriptor, &binding) ||
        binding->generation != generation)
        return;
    if (table->preparation) {
        SNAPSHOT_BLOCK *block = table->preparation->bindings;
        unsigned lo = 0, hi;

        while (block && block->entries[block->count - 1].descriptor < descriptor)
            block = block->next;
        if (!block)
            panic("descriptor missing from admitted snapshot");
        hi = block->count;
        while (lo < hi) {
            unsigned m = lo + (hi - lo) / 2;

            if (block->entries[m].descriptor < descriptor)
                lo = m + 1;
            else
                hi = m;
        }
        if (block->entries[lo].descriptor != descriptor)
            panic("descriptor missing from admitted snapshot");
        block->entries[lo].pending_close = generation;
        return;
    }
    (void)process_files_close(pd, descriptor, TRUE, &report);
}

LONG process_files_poll_pin(const PROCESS_FILES *table, PROCESS_FD descriptor, UQUAD expected,
                            FS_FILE_REFERENCE *out, WORD *bios, UQUAD *generation)
{
    const PROCESS_FILE_BINDING *binding;
    LONG error = live_binding(table, descriptor, &binding);
    FTAB *file;

    if (error)
        return error;
    if (expected && binding->generation != expected)
        return EIHNDL;
    file = binding->file;
    if (!file) {
        *bios = binding->bios;
    } else {
        error = fs_reference_pin_poll(file, binding->incarnation, out);
        if (error)
            return error;
        *bios = file->f_bios;
    }
    *generation = binding->generation;
    return E_OK;
}

LONG process_files_open_bios(PD *pd, WORD bios, LONG max_fd)
{
    PROCESS_FILES *table = kproc_files(pd);
    PROCESS_FD descriptor;
    LONG error;

    if (!IS_BIOS_HANDLE(bios))
        return EIHNDL;
    if (!table)
        return EACCDN;
    error = process_files_change_admission(pd);
    if (error)
        return error;
    descriptor = lowest_free(table, NUMSTD, max_fd);
    if (descriptor < 0)
        return descriptor;
    error = process_files_bind_bios(pd, descriptor, bios);
    return error ? error : descriptor;
}

LONG process_files_open_begin(PD *pd, FTAB *file, PROCESS_FD max_fd)
{
    PROCESS_FILES *table = kproc_files(pd);
    PROCESS_FILE_BINDING *binding;
    PROCESS_FD descriptor;
    UQUAD generation;
    LONG error;

    if (!table || !file)
        return EIHNDL;
    error = process_files_change_admission(pd);
    if (error)
        return error;
    descriptor = lowest_free(table, NUMSTD, max_fd);
    if (descriptor < 0)
        return descriptor;
    binding = pin_binding(table, descriptor, TRUE);
    if (!binding)
        return ENSMEM;
    error = mutate(table, &generation);
    if (!error) {
        binding->generation = generation;
        binding->incarnation = file->f_incarnation;
        binding->fd_flags = 0;
        binding->bios = 0;
        binding->file = file;
        set_binding_state(table, descriptor, binding, FILE_OPENING);
        table->operations++;
    }
    unpin_binding(table, descriptor);
    return error ? error : descriptor;
}

LONG process_files_open_end(PD *pd, PROCESS_FD descriptor, FTAB *file, UBYTE fd_flags)
{
    PROCESS_FILES *table = kproc_files(pd);
    PROCESS_FILE_BINDING *binding;

    if (!table || !file)
        return EACCDN;
    binding = find_binding(table, descriptor);
    if (!binding || binding->state != FILE_OPENING || binding->file != file ||
        binding->incarnation != file->f_incarnation || table->retiring)
        return E_CHNG;
    if (!table->operations)
        panic("descriptor open owner lost");
    binding->fd_flags = fd_flags;
    table->operations--;
    binding->state = FILE_LIVE;
    return E_OK;
}

typedef struct {
    PROCESS_FD descriptor;
    UQUAD generation;
} FD_RESERVATION;

/* Selection, resident copy and publication run without backend callbacks.
 * Hold the pages until the full batch has been copied or rolled back. */
static LONG reserve_descriptors(PROCESS_FILES *table, FD_RESERVATION *slots,
                                unsigned count, PROCESS_FD max_fd, unsigned *pinned,
                                UQUAD *epoch)
{
    PROCESS_FD minimum = NUMSTD;
    unsigned i;

    for (i = 0; i < count; i++) {
        PROCESS_FD fd = lowest_free(table, minimum, max_fd);

        if (fd < 0)
            return fd;
        if (!pin_binding(table, fd, TRUE))
            return ENSMEM;
        slots[i].descriptor = fd;
        (*pinned)++;
        if (!next_id(&slots[i].generation))
            return EAGAIN;
        if (fd == INT32_MAX && i + 1 < count)
            return ENHNDL;
        if (fd < INT32_MAX)
            minimum = fd + 1;
    }
    if (!next_id(epoch))
        return EAGAIN;
    return E_OK;
}

static void release_reservations(PROCESS_FILES *table, const FD_RESERVATION *slots, unsigned count)
{
    unsigned i;

    for (i = 0; i < count; i++)
        unpin_binding(table, slots[i].descriptor);
}

static void publish_descriptor(PROCESS_FILES *table, const FD_RESERVATION *slot,
                               FTAB *file, UQUAD incarnation, UBYTE fd_flags)
{
    PROCESS_FILE_BINDING *binding = find_binding(table, slot->descriptor);

    binding->fd_flags = fd_flags;
    binding->file = file;
    binding->bios = 0;
    binding->incarnation = incarnation;
    binding->generation = slot->generation;
    set_binding_state(table, slot->descriptor, binding, FILE_LIVE);
}

static BOOL copy_descriptors(PD *pd, KPROC_USER_COPY *output, const FD_RESERVATION *slots,
                             unsigned count, BOOL wide)
{
    union {
        PROCESS_FD native[PTOS_SOCKET_RIGHTS_MAX];
        WORD legacy[PTOS_SOCKET_RIGHTS_MAX];
    } wire;
    unsigned i;

    if (!output || output->pd != pd)
        return FALSE;
    for (i = 0; i < count; i++) {
        if (wide)
            wire.native[i] = slots[i].descriptor;
        else
            wire.legacy[i] = (WORD)slots[i].descriptor;
    }
    return kproc_user_copy_range(output, 0, &wire,
                    count * (wide ? sizeof(PROCESS_FD) : sizeof(WORD)));
}

LONG process_files_open_pair(PD *pd, FTAB *const files[2], KPROC_USER_COPY *output,
                            UBYTE fd_flags, PROCESS_FD max_fd, BOOL wide)
{
    PROCESS_FILES *table = kproc_files(pd);
    FD_RESERVATION slots[2];
    UQUAD epoch;
    LONG error;
    unsigned i, pinned = 0;

    if (!table || !files[0] || !files[1] || files[0] == files[1])
        return EIHNDL;
    error = process_files_change_admission(pd);
    if (error)
        return error;
    if (!wide && max_fd > INT16_MAX)
        max_fd = INT16_MAX;
    error = reserve_descriptors(table, slots, 2, max_fd, &pinned, &epoch);
    if (!error && (!output || output->bytes != 2 * (wide ? sizeof(PROCESS_FD) : sizeof(WORD)) ||
                   !copy_descriptors(pd, output, slots, 2, wide)))
        error = EIMBA;
    if (!error) {
        for (i = 0; i < 2; i++)
            publish_descriptor(table, &slots[i], files[i], files[i]->f_incarnation, fd_flags);
        table->epoch = epoch;
    }
    release_reservations(table, slots, pinned);
    return error;
}

/* Each successfully published alias consumes one exact staged reference. */
LONG process_files_receive(PD *pd, FS_FILE_REFERENCE *references, unsigned count,
                           KPROC_USER_COPY *output, UBYTE fd_flags, PROCESS_FD max_fd)
{
    PROCESS_FILES *table = kproc_files(pd);
    FD_RESERVATION slots[PTOS_SOCKET_RIGHTS_MAX];
    BOOL wide = max_fd > INT16_MAX;
    UQUAD epoch;
    unsigned i, pinned = 0;
    LONG error = process_files_change_admission(pd);

    if (error < 0)
        return error;
    if (!table || !count || count > ARRAY_SIZE(slots))
        return EINVAL;
    for (i = 0; i < count; i++)
        if (!fs_reference_publishable(&references[i]))
            return EIHNDL;
    error = reserve_descriptors(table, slots, count, max_fd, &pinned, &epoch);
    if (!error && !copy_descriptors(pd, output, slots, count, wide))
        error = EIMBA;
    if (!error) {
        for (i = 0; i < count; i++) {
            publish_descriptor(table, &slots[i], references[i].owner, references[i].incarnation, fd_flags);
            fs_reference_publish(&references[i]);
        }
        table->epoch = epoch;
    }
    release_reservations(table, slots, pinned);
    return error;
}
LONG process_files_bind_bios(PD *pd, PROCESS_FD descriptor, WORD bios)
{
    PROCESS_FILES *table = kproc_files(pd);
    PROCESS_FILE_BINDING *binding;
    UQUAD generation;
    LONG error;

    if (!table || descriptor < 0 || !IS_BIOS_HANDLE(bios))
        return EIHNDL;
    binding = pin_binding(table, descriptor, TRUE);
    if (!binding)
        return ENSMEM;
    if (binding->state != FILE_EMPTY && binding->file)
        error = EACCDN; /* replacement must dispose the old binding */
    else
        error = mutate(table, &generation);
    if (!error) {
        binding->fd_flags = 0;
        binding->file = NULL;
        binding->bios = bios;
        binding->incarnation = 0;
        binding->generation = generation;
        set_binding_state(table, descriptor, binding, FILE_LIVE);
        mirror(table, descriptor, binding);
    }
    unpin_binding(table, descriptor);
    return error;
}
static LONG duplicate_binding(PD *source, PROCESS_FD descriptor, PD *target,
                              PROCESS_FD destination, PROCESS_FD max_fd, UBYTE fd_flags)
{
    PROCESS_FILES *table=kproc_files(target);
    FS_FILE_REFERENCE reference=FS_FILE_REFERENCE_INIT;
    PROCESS_FILE_CLOSE close=PROCESS_FILE_CLOSE_INIT;
    FS_CLOSE_REPORT report;
    KPROC *owner=NULL,*target_owner=NULL;
    FS_HANDLE file;
    PROCESS_FILE_BINDING *binding = NULL;
    UQUAD incarnation,generation,empty;
    LONG error;
    if (!table || !source || source!=run || !kproc_file_references_allowed(source)) return EACCDN;
    if (descriptor < PROCESS_CONSOLE_FD || destination < PROCESS_CONSOLE_FD || destination > max_fd)
        return EIHNDL;
    error = fs_handle_lookup(descriptor, &file);
    if (error)
        return error;
    incarnation = file.incarnation;
    if (file.slot && file.slot->f_process_private)
        return EACCDN;
    error=mutate(table,&generation);if (error) return error;
    if (process_files_managed(source)) {
        owner=kproc_retain(source);if (!owner) return EACCDN;
    }
    target_owner=kproc_retain_live(table->owner);if (!target_owner) { error=EACCDN;goto done; }
    if (file.slot) {
        error=owner?fs_reference_acquire(owner,descriptor,incarnation,&reference):
                    fs_reference_acquire_boot(source,(WORD)descriptor,incarnation,&reference);
        if (error) goto done;
    }
    binding = pin_binding(table, destination, TRUE);
    if (!binding) { error=ENSMEM;goto done; }
    empty=binding->generation;
    if (binding->state!=FILE_EMPTY) {
        error=process_files_close_begin(target,destination,&close);
        if (error) goto done;
        empty=close.empty_generation;
        memset(&report,0,sizeof(report));report.disposition=FS_CLOSE_CONSUMED;
        if (close.reference.owned) fs_reference_close(&close.reference,TRUE,&report);
        process_files_close_end(&close,&report);
    }
    /* Backend callbacks may install a successor. The outer operation owns
     * only its captured empty generation, never that successor binding. */
    if (table->retiring || table->snapshot || binding->generation!=empty ||
        (binding->state!=FILE_EMPTY && binding->file) ||
        (reference.owned && !fs_reference_publishable(&reference))) { error=EACCDN;goto done; }
    binding->fd_flags=fd_flags;
    binding->generation=generation;
    binding->incarnation=incarnation;
    binding->file=file.slot;
    binding->bios=file.bios;
    /* A saved physical console restores the implicit default binding. */
    set_binding_state(table, destination, binding,
                      destination == PROCESS_CONSOLE_FD && !file.slot && file.bios == PROCESS_CONSOLE_FD
                      ? FILE_EMPTY : FILE_LIVE);
    if (reference.owned) fs_reference_publish(&reference);
    mirror(table,destination,binding);
    error = destination == PROCESS_CONSOLE_FD ? E_OK : destination;
done:
    if (binding)
        unpin_binding(table, destination);
    if (reference.owned) {
        fs_reference_close(&reference,TRUE,&report);
        if (reference.owned) panic("descriptor duplicate rollback retained owner");
    }
    kproc_release(target_owner);kproc_release(owner);return error;
}

static LONG duplicate_with_flags(PD *source, PROCESS_FD descriptor, PD *target,
                                 PROCESS_FD destination, PROCESS_FD max_fd, UBYTE fd_flags)
{
    if (destination == -1) {
        PROCESS_FILES *table = kproc_files(target);

        if (!table || !source || source != run || !kproc_file_references_allowed(source))
            return EACCDN;
        destination = lowest_free(table, NUMSTD, max_fd);
        if (destination < 0)
            return destination;
    }
    return duplicate_binding(source, descriptor, target, destination, max_fd, fd_flags);
}

LONG process_files_duplicate(PD *source, PROCESS_FD descriptor, PD *target,
                             PROCESS_FD destination, PROCESS_FD max_fd)
{
    return duplicate_with_flags(source, descriptor, target, destination, max_fd, 0);
}

LONG process_files_open_console(PROCESS_FD max_fd, UBYTE fd_flags)
{
    return duplicate_with_flags(run, PROCESS_CONSOLE_FD, run, -1, max_fd, fd_flags);
}

LONG process_files_force_console(PD *target, PROCESS_FD source)
{
    if (target == run && source == PROCESS_CONSOLE_FD) {
        FS_HANDLE file;

        return fs_handle_lookup(source, &file);
    }
    return duplicate_binding(run, source, target, PROCESS_CONSOLE_FD, INT32_MAX, 0);
}

LONG process_files_force_bios(PD *pd,PROCESS_FD descriptor,WORD bios)
{
    PROCESS_FILES *table=kproc_files(pd);
    PROCESS_FILE_BINDING *binding;
    PROCESS_FILE_CLOSE operation=PROCESS_FILE_CLOSE_INIT;
    FS_CLOSE_REPORT report;
    UQUAD generation,empty;
    KPROC *owner;
    LONG error;
    if (!table || descriptor < PROCESS_CONSOLE_FD || !IS_BIOS_HANDLE(bios)) return EIHNDL;
    error=mutate(table,&generation);if (error) return error;
    owner=kproc_retain_live(table->owner);if (!owner) return EACCDN;
    binding = pin_binding(table, descriptor, TRUE);
    if (!binding) {
        kproc_release(owner);
        return ENSMEM;
    }
    empty=binding->generation;
    if (binding->state!=FILE_EMPTY) {
        error=process_files_close_begin(pd,descriptor,&operation);if (error) goto done;
        empty=operation.empty_generation;
        memset(&report,0,sizeof(report));report.disposition=FS_CLOSE_CONSUMED;
        if (operation.reference.owned) fs_reference_close(&operation.reference,TRUE,&report);
        process_files_close_end(&operation,&report);
    }
    if (table->retiring || table->snapshot || binding->generation!=empty ||
        (binding->state!=FILE_EMPTY && binding->file)) { error=EACCDN;goto done; }
    binding->generation=generation;binding->incarnation=0;
    binding->fd_flags=0;binding->file=NULL;binding->bios=bios;
    set_binding_state(table, descriptor, binding, FILE_LIVE);
    mirror(table,descriptor,binding);error=E_OK;
done:
    unpin_binding(table, descriptor);
    kproc_release(owner);return error;
}
LONG process_files_close_begin(PD *pd,PROCESS_FD descriptor,PROCESS_FILE_CLOSE *operation)
{
    PROCESS_FILES *table=kproc_files(pd);
    PROCESS_FILE_BINDING *binding;
    UQUAD generation;
    LONG error;
    if (!operation || operation->active || operation->reference.owned) return EINVAL;
    if (descriptor < PROCESS_CONSOLE_FD) return EIHNDL;
    if (!table) return EACCDN;
    binding = pin_binding(table, descriptor, FALSE);
    if (!binding) return EIHNDL;
    if (binding->state != FILE_LIVE) {
        error = binding->state == FILE_OPENING ? EACCDN : EIHNDL;
        goto fail;
    }
    error=mutate(table,&generation);if (error) goto fail;
    operation->owner=kproc_retain_identity(table->owner);
    if (!operation->owner) { error=EAGAIN;goto fail; }
    if (binding->file) {
        error=fs_reference_unpublish(binding->file,binding->incarnation,&operation->reference);
        if (error) { kproc_release(operation->owner);operation->owner=NULL;goto fail; }
    }
    operation->table=table;operation->descriptor=descriptor;
    operation->empty_generation=generation;operation->active=TRUE;
    set_binding_state(table, descriptor, binding, FILE_EMPTY);
    binding->file=NULL;binding->bios=0;
    binding->generation=generation;table->operations++;
    if (descriptor >= 0 && descriptor < NUMSTD)
        write_standard(table, descriptor, get_default_handle(descriptor));
    fpoll_notify();
    return E_OK;
fail:
    unpin_binding(table, descriptor);
    return error;
}
LONG process_files_close_end(PROCESS_FILE_CLOSE *operation,FS_CLOSE_REPORT *report)
{
    PROCESS_FILES *table;
    PROCESS_FILE_BINDING *binding;
    LONG error;
    if (!operation || !operation->active || !report) return EINVAL;
    table=operation->table;binding=find_binding(table,operation->descriptor);
    if (!binding) panic("descriptor close lost its binding page");
    if (operation->reference.owned) {
        if (!table->retiring && binding->state==FILE_EMPTY &&
            binding->generation==operation->empty_generation && !table->snapshot &&
            fs_reference_publishable(&operation->reference)) {
            binding->file=operation->reference.owner;
            binding->bios=0;
            binding->incarnation=operation->reference.incarnation;
            set_binding_state(table, operation->descriptor, binding, FILE_LIVE);
            fs_reference_publish(&operation->reference);
            mirror(table,operation->descriptor,binding);
        } else {
            /* A callback installed a successor generation or source retired.
             * This old exact reference becomes existing residual service work;
             * never drop it or overwrite the successor binding. */
            error=fs_reference_dispose(&operation->reference,report);
            if (error) panic("descriptor retained close lost disposal owner");
        }
    } else if (!table->retiring && operation->descriptor >= 0 && operation->descriptor<NUMSTD &&
               binding->state==FILE_EMPTY && binding->generation==operation->empty_generation) {
        binding->fd_flags=0;
        binding->file=NULL;
        binding->bios=get_default_handle(operation->descriptor);
        binding->incarnation=0;set_binding_state(table, operation->descriptor, binding, FILE_LIVE);
        mirror(table,operation->descriptor,binding);
    }
    if (!table->operations) panic("descriptor close operation underflow");
    table->operations--;operation->active=FALSE;
    unpin_binding(table, operation->descriptor);
    kproc_release(operation->owner);operation->owner=NULL;operation->table=NULL;
    return E_OK;
}
LONG process_files_close(PD *pd,PROCESS_FD descriptor,BOOL dispose,FS_CLOSE_REPORT *report)
{
    PROCESS_FILE_CLOSE operation=PROCESS_FILE_CLOSE_INIT;
    LONG error=process_files_close_begin(pd,descriptor,&operation);
    if (error) { memset(report,0,sizeof(*report));report->disposition=FS_CLOSE_NOT_OWNED;return report->error=error; }
    memset(report,0,sizeof(*report));report->disposition=FS_CLOSE_CONSUMED;
    error=operation.reference.owned?fs_reference_close(&operation.reference,dispose,report):E_OK;
    process_files_close_end(&operation,report);return error;
}
void process_files_invalidate(PROCESS_FILES *table, FTAB *file)
{
    PROCESS_FD descriptor = PROCESS_FILES_BEFORE_FIRST;
    const PROCESS_FILE_BINDING *entry;
    UQUAD generation;
    BOOL changed = FALSE;

    if (!table || table->retiring)
        return;
    while (process_files_next(table, &descriptor, &entry)) {
        PROCESS_FILE_BINDING *binding;

        if (entry->file != file || entry->incarnation != file->f_incarnation)
            continue;
        binding = find_binding(table, descriptor);
        if (binding->state == FILE_OPENING) {
            if (!table->operations) panic("invalidated descriptor open underflow");
            table->operations--;
        }
        if (!next_id(&generation)) { generation=0;table->exhausted=TRUE; }
        binding->generation = generation;
        binding->file = NULL;
        binding->bios = 0;
        set_binding_state(table, descriptor, binding, FILE_EMPTY);
        changed = TRUE;
        if (descriptor >= 0 && descriptor < NUMSTD) {
            binding->fd_flags = 0;
            binding->bios = get_default_handle(descriptor);
            binding->incarnation = 0;
            binding->state = generation ? FILE_LIVE : FILE_EMPTY;
            mirror(table, descriptor, binding);
        } else if (descriptor >= NUMSTD) {
            prune_page(table, file_page(table, descriptor));
        }
    }
    /* Media invalidation overrides snapshot admission. */
    if (changed && !next_id(&table->epoch)) { table->epoch=0;table->exhausted=TRUE; }
}

void process_files_retire(PROCESS_FILES *table)
{
    PROCESS_FD descriptor = PROCESS_FILES_BEFORE_FIRST;
    const PROCESS_FILE_BINDING *entry;
    KPROC *owner;

    if (!table || table->retiring)
        return;
    owner = kproc_retain_identity(table->owner);
    if (!owner)
        panic("retiring descriptor identity saturation");
    table->retiring = TRUE;
    table->epoch = 0;
    while (process_files_next(table, &descriptor, &entry)) {
        PROCESS_FILE_BINDING *binding = find_binding(table, descriptor);
        FTAB *file = entry->file;
        UQUAD incarnation = entry->incarnation;
        FS_FILE_REFERENCE reference = FS_FILE_REFERENCE_INIT;
        FS_CLOSE_REPORT report;
        LONG error;

        if (entry->state == FILE_OPENING) {
            if (!table->operations) panic("retiring descriptor open underflow");
            table->operations--;
        }
        binding->generation = 0;
        binding->file = NULL;
        binding->bios = 0;
        set_binding_state(table, descriptor, binding, FILE_EMPTY);
        if (descriptor >= NUMSTD)
            prune_page(table, file_page(table, descriptor));
        if (!file)
            continue;
        error = fs_reference_unpublish(file, incarnation, &reference);
        if (error) {
            if (error != EIHNDL && error != E_CHNG) panic("retiring descriptor reference lost");
            continue;
        }
        fs_reference_close(&reference, TRUE, &report);
        kproc_note_file_owner_cleanup(table->owner, report.error, report.disposition == FS_CLOSE_TRANSFERRED);
        if (reference.owned) panic("retiring descriptor still owned");
    }
    table->standard = NULL;
    kproc_release(owner);
}

void process_files_retire_image(PD *pd)
{
    /* A provider close may publish a successor in a later descriptor. */
    UQUAD last_generation = file_id;
    PROCESS_FILES *table = kproc_files(pd);
    PROCESS_FD descriptor = PROCESS_FILES_BEFORE_FIRST;
    const PROCESS_FILE_BINDING *entry;

    if (!table)
        return;
    while (kproc_files(pd) == table && process_files_next(table, &descriptor, &entry)) {
        FS_HANDLE file;
        FS_CLOSE_REPORT close;

        if (entry->generation <= last_generation &&
            process_files_resolve(pd, descriptor, &file) == E_OK &&
            ((entry->fd_flags & GEMDOS_FD_CLOEXEC) || (file.slot && file.slot->f_process_private)))
            process_files_close(pd, descriptor, TRUE, &close);
    }
}

static void free_snapshot_blocks(SNAPSHOT_BLOCK *block)
{
    while (block) {
        SNAPSHOT_BLOCK *next = block->next;

        kfree(block);
        block = next;
    }
}

static BOOL snapshot_capture(KPROC_FILE_SNAPSHOT *snapshot)
{
    SNAPSHOT_BLOCK **link = &snapshot->bindings;
    SNAPSHOT_BLOCK *block = NULL;
    const PROCESS_FILE_BINDING *binding;
    PROCESS_FD fd = PROCESS_FILES_BEFORE_FIRST;

    while (process_files_next(snapshot->table, &fd, &binding)) {
        SNAPSHOT_BINDING *entry;

        if (!block || block->count == SNAPSHOT_BLOCK_SIZE) {
            block = kalloc(sizeof(*block));
            if (!block)
                return FALSE;
            memset(block, 0, sizeof(*block));
            *link = block;
            link = &block->next;
        }
        entry = &block->entries[block->count++];
        entry->descriptor = fd;
        entry->binding = *binding;
    }
    return TRUE;
}

LONG kproc_files_snapshot_begin(KPROC *source, KPROC_FILE_SNAPSHOT **out)
{
    KPROC_FILE_SNAPSHOT *snapshot;
    PROCESS_FILES *table = kproc_ref_files(source);
    PD *pd = kproc_live_pd(source);
    UQUAD ticket;

    if (!out || *out || !source || !table || !pd || pd != run || table->retiring ||
        table->snapshot || table->operations || table->exhausted || !kproc_file_references_allowed(pd))
        return EACCDN;
    snapshot = kalloc(sizeof(*snapshot));
    if (!snapshot)
        return ENSMEM;
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->table = table;
    if (!snapshot_capture(snapshot)) {
        free_snapshot_blocks(snapshot->bindings);
        kfree(snapshot);
        return ENSMEM;
    }
    snapshot->source = kproc_retain_live(source);
    if (!snapshot->source || !next_id(&ticket)) {
        kproc_release(snapshot->source);
        free_snapshot_blocks(snapshot->bindings);
        kfree(snapshot);
        return EAGAIN;
    }
    snapshot->number = table->number;
    snapshot->ticket = ticket;
    snapshot->epoch = table->epoch;
    snapshot->execution = execution_id();
    snapshot->staged.first_free = NUMSTD;
    table->snapshot = ticket;
    table->preparation = snapshot;
    *out = snapshot;
    return E_OK;
}

static BOOL snapshot_identity_live(const KPROC_FILE_SNAPSHOT *snapshot)
{
    PROCESS_FILES *table;

    if (!snapshot || snapshot->committed || snapshot->cancelled || !(table=snapshot->table) || !snapshot->source ||
        table!=kproc_ref_files(snapshot->source) || table->owner!=snapshot->source ||
        table->number!=snapshot->number || table->snapshot!=snapshot->ticket || table->preparation!=snapshot || table->retiring ||
        table->epoch!=snapshot->epoch || table->operations || table->exhausted ||
        !kproc_live_pd(snapshot->source)) return FALSE;
    if (snapshot->prepared) {
        const SNAPSHOT_BLOCK *block;
        PROCESS_FILES *target = kproc_ref_files(snapshot->target);

        if (!target || target->retiring || target->snapshot || target->operations ||
            target->epoch!=snapshot->target_before || !kproc_live_pd(snapshot->target)) return FALSE;
        for (block = snapshot->bindings; block; block = block->next) {
            unsigned i;

            for (i = 0; i < block->count; i++) {
                const FS_FILE_REFERENCE *ref = &block->entries[i].reference;

                if (ref->owned && !fs_reference_publishable(ref))
                    return FALSE;
            }
        }
    }
    return kproc_file_references_allowed(kproc_live_pd(snapshot->source));
}

BOOL kproc_files_snapshot_validate(const KPROC_FILE_SNAPSHOT *snapshot)
{
    return snapshot_identity_live(snapshot) && kproc_live_pd(snapshot->source)==run &&
        snapshot->execution==execution_id();
}

LONG kproc_files_snapshot_seal(KPROC_FILE_SNAPSHOT *snapshot)
{
    if (!kproc_files_snapshot_validate(snapshot) || !snapshot->prepared) return EACCDN;
    snapshot->sealed=TRUE;return E_OK;
}

/* Each independently cloned directory has one entry in this list. Further
 * aliases stage a reference to that same child description. */
static LONG inherit_file_binding(KPROC_FILE_SNAPSHOT *snapshot, SNAPSHOT_BINDING *entry,
                                 SNAPSHOT_BINDING **directories)
{
    FS_FILE_REFERENCE *ref = &entry->reference;
    FS_FILE_REFERENCE copy = FS_FILE_REFERENCE_INIT;
    FS_HANDLE source;
    SNAPSHOT_BINDING *previous;
    LONG rc = fs_reference_acquire(snapshot->source, entry->descriptor, entry->binding.incarnation, ref);

    if (rc < 0) return rc;
    rc = fs_reference_lookup(ref, &source);
    if (rc < 0 || !source.slot->f_xfs) return rc;
    for (previous = *directories; previous; previous = previous->next_directory) {
        FTAB *file = previous->binding.file;

        if (file->f_incarnation == previous->binding.incarnation && file->f_xfs == source.slot->f_xfs)
            break;
    }
    if (previous)
        rc = fs_reference_copy_staged(&previous->reference, &copy);
    else
        rc = xfs_fork_directory(&source, snapshot->target, &copy);
    if (copy.owned) {
        fs_reference_unpin(ref);
        *ref = copy;
        if (!previous) {
            entry->next_directory = *directories;
            *directories = entry;
        }
    }
    return rc;
}

static BOOL target_has_files(const PROCESS_FILES *table)
{
    PROCESS_FD fd = PROCESS_FILES_BEFORE_FIRST;
    const PROCESS_FILE_BINDING *binding;

    while (process_files_next(table, &fd, &binding))
        if (binding->file)
            return TRUE;
    return FALSE;
}

static LONG snapshot_prepare_body(KPROC_FILE_SNAPSHOT *snapshot, KPROC *target, UWORD policy)
{
    PROCESS_FILES *table = kproc_ref_files(target);
    SNAPSHOT_BINDING *directories = NULL;
    SNAPSHOT_BLOCK *block;
    unsigned i;
    UBYTE omit_flags;
    LONG error;

    if (!kproc_files_snapshot_validate(snapshot) || snapshot->prepared || snapshot->target ||
        !table || target == snapshot->source || table->retiring || table->snapshot ||
        table->operations || table->exhausted || !kproc_live_pd(target))
        return EACCDN;
    switch (policy) {
    case PROCESS_FILES_STANDARD:
    case PROCESS_FILES_ALL:
        omit_flags = GEMDOS_FD_CLOFORK;
        break;
    case PROCESS_FILES_EXEC:
        omit_flags = GEMDOS_FD_CLOEXEC;
        break;
    case PROCESS_FILES_LAUNCH:
        omit_flags = GEMDOS_FD_CLOFORK | GEMDOS_FD_CLOEXEC;
        break;
    default:
        return EACCDN;
    }
    if (target_has_files(table))
        return EACCDN;
    snapshot->target = kproc_retain_live(target);
    if (!snapshot->target)
        return EACCDN;
    snapshot->target_before = table->epoch;
    snapshot->policy = policy;
    if (!next_id(&snapshot->target_epoch))
        return EAGAIN;
    for (block = snapshot->bindings; block; block = block->next) {
        for (i = 0; i < block->count; i++) {
            SNAPSHOT_BINDING *entry = &block->entries[i];
            PROCESS_FILE_BINDING *binding;
            FTAB *file = entry->binding.file;
            PROCESS_FD fd = entry->descriptor;
            UQUAD generation;

            if (policy == PROCESS_FILES_STANDARD && fd >= NUMSTD)
                goto prepared;
            if (entry->binding.state != FILE_LIVE)
                return EACCDN;
            if ((entry->binding.fd_flags & omit_flags) ||
                (file && file->f_incarnation == entry->binding.incarnation && file->f_process_private))
                continue;
            if (!next_id(&generation))
                return EAGAIN;
            if (file) {
                error = inherit_file_binding(snapshot, entry, &directories);
                if (error)
                    return error;
                /* A provider can revoke the source while cloning a cursor. */
                if (!kproc_files_snapshot_validate(snapshot))
                    return EACCDN;
            }
            binding = pin_binding(&snapshot->staged, fd, TRUE);
            if (!binding)
                return ENSMEM;
            *binding = entry->binding;
            binding->generation = generation;
            if (entry->reference.owned) {
                binding->file = entry->reference.owner;
                binding->incarnation = entry->reference.incarnation;
            }
            set_binding_state(&snapshot->staged, fd, binding, FILE_LIVE);
            unpin_binding(&snapshot->staged, fd);
        }
    }
prepared:
    snapshot->prepared = TRUE;
    return kproc_files_snapshot_validate(snapshot) ? E_OK : EACCDN;
}

LONG kproc_files_snapshot_prepare(KPROC_FILE_SNAPSHOT *snapshot, KPROC *target, UWORD policy)
{
    LONG error;

    if (!snapshot || snapshot->preparing || snapshot->cancelled) return EACCDN;
    snapshot->preparing = TRUE;
    error = snapshot_prepare_body(snapshot, target, policy);
    snapshot->preparing = FALSE;
    if (snapshot->cancelled) {
        KPROC_FILE_SNAPSHOT *discard = snapshot;

        kproc_files_snapshot_end(&discard);
        return EACCDN;
    }
    return error;
}

void kproc_files_snapshot_commit(KPROC_FILE_SNAPSHOT *snapshot, KPROC *target)
{
    PROCESS_FILES *table = kproc_ref_files(target);
    SNAPSHOT_BLOCK *block;
    unsigned i;

    /* Only the admitted creator may seal. Its existing scheduler root can
     * consume that token without impersonating the suspended execution. */
    if (!snapshot_identity_live(snapshot) || !snapshot->sealed || !snapshot->prepared ||
        snapshot->target != target || target_has_files(table))
        panic("descriptor snapshot commit changed");
    for (block = snapshot->bindings; block; block = block->next) {
        for (i = 0; i < block->count; i++) {
            FS_FILE_REFERENCE *reference = &block->entries[i].reference;

            if (reference->owned)
                fs_reference_publish(reference);
        }
    }

    /* Commit can run under the PROCESS/THREAD owner locks. Take the
     * prepared pages and pass the previous index to unlocked cleanup. */
    if (snapshot->policy != PROCESS_FILES_STANDARD) {
        PROCESS_FILE_PAGE **pages = table->pages;
        ULONG count = table->page_count, capacity = table->page_capacity;

        table->pages = snapshot->staged.pages;
        table->page_count = snapshot->staged.page_count;
        table->page_capacity = snapshot->staged.page_capacity;
        table->first_free = NUMSTD;
        snapshot->staged.pages = pages;
        snapshot->staged.page_count = count;
        snapshot->staged.page_capacity = capacity;
    }
    table->console_binding = snapshot->staged.console_binding;
    for (i = 0; i < NUMSTD; i++) {
        PROCESS_FILE_BINDING *binding = &table->standard_binding[i];

        *binding = snapshot->staged.standard_binding[i];
        mirror(table, i, binding);
    }
    table->epoch = snapshot->target_epoch;
    snapshot->committed = TRUE;
    snapshot->table->preparation = NULL;
    snapshot->table->snapshot = 0;
}

void kproc_files_snapshot_end(KPROC_FILE_SNAPSHOT **handle)
{
    KPROC_FILE_SNAPSHOT *snapshot;
    SNAPSHOT_BLOCK *block;
    unsigned i;

    if (!handle || !(snapshot=*handle)) return;
    *handle = NULL;
    if (snapshot->preparing) { snapshot->cancelled=TRUE;return; }
    /* Release admission before any callback. Staged references and retained
     * identities keep cleanup safe if a callback starts a successor. */
    if (!snapshot->committed) {
        if (snapshot->table->snapshot==snapshot->ticket) snapshot->table->snapshot=0;
        else panic("descriptor snapshot admission replaced");
    }
    if (snapshot->table->preparation == snapshot)
        snapshot->table->preparation = NULL;
    for (block = snapshot->bindings; block; block = block->next) {
        for (i = 0; i < block->count; i++) {
            const SNAPSHOT_BINDING *entry = &block->entries[i];
            PD *owner = kproc_live_pd(snapshot->source);

            if (owner && entry->pending_close)
                process_files_close_exact(owner, entry->descriptor, entry->pending_close);
        }
    }
    for (block = snapshot->bindings; block; block = block->next) {
        for (i = 0; i < block->count; i++) {
            FS_FILE_REFERENCE *reference = &block->entries[i].reference;
            FS_CLOSE_REPORT report;

            if (!reference->owned)
                continue;
            fs_reference_close(reference, TRUE, &report);
            if (reference->owned) panic("descriptor snapshot rollback retained owner");
        }
    }
    discard_pages(&snapshot->staged);
    free_snapshot_blocks(snapshot->bindings);
    kproc_release(snapshot->target);
    kproc_release(snapshot->source);
    kfree(snapshot);
}
/* PROCESS_FILES_EXEC for a Pexec child: like a FreeMiNT Pexec child
 * (and every TOS program, whose handles are global) it can use each of its
 * parent's open descriptors, under the same local numbers, with its own close
 * rights. Exec omits close-on-exec descriptors.
 * PROCESS_FILES_STANDARD for the clone factory's COPY_STANDARD_HANDLES. A
 * nonmanaged boot caller hands on its standard handles only. */
LONG process_files_inherit(PD *target,PD *source,UWORD policy)
{
    WORD i;
    KPROC_FILE_SNAPSHOT *snapshot=NULL;
    KPROC *parent,*child;
    LONG error;
    /* ALL preserves close-on-exec descriptors across a fork. */
    if (policy!=PROCESS_FILES_STANDARD && policy!=PROCESS_FILES_EXEC) return EINVAL;
    parent=kproc_retain(source);child=kproc_retain(target);
    if (child && !process_files_managed(source)) {
        error=E_OK;
        for (i=0;i<NUMSTD;i++) {
            LONG copied=process_files_duplicate(source,i,target,i,INT32_MAX);
            if (copied<0) { error=copied;break; }
        }
        goto done;
    }
    if (!parent || !child) { error=EACCDN;goto done; }
    error=kproc_files_snapshot_begin(parent,&snapshot);
    if (!error) error=kproc_files_snapshot_prepare(snapshot,child,policy);
    if (!error) error=kproc_files_snapshot_seal(snapshot);
    if (!error) kproc_files_snapshot_commit(snapshot,child);
    kproc_files_snapshot_end(&snapshot);
done:
    kproc_release(parent);kproc_release(child);return error;
}
