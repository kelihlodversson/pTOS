/*
 * procmem.h - tracked process memory and address spaces
 *
 * Copyright (C) 2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
#ifndef PROCMEM_H
#define PROCMEM_H

#include "portab.h"
#include "config.h"
/* <>, not "": a quoted name is looked for next to this file first, which
 * would always find the generic include/aspace_types.h and never the
 * include/arch/<arch>/ one */
#include <aspace_types.h>   /* VADDR, PADDR, ASPACE_ROOT, USER_VA_LIMIT */

#if CONF_WITH_PROCMEM

/*
 * Process allocations
 * -------------------
 * Everything a process owns in user memory -- its environment, its
 * basepage and TPA -- comes from one low virtual window that lies entirely
 * below USER_VA_LIMIT, so any address in it fits the 32-bit GEMDOS ABI
 * fields (p_env, p_tbase, p_hitpa, ...).  That is a VIRTUAL constraint, met
 * by construction: procmem_alloc() can only return window addresses.
 * The PHYSICAL pages backing the window are chosen separately and may lie
 * anywhere in RAM (above 4 GiB included, on x86-64), because the MMU maps
 * them; nothing here assumes a low physical address.
 *
 * Each allocation is a whole number of 4 KiB pages and is tracked: the
 * window records which pages are in use, and each live allocation has a
 * record (a kheap block) naming its base, size and owner.  An allocation
 * is released exactly once -- by procmem_free() (Mfree), by
 * procmem_free_owned() (process teardown), or by the caller's
 * failure path -- and a second release is refused and counted, never
 * applied.  These blocks are user memory: they are never kheap blocks, and
 * kfree() rejects them.
 *
 * procmem_alloc() returns NULL, with no side effect, when the
 * window has no free run of pages or the tracking record cannot be
 * allocated.
 */
#define PROCMEM_ZERO    0x0001  /* fill with zeros before returning; without
                                 * it the pages hold whatever a previous
                                 * owner left behind */

void *procmem_alloc(ULONG bytes, UWORD flags);
BOOL procmem_free(void *p);
/* Attach one retained identity's no-I/O/no-reentry finalizer to an allocation.
 * It runs only after actual release, including deferred pinned reclamation.
 * Failure transfers nothing; neither the reusable base nor owner is the token. */
BOOL procmem_on_free(void *base, void (*notify)(void *), void *token);
/* Gives the pages after the first `bytes` (whole pages, at least one) of a live
 * allocation back to the window.  The caller has unmapped them from every
 * address space (aspace_shrink_procmem()) first.  FALSE if p is no allocation. */
BOOL procmem_shrink(void *p, ULONG bytes);
/* The size of the largest run of free pages, in bytes */
ULONG procmem_largest_free(void);

/* Size in bytes (a whole number of pages) of the live allocation whose
 * base is exactly p; 0 if p is not the base of one. */
ULONG procmem_size(const void *p);

/* Identity of the live allocation whose base is exactly p: a number never
 * given to any other allocation, even one later placed at the same address.
 * 0 if p is not the base of one.  Lets a holder of an address tell "still my
 * block" from "someone else's block that reused the space". */
UQUAD procmem_gen(const void *p);

/* Internal allocation ownership, distinct from resident mapping pins. A token
 * is move-only; copies are non-owning and cannot release a later ticket. The
 * owner_identity reference is prepared/retained by the canonical owner before
 * acquire. Success transfers that reference; failure transfers nothing.
 * release returns it exactly once for destruction OUTSIDE all leaf exclusion.
 * No allocation, callback or final release occurs in the publication interval.
 * These operations require cooperative owner serialization (not SMP safe). */
