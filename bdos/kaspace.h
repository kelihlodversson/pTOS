/* Independent ownership of an architecture address-space backend. */
#ifndef KASPACE_H
#define KASPACE_H

#include "portab.h"
#include <aspace_types.h>
struct aspace;
typedef struct kaspace KASPACE;
typedef struct kaspace_lease KASPACE_LEASE;
/* An in-flight user-copy fence retains storage and excludes unmap/protection
 * changes. It grants no backing/USER access by itself; checked uaccess must
 * materialize through the ordinary owner and validate resident rights. */
LONG kaspace_copy_begin(KASPACE *,VADDR,VADDR,BOOL,KASPACE_LEASE **);
BOOL kaspace_copy_valid(const KASPACE_LEASE *);
/* Keep the address mapped after a checked read, while allowing another
 * thread to split its COW backing. The lease is no longer a copy permit. */
BOOL kaspace_copy_hold_mapping(KASPACE_LEASE *);
#if CONF_WITH_PREEMPTION
/* Reserve ordinary lease storage before publication. Activation/parking only
 * link/unlink this same ledger record, with no allocation, destruction or user
 * access. The executing KTHREAD already retains the root until its off-stack
 * execution reclaimer returns; IRQ slots borrow that existing reference. */
LONG kaspace_irq_reserve(KASPACE_LEASE **);
BOOL kaspace_irq_activate(KASPACE_LEASE *,KASPACE *,VADDR,UWORD);
BOOL kaspace_irq_park(KASPACE_LEASE *); /* TRUE if an active view was removed */
/* Off-IRQ safe context only, outside owner exclusion; caller retains space. */
void kaspace_reap_deferred(KASPACE *);
#endif
typedef struct kaspace_scope KASPACE_SCOPE;
typedef struct kaspace_member KASPACE_MEMBER;
/* PROCESS lifetime membership, separate from root references and R2 holds.
 * A member owns all current/future ordinary reservations in its scope. Only
 * trusted construction uses these; identities are canonical, never raw PDs.
 * Prepared membership owns its root and must be moved or released once. */
LONG kaspace_member_new(KASPACE *space,UQUAD number,void *identity,KASPACE_MEMBER **result);
LONG kaspace_member_add_scope(KASPACE *space,UQUAD number,void *identity,
                              KASPACE_MEMBER **members,KASPACE_SCOPE **scope);
LONG kaspace_member_inherit(const KASPACE_MEMBER *source,UQUAD number,void *identity,
                           KASPACE_MEMBER **result);
BOOL kaspace_member_selects(const KASPACE_MEMBER *,const KASPACE_SCOPE *);
KASPACE_SCOPE *kaspace_member_scope(const KASPACE_MEMBER *member); /* borrowed */
BOOL kaspace_member_matches(const KASPACE_MEMBER *member,const KASPACE *space,
                            UQUAD number,const void *identity);
/* Only an unpublished private clone may bind its copied, unowned metadata. */
void kaspace_member_claim_private(KASPACE_MEMBER *member);
void kaspace_member_release(KASPACE_MEMBER **members);
/* Serialize canonical metadata over backend/file callbacks. Nested mutation
 * is rejected; releases may detach claims but reaping waits until end. Caller
 * owns a root reference and defers cancellation through the entire transfer. */
BOOL kaspace_mutation_begin(KASPACE *space);
void kaspace_mutation_end(KASPACE *space);
BOOL kaspace_mutation_busy(const KASPACE *space);
BOOL kaspace_mutation_reentrant(const KASPACE *space);
/* Lifetime-only claims; no permission or cached physical access is conveyed.
 * mmap subranges are split before publication; heap claims cover one complete
 * allocation. Tokens authenticate birth and canonical PROCESS identity. */