typedef struct procmem_hold {
    VADDR base;
    UQUAD allocation, ticket;
} PROCMEM_HOLD;
typedef struct {
    VADDR offset, bytes;
    UWORD rights;
    UQUAD owner_number;
    void *owner_identity; /* borrowed while the authenticated hold stays owned */
} PROCMEM_HOLD_INFO;
BOOL procmem_hold_acquire(const void *base, UQUAD allocation,
        const void *expected_owner, VADDR offset, VADDR bytes, UWORD rights,
        UQUAD owner_number, void *owner_identity, PROCMEM_HOLD *result);
#if CONF_WITH_SHARED_VM_PEXEC || CONF_WITH_PRIVATE_CLONE
BOOL procmem_hold_lifetime(const void *base,UQUAD allocation,const void *expected_owner,
        UQUAD owner_number,void *owner_identity,PROCMEM_HOLD *result);
#endif
BOOL procmem_hold_info(const PROCMEM_HOLD *hold, PROCMEM_HOLD_INFO *result);
/* An already-owned hold may be duplicated after original PROCESS retirement.
 * The supplied reference must duplicate the same canonical owner identity. */
BOOL procmem_hold_duplicate(const PROCMEM_HOLD *source, void *owner_identity,
                           PROCMEM_HOLD *result);
BOOL procmem_hold_release(PROCMEM_HOLD *hold, void **owner_identity);
/* Whole-range, non-mutating check before any metadata/leaf/owner change. */
BOOL procmem_mutation_allowed(const void *base, UQUAD allocation,
                             VADDR offset, VADDR bytes);
/* Unstarted-image finalizer only: consume the current owner into an already
 * retained canonical cleanup identity. Not a normal ownership transfer or
 * user grant. Preflight every allocation before any no-fail pair publication;
 * free_owned(cleanup_owner) after resource cleanup, while identity stays owned. */
BOOL procmem_cleanup_allowed(const void *base,UQUAD generation,const void *expected_owner,const void *cleanup_owner);
BOOL procmem_cleanup_transfer(const void *base,UQUAD generation,const void *expected_owner,const void *cleanup_owner);


/*
 * For tests that make memory permanent on purpose (Ptermres): the generation
 * the next allocation will get, and a release of every unpinned allocation
 * with no owner made at or after a generation, so the test can give back what
 * it made resident.  Returns how many blocks it freed.  Nothing else should
 * use this: ownerless memory is permanent by design.
 */
UQUAD procmem_next_gen(void);
ULONG procmem_free_ownerless_since(UQUAD gen);

/* TRUE iff p lies in the window at all (live or not). */
BOOL procmem_contains(const void *p);

/* TRUE iff every page of [va, va + bytes) belongs to a live allocation. */
BOOL procmem_range_live(VADDR va, VADDR bytes);

/*
 * A block mapped into a live address space (aspace_map_procmem()) is
 * pinned: it cannot be released while the mapping exists, because the pages
 * would be handed to a new owner while the old process could still reach
 * them.  procmem_free() returns FALSE for a pinned block and leaves
 * it allocated; procmem_free_owned() schedules pinned blocks for reclamation
 * after their last pin is dropped. Ownership transfer cancels that decision.
 * The address space unpins only after the mapping is inaccessible.
 */
BOOL procmem_pinned(const void *p);
ULONG procmem_pins(const void *p);      /* the pin count itself */
/* Acquire only if every overlapping live reference count can increment. */
BOOL procmem_try_pin(VADDR va,VADDR bytes);
void procmem_pin(VADDR va, VADDR bytes, int delta);   /* +1 / -1 */

/* Physical address backing window address va (which must be inside it). */
PADDR procmem_phys_of(VADDR va);

/*
 * Ownership, mirroring the GEMDOS memory descriptor owner: set_owner()
 * names the process that dies with the block; setting it to NULL makes a
 * block permanent. After owner cleanup a pinned block has no owner and is
 * marked for deferred release; its allocation record carries that decision.
 * free_owned() releases every block owned by `owner`,
 * calling pre_free(base) first for each (so the caller can drop anything
 * keyed by that address, such as a KPROC record).  keep() is Ptermres: the
 * owner's blocks become permanent, and the owner's own block -- the one
 * starting at the address `owner` -- is cut back to keep_bytes (rounded up
 * to whole pages, 0 meaning "all of it") when no live address space maps
 * it; every other owned block is passed to pre_keep(base) first, for the
 * same kind of per-address cleanup.  `owner` is only an identity, never
 * dereferenced.
 */
/* FALSE leaves ownership/reclamation unchanged when a hold excludes transfer.
 * Trusted no-fail callers must preflight before reaching their commit point. */
BOOL procmem_set_owner(const void *p, const void *owner);
const void *procmem_owner(const void *p);   /* NULL: no live owner, or not allocated */
void procmem_free_owned(const void *owner, void (*pre_free)(void *base));
void procmem_keep(const void *owner, ULONG keep_bytes, void (*pre_keep)(void *base));

typedef struct {
    ULONG live_allocs;      /* allocations not yet freed */
    ULONG total_pages;      /* size of the window */
    ULONG free_pages;       /* pages not in any allocation */
    ULONG bad_frees;        /* rejected releases (double/foreign free) */
} PROCMEM_STATS;

void procmem_stats(PROCMEM_STATS *stats);
#if CONF_WITH_PRIVATE_CLONE_TEST
ULONG procmem_test_ownership(UWORD field); /* pure hold/pin/pending record walk */
#endif

/*
 * Address spaces
 * --------------
 * One user-mode process's page tables.  The object owns the root table and
 * every page-table page built under it.  Of the leaf pages it maps, two kinds are
 * distinguished: private pages (aspace_map_private()) are allocated
 * for it, owned by it and freed with it, while borrowed pages -- procmem
 * blocks (aspace_map_procmem(), pinned while mapped) and
 * device/test pages (aspace_map_page()) -- belong to someone else
 * and are never freed with the address space.  Creation and mapping can fail
 * for lack of memory; destruction cannot, and frees each table page and each
 * private page exactly once.
 *
 * The kernel half is shared.  The low half starts with the kernel's own low
 * data, all of it supervisor-only: on x86-64 the system-vector area and the
 * framebuffer (doc/x86_64-address-space.txt, "Kernel low mappings"), on m68k
 * the vectors and system variables (doc/mmu-address-space.txt), because the
 * kernel runs under a process's page tables while it services that process's
 * system calls.  The process window is empty except for what is mapped for the
 * process: its own blocks (user) and the blocks of a child it is launching
 * (borrowed, supervisor-only).
 */
typedef struct aspace ASPACE;     /* defined by the backend */

/* Explicit leaf permissions.  Execution is denied unless PROT_EXEC is given,
 * and the page is reachable from user mode only with PROT_USER. */
#define ASPACE_PROT_WRITE   0x1
#define ASPACE_PROT_EXEC    0x2
#define ASPACE_PROT_USER    0x4

/* The size of a page of a process's memory (the heap is a whole number of them). */
#define USER_PAGE_SIZE VADDR_C(0x1000)