typedef struct { UQUAD ticket; } KASPACE_ATTACHMENT;
/* Private-source admission checks canonical associations, not root refcounts. */
BOOL kaspace_private_source_owned(const KASPACE *,UQUAD,const void *);
BOOL kaspace_mapping_owned(KASPACE *,UQUAD,void *,UQUAD,VADDR,VADDR);
LONG kaspace_attachment_acquire(KASPACE *,UQUAD,VADDR,VADDR,UQUAD,void *,
                                UQUAD,void *,KASPACE_ATTACHMENT *);
LONG kaspace_attachment_duplicate(const KASPACE_ATTACHMENT *,UQUAD,void *,
                                  UQUAD,void *,KASPACE_ATTACHMENT *);
BOOL kaspace_attachment_release(KASPACE_ATTACHMENT *,UQUAD,void *);
/* A PROCESS owns all its claims in its active/construction space. Abort and
 * final disposal consume those claims without another mapping registry. */
void kaspace_attachment_release_owner(KASPACE *,UQUAD,void *);
LONG kaspace_attachment_inherit(KASPACE *,UQUAD,void *,UQUAD,void *);
BOOL kaspace_mapping_same_owners(KASPACE *,UQUAD,VADDR,VADDR,VADDR,VADDR);
#if CONF_WITH_MMAP
void kaspace_mmap_coalesce(KASPACE *space);
#endif
/* Startup leases require resident mappings and retain the containing ASPACE.
 * Preparation leases are revocable: ANY overlapping mapping/permission change
 * permanently invalidates them, including same-address/same-permission remaps.
 * No translation snapshot or wrapping generation counter can revive a lease.
 * All calls/mutations are serialized in cooperative process context. */
LONG kaspace_lease_acquire(KASPACE *space, VADDR address, VADDR bytes,
                          UWORD access, KASPACE_LEASE **result);
BOOL kaspace_lease_valid(const KASPACE_LEASE *lease);
/* Atomic, allocation-free group seal. Failure changes none of the leases.
 * Success excludes overlapping mutations until release. This short critical
 * section MUST NOT yield, invoke callbacks, or enter user mode. Future running
 * stack retention requires a separate execution-lifetime policy (#892/#893). */
BOOL kaspace_lease_seal(KASPACE_LEASE *const *leases, UWORD count);
void kaspace_lease_release(KASPACE_LEASE **lease);
/* Durable private-mapping hold, distinct from the short sealed publication
 * window. May survive yields/user execution. Rejects borrowed and file pages;
 * anonymous COW may change frames while retaining this logical VA hold.
 * The caller must release from a safe context after execution cannot resume. */
BOOL kaspace_lease_hold_private(KASPACE_LEASE *lease);
/* User stacks must lie in ordinary heap or anonymous mmap reservations, never
 * loader staging/borrowed basepages. Acquisition never backs lazy/COW pages. */
LONG kaspace_stack_hold_acquire(KASPACE *space, VADDR address, VADDR bytes,
                               KASPACE_LEASE **result);
KASPACE *kaspace_stack_hold_space(const KASPACE_LEASE *hold); /* borrowed */
#if CONF_WITH_USER_CALLBACKS
/* Exact half-open range within a live stack hold. */
BOOL kaspace_stack_hold_bounds(const KASPACE_LEASE *hold, VADDR *bottom, VADDR *top);
#endif
/* Backend mutation barrier, called BEFORE changing leaves or lazy metadata.
 * FALSE means a sealed lease or durable hold rejects it, nothing revoked.
 * TRUE revokes overlapping preparation leases even if the mutation later fails.
 * Inputs are rounded out to pages. Backend lifetime is retained by each lease. */
/* Pure admission check for a whole multi-root mutation; never revokes. */
BOOL kaspace_mapping_can_resize(const struct aspace *, VADDR, VADDR, const KASPACE_LEASE *);
BOOL kaspace_mapping_can_change(const struct aspace *backend, VADDR address, VADDR bytes);
/* Pure first busy interval within [from,to), clipped to that gap. Includes
 * durable/sealed views and pending retirement fences in the existing ledger. */
BOOL kaspace_next_held(const KASPACE *space,VADDR from,VADDR to,VADDR *first,VADDR *end);