/*
 * The user virtual layout of a process (doc/x86_64-address-space.txt, the
 * same on 32-bit MMUs: doc/mmu-address-space.txt).  Every process has its own
 * page tables, so each can use these same addresses for its own private
 * pages.
 *
 *   0x00000000 - 0x00005fff   null guard / supervisor-only system vectors
 *   0x00006000 - 0x0000ffff   reserved on ARM and x32
 *   0x00006000 - 0x0000ffff   m68k only: private MAP_FIXED_NOREPLACE
 *   0x00010000 - 0x07ffffff   ELF images and explicit private mappings
 *                             (0x00400000 is the default image base)
 *   0x08000000 - 0x0fffffff   reserved system window, including:
 *   0x08000000 - 0x0bffffff   x32 framebuffer alias, supervisor-only
 *   0x0e000000 - 0x0e1fffff   basepage, environment and TPA blocks
 *                             (procmem; shared kernel view)
 *   0x0f000000 - 0x0ffbffff   optional standard ELF interpreter (Kconfig gated)
 *   0x0ffc0000 - 0x0ffc0fff   optional read-only executable callback stubs
 *   0x0ffd0000 - 0x0ffdffff   optional read-only executable x32 AES client
 *   0x0ffe0000 - 0x0ffeffff   optional read-only executable x32 VDI client;
 *                             private pages, outside image/heap windows
 *   0x0fff0000 - 0x0fff0fff   ancestors' basepages, read-only (see below)
 *   0x0fff1000 - 0x0fff1fff   optional ARM/m68k trusted THREAD return bridge
 *   0x10000000 - 0x7effefff   ELF images, mappings and Malloc() memory,
 *                             backed by private pages (see below)
 *   0x7efff000 - 0x7effffff   guard page: neither heap nor stack, never mapped
 *   0x7f000000 - 0x7fffffff   user stack (16 MiB by default), growing down,
 *                             likewise; Psetlimit() can make it bigger, and
 *                             the Malloc() memory then ends lower
 *
 * Everything stays below 0x80000000, so that every address of a process is a
 * positive signed long (the old TOS habits of sign-extending pointers and of
 * returning negative GEMDOS error codes in the same register as addresses).
 * Images reserve their whole segment envelope and USER_IMAGE_SLACK after
 * the last page. Malloc() and Mmap() skip these reservations and each other;
 * ordinary Mmap() placement prefers 16 MiB up to the system window.
 *
 * With CONF_WITH_DEMAND_PAGING the heap and the stack are lazy: Malloc() hands
 * out address space, and a page of it gets its (zeroed) physical page when the
 * process first touches it, in the page fault handler (aspace_fault_in()).  Untouched address space
 * costs nothing, so the sum of what the processes may use is more than there is
 * physical memory (overcommit); the process that touches a page when none is
 * left is terminated, as Pterm(-1).  Without it (a backend that cannot, or the
 * option off), every page is mapped when the memory is handed out, the stack
 * when the process starts.  Malloc(-1) reports the largest free stretch of
 * address space either way, as the TPA size does on the other platforms.
 *
 * The ancestors page holds scrubbed copies of the basepages of the process's
 * launcher, that one's launcher and so on (USER_ANCESTORS levels at
 * most), 256 bytes each, chained through their p_parent fields (the last one's
 * is 0).  The process's own p_parent points at the first.  Every copy's p_env
 * is the process's own environment.
 */
#define USER_ANCESTORS_VA VADDR_C(0x0fff0000)
#define USER_ANCESTORS    16
#define USER_THREAD_RETURN_VA (USER_ANCESTORS_VA + USER_PAGE_SIZE)
#define USER_IMAGE_BASE  VADDR_C(0x00400000)
#define USER_IMAGE_SIZE  VADDR_C(0x00400000)
/* Shared process metadata must not occupy the low RAM an emulator maps.
 * These addresses are supervisor-only except for a process's own blocks. */
#define USER_PROCMEM_BASE VADDR_C(0x0e000000)
#define USER_PROCMEM_SIZE VADDR_C(0x00200000)
#define USER_ALLOC_MIN    VADDR_C(0x00010000)
#define USER_SYSTEM_BASE  VADDR_C(0x08000000)
#define USER_SYSTEM_LIMIT VADDR_C(0x10000000)
/* Zeroed read/write memory mapped right after the last page of a program
 * loaded from a file: where the C startup code of the TOS tradition puts the
 * argv and environ arrays it builds (libcmini's parseargs() uses the space
 * after the bss).  Sized for the worst a ring-3 caller may hand over: an
 * environment of 32766 bytes (bdos/uaccess.c) is at most 16383 strings, each
 * with a 4-byte environ slot (64 KiB), and the command line, its copy and
 * argv add a few hundred bytes. */
#define USER_IMAGE_SLACK VADDR_C(0x00020000)
#define USER_HEAP_BASE   VADDR_C(0x10000000)
/* (the end of the heap with the default stack, a guard page below the stack's
 * first; a process whose stack limit was raised has less) */
#define USER_HEAP_LIMIT  VADDR_C(0x7efff000)
#define USER_STACK_TOP   VADDR_C(0x80000000)
/* the default size of the stack: address space, backed when touched; without
 * demand paging, the pages mapped when the process starts */
#if CONF_WITH_DEMAND_PAGING
#define USER_STACK_SIZE  VADDR_C(0x01000000)
#else
#define USER_STACK_SIZE  VADDR_C(0x00040000)
#endif
#define USER_STACK_MIN   VADDR_C(0x00004000)   /* the least Psetlimit() allows */
#define USER_ALLOC_LIMIT (USER_STACK_TOP - USER_STACK_SIZE - USER_PAGE_SIZE)

ASPACE *aspace_create(void);
#if CONF_WITH_PRIVATE_CLONE
/* Unpublished clone. Source permissions change only after every child resource
 * is prepared. Borrowed RAM is copied; device mappings are unsupported. */
LONG aspace_clone(ASPACE *source, ASPACE **result);
BOOL aspace_logical_protection(const ASPACE *, VADDR, UWORD *);
int aspace_cow_fault(ASPACE *, VADDR, UWORD);
void aspace_cow_collapse(ASPACE *);
ULONG aspace_cow_frames(void);
ULONG aspace_cow_references(void);
void aspace_clone_test_fail_after(ULONG count);
#if CONF_WITH_PRIVATE_CLONE_TEST
void aspace_cow_test_fail_allocation(BOOL fail);
#endif
#endif
void aspace_destroy(ASPACE *as);
/* Makes `as` the address space in use (returns the root that was, for
 * aspace_leave()): the kernel can then address its user pages by their user
 * addresses, as it does under a process's own system calls.  Nothing in the
 * kernel may rely on the previous address space's user half meanwhile. */
ASPACE_ROOT aspace_enter(ASPACE *as);
void aspace_leave(ASPACE_ROOT previous);
ASPACE_ROOT aspace_root(const ASPACE *as);
BOOL aspace_is_current(const ASPACE *as);

/*
 * Maps one 4 KiB page: user virtual address va (page-aligned, and the
 * whole page below USER_VA_LIMIT) to the physical page phys
 * (page-aligned; any physical address the MMU can map).  FALSE if
 * a constraint is violated or table memory ran out; the page is then not
 * mapped.
 */
BOOL aspace_map_page(ASPACE *as, VADDR va, PADDR phys, UWORD prot);

/*
 * Maps [va, va + bytes) -- rounded out to whole pages -- of live procmem
 * allocations at the same addresses.  FALSE if any page is not live, a
 * constraint is violated or memory ran out; pages mapped before the
 * failure stay in the address space and go away with it.
 */
BOOL aspace_map_procmem(ASPACE *as, VADDR va, VADDR bytes, UWORD prot);
#if defined(__m68k__) && CONF_WITH_LEGACY_PEXEC
/* Loader-only logical EXEC addition to already borrowed USER/WRITE procmem.
 * No extra pin/allocation, preserves frame/ownership, checks the entire range
 * before updates. m68k has no hardware NX; granularity is an MMU page. */
BOOL aspace_mark_procmem_text(ASPACE *as, VADDR va, VADDR bytes);
/* Pure exact borrowed-page authentication, followed by allocation-free
 * permission mutation. Caller retains the authenticated allocation R1 hold;
 * mutation checks the whole page-rounded range before revoking leases/stores. */
BOOL aspace_procmem_permission_info(const ASPACE *, const void *base, UQUAD generation,
                                   VADDR page, PADDR *, UWORD *);
BOOL aspace_protect_procmem(ASPACE *, const void *base, UQUAD generation,
                           VADDR address, VADDR bytes, UWORD rights);
#endif