BOOL kaspace_mapping_change(struct aspace *backend, VADDR address, VADDR bytes);
/* Loader-only, synchronous no-yield permission preparation. Abort only after
 * releasing all new startup/region holds. Existing lease pointers cannot be
 * released/reentered during the transaction. Never an IRQ/SMP primitive. */
typedef struct kaspace_permission_transaction KASPACE_PERMISSION_TRANSACTION;
typedef struct { VADDR address,bytes; UWORD rights; } KASPACE_PROTECTION;
LONG kaspace_permission_prepare(KASPACE *,const KASPACE_PROTECTION *,UWORD,
                               KASPACE_PERMISSION_TRANSACTION **);
/* PRG borrowed-text variant; unsupported backends return EINVFN. The live
 * R1 token must cover every rounded page with USER backing rights and remain
 * owned until finish. Its nonowning journal copy never releases the token.
 * Changes mapping rights only; no raw allocation ownership or pin changes. */
struct procmem_hold;
LONG kaspace_permission_prepare_procmem(KASPACE *,const struct procmem_hold *,
        const KASPACE_PROTECTION *,UWORD,KASPACE_PERMISSION_TRANSACTION **);
void kaspace_permission_finish(KASPACE_PERMISSION_TRANSACTION **,BOOL commit);

/* Logical reservation-preserving lazy/file backing only. This cannot authorize
 * arbitrary remap, unmap or permission changes, nor bypass sealed aliases. */
BOOL kaspace_materialization_change(struct aspace *backend, VADDR address,
                                   VADDR bytes, UWORD logical_rights);

#if CONF_WITH_PRIVATE_CLONE
/* Physical COW preserves logical VA/rights and durable stack holds. Reject
 * preparation/sealed leases that may retain a cached physical write alias. */
BOOL kaspace_cow_change(struct aspace *backend, VADDR address, VADDR bytes);
#endif
/* Ordinary Malloc reservations only. Loader image staging and loans remain
 * separately owned by KPROC and never put borrowed PDs in this table. */
typedef struct {
    VADDR va;
    ULONG pages;
    UQUAD reservation; /* immutable birth identity; not a physical frame */
    UWORD flags; /* zero for ordinary allocations */
    KASPACE_SCOPE *scope; /* lifetime claim set, not a mutation/access grant */
} KASPACE_HEAP_BLOCK;
#define KASPACE_HEAP_GUARD 1U
#define KASPACE_HEAP_RETIRED 2U /* exact birth remains until final holder exits */
typedef struct {
    KASPACE_HEAP_BLOCK *blocks;
    ULONG count, capacity;
} KASPACE_HEAP;
KASPACE_HEAP *kaspace_heap(KASPACE *space);
BOOL kaspace_heap_contains(KASPACE *space, UQUAD address);
BOOL kaspace_heap_protection(KASPACE *,UQUAD address,UWORD *rights);
/* -1: not reserved; otherwise the usual demand-fault result. */
int kaspace_heap_demand_page(KASPACE *space, UQUAD address, UWORD access);
#if CONF_WITH_MMAP
#include "page_reclaim.h"
#if CONF_WITH_CDIS_SURFACES
BOOL kaspace_collect_shared_page(const void *identity, ULONG offset, PADDR physical);
#if CONF_WITH_CUIS
void kaspace_sample_shared(ULONG budget);
#endif
#endif
/* Remove translations covering the requested file bytes. A supplied page
 * restricts the change to shared aliases of that particular physical page.
 * A fault may replace its own zero translation after publishing the page. */
BOOL kaspace_file_revoke(const void *identity, ULONG from, ULONG to,
                         BUFFER_SHARED_PAGE *page, const struct aspace *except, VADDR at);
/* Does the user buffer include a shared alias of the given file range? */
BOOL kaspace_file_overlaps(const KASPACE *space, const void *identity, ULONG from, ULONG to,
                          VADDR address, ULONG bytes);