/*
 * The block at va, which `as` mapped (or borrowed) whole, is shrinking to
 * `bytes`: the pages beyond are unmapped from `as` and the record of the
 * pin follows, so that the pin count and the mapping agree with what is left.
 * Call it for every address space that maps the block, then procmem_shrink().
 */
void aspace_shrink_procmem(ASPACE *as, VADDR va, VADDR bytes);

/*
 * Borrowing: maps [va, va + bytes) of live procmem blocks into `as`
 * supervisor-only and writable (pinned), so the kernel can build a child
 * process under this address space during a user-mode Pexec(); aspace_unborrow()
 * takes it away again (and unpins), exactly once per borrow.  See aspace.c.
 */
BOOL aspace_borrow(ASPACE *as, VADDR va, VADDR bytes);
/* Additional exact reference only; translation/permissions must already match.
 * No mapping/lease mutation; ordinary/retired unborrow consumes it once. */
BOOL aspace_duplicate_borrow(ASPACE *as,VADDR va,VADDR bytes);
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST
void aspace_test_borrow_failure(ASPACE *as,LONG after);
LONG aspace_test_borrow_pending(const ASPACE *as);
UQUAD aspace_test_table_hash(const ASPACE *as);
#endif
void aspace_unborrow(ASPACE *as, VADDR va, VADDR bytes);
/* Mark an existing exact pin; no allocation/refcount change or callback. */
BOOL aspace_defer_unborrow(ASPACE *as,VADDR va,VADDR bytes);
void aspace_unborrow_retired(ASPACE *as,VADDR va,VADDR bytes);
/* Re-maps an already borrowed block with other permissions (the user bit
 * included): the block a ring-3 caller is handed. Still released by unborrow. */
BOOL aspace_regrant(ASPACE *as, VADDR va, VADDR bytes, UWORD prot);

/* Number of table pages (the root included) the address space currently owns. */
ULONG aspace_table_pages(const ASPACE *as);
#if CONF_WITH_PRIVATE_CLONE_TEST
ULONG aspace_test_pin_count(const ASPACE *as,BOOL retired_only);
#endif

/*
 * Private memory.  Maps [va, va + bytes) -- va page-aligned, bytes rounded
 * up to whole pages, the whole range below USER_VA_LIMIT -- to fresh,
 * zeroed backing pages that belong to this address space alone: another
 * address space can map the very same virtual addresses to its own pages,
 * and neither sees the other's writes.  The pages are owned by `as` and
 * freed with it, exactly once.  Fails (FALSE, nothing mapped or allocated
 * left behind) if any page of the range is already mapped, a constraint is
 * violated or memory runs out.  "Nothing left behind" means no mapping,
 * backing page or page-table page: the address space's internal bookkeeping
 * vectors may keep extra capacity until it is destroyed.
 */
BOOL aspace_map_private(ASPACE *as, VADDR va, VADDR bytes, UWORD prot);

/* How much aspace_map_private() could map at most, now (rounded down to whole
 * pages): what the backend's physical memory allows after its own reserve and
 * table costs.  Malloc(-1) reports no more than this where memory is not lazy. */
VADDR aspace_mappable_bytes(void);

/*
 * Gives back [va, va + bytes) -- va page-aligned, bytes rounded up to whole
 * pages -- of private memory: unmaps it and frees the backing pages, which
 * must all have come from aspace_map_private() of this address space.
 * FALSE, with nothing changed, if any page of the range is not such a page.
 * The page-table pages that held the mappings stay until the address space
 * is destroyed.
 */
BOOL aspace_unmap_private(ASPACE *as, VADDR va, VADDR bytes);
/* Resident privately owned non-file-cache pages only, for execution holds.
 * Borrowed/procmem pages require another owner and are deliberately excluded. */
BOOL aspace_private_range_ok(const ASPACE *as, VADDR va, VADDR bytes);
#if CONF_WITH_PREEMPTION
/* Resident leaves or exact live procmem pins already owned by this ASPACE,
 * including file-cache references. IRQ lifetime authority does not transfer
 * allocation/cleanup rights, move cache pages or bless bare PD/device aliases. */
BOOL aspace_irq_range_owned(const ASPACE *as,VADDR va,VADDR bytes);
/* Existing exact pin records are the pending cleanup owner; these pure
 * queries neither consume them nor create another retirement registry. */
BOOL aspace_retired_pin_overlap(const ASPACE *,VADDR,VADDR);
BOOL aspace_retired_pin_next(const ASPACE *,VADDR,VADDR *,VADDR *);
#endif

#if ARCH_HAS_DEMAND_PAGING
/*
 * Lazy memory, where the backend can do it (ARCH_HAS_DEMAND_PAGING; the BDOS
 * uses it only with CONF_WITH_DEMAND_PAGING).  aspace_fault_in() backs the
 * page containing `va` with a
 * new zeroed private page, with `prot`, if there is no mapping there yet (TRUE
 * also if there is one already); FALSE if a physical page or a page table
 * could not be had, or the backend's reserve of physical memory would be
 * dipped into (the kernel's own needs come first).  The caller has decided
 * that the address belongs to a lazy area.  aspace_release_lazy() is
 * aspace_unmap_private() for such an area: pages never touched are
 * simply not there, and are skipped; FALSE, with nothing changed, if a page
 * that is there is not one of its private pages.
 */
BOOL aspace_fault_in(ASPACE *as, VADDR va, UWORD prot);
/* Pure whole-range ownership/barrier check; no leaf or metadata mutation. */
BOOL aspace_release_lazy_allowed(const ASPACE *as, VADDR va, VADDR bytes);
/* Pure backend leaf-ownership check for pending retirement. This skips the
 * ordinary mutation barrier but grants no authority to perform a release. */
BOOL aspace_release_lazy_retired_allowed(const ASPACE *as, VADDR va, VADDR bytes);
BOOL aspace_release_lazy(ASPACE *as, VADDR va, VADDR bytes);
/* Existing KASPACE retirement owner only; exact range/kind authenticated at
 * the bounded leaf commit, before any pin-release callback can reenter. */
BOOL aspace_release_lazy_retired(ASPACE *as,VADDR va,VADDR bytes);
#endif

/*
 * Hands private pages from one address space to another: [va, va + bytes) of
 * `from` (every page must be one of its private pages) is mapped at the same
 * addresses in `to` with `prot`, and unmapped in `from`, the pages themselves
 * staying allocated and now owned by `to`.  FALSE, with nothing changed, if
 * a page is not private to `from`, the range is mapped in `to` already or
 * memory ran out.
 */
BOOL aspace_move_private(ASPACE *from, ASPACE *to,
                                VADDR va, VADDR bytes, UWORD prot);

/*
 * Changes the permissions of private pages [va, va + bytes) of `as` (the
 * page and its ownership stay).  FALSE, with nothing changed, if a page is
 * not one of its private pages.
 */
BOOL aspace_protect_private(ASPACE *as, VADDR va, VADDR bytes, UWORD prot);
/* Same ownership/atomicity checks, but absent pages are skipped. The caller
 * owns and validates the lazy reservation and records its future permissions.
 * Never allocates physical backing or page tables. */
BOOL aspace_protect_lazy(ASPACE *as, VADDR va, VADDR bytes, UWORD prot);
#if CONF_WITH_MMAP
struct file_backing;
BOOL aspace_file_cow(const ASPACE *as, VADDR va);
int aspace_fault_file(ASPACE *as, VADDR va, struct file_backing *backing, ULONG offset,
                        UWORD prot, BOOL write);