#include "fileback.h"
typedef struct mmap_region {
    ULONG address, length;
    UWORD prot;
#if ARCH_M68K
    UQUAD block_id, block_parent;
    ULONG block_base, block_end; /* GEMDOS allocation view; end is authoritative in first fragment */
#endif
    FILE_BACKING *backing;
    ULONG offset;
    UQUAD reservation; /* split fragments preserve this original identity */
    KASPACE_SCOPE *scope;
    BOOL image;        /* kernel-loaded image mapping, not user allocation */
    struct mmap_region *next;
} MMAP_REGION;
#if CONF_WITH_CUIS && CONF_WITH_CDIS_SURFACES
void kaspace_mmap_adjust_scan(MMAP_REGION *removed, MMAP_REGION *survivor);
#else
#define kaspace_mmap_adjust_scan(removed, survivor) ((void)0)
#endif
typedef struct {
    MMAP_REGION *regions;
    UQUAD bytes;
    UQUAD image_bytes; /* the image part of bytes, excluded from allocation use */
} KASPACE_MMAP;
/* Borrowed metadata, valid only while holding the containing space. */
KASPACE_MMAP *kaspace_mmap(KASPACE *space);
/* Trusted loader insertion of one private image mapping into a construction
 * space (#1102): page-aligned, non-overlapping, canonical reservation and
 * retained file backing; NULL backing means an anonymous zero page. The
 * region holds its own backing reference on success. */
LONG kaspace_mmap_insert(KASPACE *space, VADDR address, VADDR bytes, UWORD prot,
                         FILE_BACKING *backing, ULONG offset);
/* Like kaspace_mmap_insert, for ELF image segments (#1102): identical
 * mappings at either boundary are retained. Incompatible or interior
 * overlaps are a malformed image (EPLFMT). */
LONG kaspace_mmap_insert_image(KASPACE *space, VADDR address, VADDR bytes,
                               UWORD prot, FILE_BACKING *backing, ULONG offset);
/* Return the logical protection of a reservation without faulting it in. */
BOOL kaspace_mmap_protection(KASPACE *space, UQUAD address, UWORD *protection);
#if ARCH_M68K
/* Identify an unbound mmap range starting in region, with the space held. */
UQUAD kaspace_unbound_mmap_identity(KASPACE *space, const MMAP_REGION *region, VADDR end);
#endif
/* Shutdown drops file mappings from every live space, including spaces with
 * no remaining process. The registry itself holds no ownership references. */
void kaspace_shutdown_file_mappings(void);
/* Back a reserved mmap page using this space's metadata: -1 if the address
 * is not an mmap reservation, otherwise the normal demand-fault result. */
int kaspace_mmap_fault(KASPACE *space, UQUAD address, UWORD access);
/* Complete mmap fault dispatch: -1 means it is not an mmap reservation. */
int kaspace_mmap_demand_page(KASPACE *space, UQUAD address, UWORD access);
#endif

/* Reservation ownership, including absent/lazy pages. The authoritative
 * ledger is the existing heap/mmap metadata; no page is faulted in. */
typedef struct { UQUAD ticket; } KASPACE_RESERVATION_HOLD;
typedef struct {
    VADDR address, bytes;
    UQUAD identity;
    UWORD rights, flags;
} KASPACE_RESERVATION_INFO;
#define KASPACE_RESERVATION_LAZY 1
#define KASPACE_RESERVATION_CAPTURED 2
#define KASPACE_RESERVATION_INACCESSIBLE 4 /* ownership only, no USER access */
UQUAD kaspace_reservation_next(void); /* 0 on permanent exhaustion */
BOOL kaspace_reservation_info(KASPACE *space, VADDR address, VADDR bytes,
                             KASPACE_RESERVATION_INFO *result);
LONG kaspace_reservation_hold(KASPACE *space, UQUAD identity,
        VADDR address, VADDR bytes, UWORD rights, UQUAD owner_number,
        void *owner_identity, KASPACE_RESERVATION_HOLD *result);