/* Maps a provider-owned page, keeping the global zero page read-only. */
int aspace_fault_shared(ASPACE *, VADDR, PADDR, UWORD prot);
#if CONF_WITH_CDIS_SURFACES
BOOL aspace_collect_shared(ASPACE *, VADDR, PADDR);
#if CONF_WITH_CUIS
VADDR aspace_sample_shared_page(ASPACE *, VADDR);
#endif
#if ARCH_ARM
int aspace_handle_watched_write(ASPACE *, VADDR, UWORD);
#endif
#endif
/* Diagnostic counters: live pages/PTEs and cross-root cache attachments. */
ULONG aspace_file_cross_shares(void);
ULONG aspace_file_pages(void);
ULONG aspace_file_references(void);
#endif

/*
 * Software walk of the address space's own page tables, through the physical
 * direct map (so it works for any address space, loaded or not, and can
 * never fault).  Reports the physical page va maps to and the effective
 * permissions -- the AND of every level, as the MMU computes them.  FALSE if
 * va is not mapped.  A kernel-half address reports prot without
 * ASPACE_PROT_USER: supervisor-only mappings are visible to the walk but not
 * to user mode.
 */
BOOL aspace_translate(const ASPACE *as, VADDR va, PADDR *phys, UWORD *prot);

/*
 * True iff every page of [va, va + bytes) is mapped in this address space,
 * reachable from user mode and -- if `write` -- writable.  This, not a numeric
 * address range, is what makes a user pointer valid for this process.
 */
BOOL aspace_user_range_ok(const ASPACE *as, VADDR va, VADDR bytes, BOOL write);

/*
 * Kernel copies to and from a process's memory through the direct map, after
 * the same check; they work whichever address space is loaded and cannot
 * fault.  FALSE, with nothing copied, if the range is not valid or any page
 * of it is not RAM the physical allocator owns (a device or bogus physical
 * page mapped with aspace_map_page() is valid for user mode but has no
 * safe direct-map alias; it needs a separate access mechanism).
 */
BOOL aspace_copy_from_user(const ASPACE *as, void *dst, VADDR va, ULONG bytes);
/* No-fault/no-write preflight, including direct-map RAM safety. A sealed
 * mapping lease must protect this result until the corresponding copy. */
BOOL aspace_copy_to_user_ok(const ASPACE *as, VADDR va, ULONG bytes);
/* Prepublication only: one resident RAM page, return borrowed kernel alias.
 * A sealed lease/hold must preserve its identity through the final store. */
void *aspace_user_write_alias(const ASPACE *as, VADDR va, ULONG bytes);
BOOL aspace_copy_to_user(const ASPACE *as, VADDR va, const void *src, ULONG bytes);

/*
 * aspace_map_private() of the pages covering [va, va + memsz) -- va
 * need not be page-aligned -- with the first filesz bytes at va then filled
 * from src, whatever the permissions (a read-only text segment included);
 * everything else stays zero.  filesz > memsz is refused.  Same
 * all-or-nothing contract as map_private().
 */
BOOL aspace_load_private(ASPACE *as, VADDR va, VADDR memsz,
                                UWORD prot, const void *src, ULONG filesz);

/*
 * Per-process kernel stacks: the stack a user-mode process's system calls run
 * on (the system-call entry switches to it), so that a process suspended
 * inside a call -- Pexec() of a child -- keeps its frames while the child
 * makes calls of its own.  kstack_alloc() returns the physical base
 * (0 if memory ran out) and the initial stack pointer, a kernel address; the
 * stack is freed with kstack_free(), never while it is still in use.
 */
PADDR kstack_alloc(uintptr_t *top);
void kstack_free(PADDR phys);
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
ULONG kstack_test_live(void); /* allocated and not yet freed, for native leak tests */
#endif
#if CONF_WITH_SAVED_RETURN || CONF_WITH_EXEC_REPLACE
BOOL kstack_contains(PADDR phys, uintptr_t address);
#endif

/* Private backing pages the address space owns (diagnostics, tests). */
ULONG aspace_private_pages(const ASPACE *as);

#endif /* CONF_WITH_PROCMEM */

#endif /* PROCMEM_H */