/* Trusted KPROC capture only: descriptor is freshly authenticated against
 * its live image/basepage/environment/stack/staging owner before this call.
 * A copied descriptor is NOT authority; the upper owner revalidates it. */
LONG kaspace_reservation_hold_captured(KASPACE *space,
        const KASPACE_RESERVATION_INFO *description, VADDR address, VADDR bytes,
        UWORD rights, UQUAD owner_number, void *owner_identity,
        KASPACE_RESERVATION_HOLD *result);
BOOL kaspace_retained_lazy_protection(KASPACE *space, VADDR address, UWORD *rights);
/* Borrowed canonical owner; source ticket must stay owned across duplication. */
void *kaspace_reservation_owner(const KASPACE_RESERVATION_HOLD *hold);
LONG kaspace_reservation_duplicate(const KASPACE_RESERVATION_HOLD *source,
        void *owner_identity, KASPACE_RESERVATION_HOLD *result);
BOOL kaspace_reservation_release(KASPACE_RESERVATION_HOLD *hold, void **owner_identity);
/* Stopped/unstarted owner only. Transfer cleanup into an existing blocking
 * reservation lease without allocation; release after its last conflicting
 * owner, outside exclusion. These are not public destructive-mutation bypasses. */
BOOL kaspace_retire_private(KASPACE *space, VADDR address, VADDR bytes);
BOOL kaspace_retire_heap(KASPACE *space, VADDR address, UQUAD birth);
BOOL kaspace_retire_borrow(KASPACE *space, VADDR address, VADDR bytes);
/* Backend-only: requires an exact published, consumed, in-flight retirement
 * owner and no live conflicting holder. Ordinary mutations cannot use this. */
BOOL kaspace_retirement_change(struct aspace *backend,VADDR address,VADDR bytes,BOOL private);


/* backend must be exclusively owned by the caller and not previously adopted.
 * On success transfers ownership; on failure ownership stays with the caller.
 * References may be manipulated only in serialized process context. */
KASPACE *kaspace_adopt(struct aspace *backend);
/* Return another owning reference, or NULL on reference-count exhaustion. */
KASPACE *kaspace_share(KASPACE *space);
/* Borrowed pointer: valid only while the caller holds an owning reference. */
struct aspace *kaspace_backend(const KASPACE *space);
/* Drop one owning reference. The final drop destroys the backend, then
 * releases mapping metadata and its backing references. */
void kaspace_put(KASPACE *space);
/* Test-gated independent backend. Copies ordinary metadata and live captured
 * reservation authority into child-owned canonical records with fresh births.
 * Captured cleanup tickets/fences and borrowed physical aliases are not copied.
 * The constructor must call kaspace_member_claim_private before publication;
 * canonical records retire at final mapping-member loss, independently of reap. */
LONG kaspace_clone(const KASPACE *source, KASPACE **result);
#if CONF_WITH_PRIVATE_CLONE
BOOL kaspace_has_captured_lazy(const KASPACE *source);
#if CONF_WITH_SAVED_RETURN
/* Authenticated independent saved-return startup only. Holds resident private
 * writable leaves in the selected root, without creating lazy authority. */
LONG kaspace_stack_hold_private_copy(KASPACE *, VADDR, VADDR, KASPACE_LEASE **);
#endif
#endif

#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
ULONG kaspace_test_live(void); /* address spaces with at least one owner */
ULONG kaspace_test_references(void);
#endif
#if CONF_WITH_PRIVATE_CLONE_TEST
struct aspace;
void kaspace_test_mapping_snapshot(const struct aspace *,uint32_t *values);
void kaspace_test_fail_mapping_after(UWORD count);
LONG kaspace_test_fail_copy_at(KASPACE *space,VADDR address);
#endif
#if CONF_WITH_X86_64_MEMTEST
/* Fail the next adoption, leaving backend ownership with its caller. */
void kaspace_test_fail_next(void);
/* Fail the Nth lease acquisition before allocation/reference retention. */
void kaspace_test_fail_lease_after(UWORD count);
#endif

#endif
