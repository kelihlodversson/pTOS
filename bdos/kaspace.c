/* Address-space ownership; mapping and cloning remain backend responsibilities. */
#include "emutos.h"
#include "biosext.h"
#include "gemerror.h"
#include "kheap.h"
#include "procmem.h"
#include "string.h"
#include "kaspace.h"
#include "kowner.h"
#include "ksched.h"
#if CONF_WITH_PRIVATE_CLONE_TEST
#include "mapping_lifetime_test.h"
#endif

struct kaspace_scope {
    KASPACE *space; /* borrowed; members/metadata remain inside this root */
    KASPACE_MEMBER *members;
    KASPACE_SCOPE *next;
};
struct kaspace_member {
    KASPACE_SCOPE *scope;
    KASPACE *retiring_space; /* cached before scopes become reapable */
    UQUAD number;
    void *identity; /* borrowed canonical identity; detached before KPROC wipe */
    KASPACE_MEMBER *next, *owner_next;
};
struct kaspace {
    ASPACE *backend;
    ULONG refs;
    KASPACE_HEAP heap;
    KASPACE_LEASE *leases;
    KASPACE_SCOPE *scopes;
    /* Canonical metadata is the no-allocation pending cleanup record. This
     * exact in-flight job uses the existing backend retirement protocol. */
    UQUAD retiring_birth;
    VADDR retiring_address, retiring_bytes;
    BOOL retiring_committed;
#if CONF_WITH_PREEMPTION
    BOOL retiring_pin; /* current job consumes existing backend pin records */
#endif
    BOOL reaping;
    BOOL mutating;
    UQUAD mutation_actor,reap_actor;
#if CONF_WITH_PRIVATE_CLONE_TEST
    UQUAD fail_copy_actor;
    VADDR fail_copy_address;
#endif
    struct kaspace *next;
#if CONF_WITH_MMAP
    KASPACE_MMAP mmap;
#endif
};

static UQUAD lease_ids; /* Non-recycled storage identity; not an owning handle. */
static KASPACE *spaces; /* borrowed registry; serialized with retain/release */

#if CONF_WITH_CUIS && CONF_WITH_CDIS_SURFACES
/* Only one compositor sampling pass runs at a time. Neither cursor owns
 * a root or a mapping. Unlink and merge paths update it before freeing. */
static struct {
    KASPACE *space;
    MMAP_REGION *region;
    VADDR address;
} shared_scan;

static void scan_space(KASPACE *space)
{
    shared_scan.space = space;
    shared_scan.region = space ? space->mmap.regions : NULL;
    shared_scan.address = 0;
}

void kaspace_mmap_adjust_scan(MMAP_REGION *removed, MMAP_REGION *survivor)
{
    if (shared_scan.region == removed)
        shared_scan.region = survivor;
}
#endif
struct kaspace_lease {
    UQUAD identity;
    KASPACE *space; /* owning except IRQ slots borrowed from their executing KTHREAD */
    VADDR first, last; /* inclusive page addresses; no end-address overflow */
    UWORD access;
    BOOL revoked, sealed, held, stack;
#if CONF_WITH_USER_CALLBACKS
    VADDR stack_base, stack_size;
#endif
    BOOL copying; /* temporary user-copy fence, never backing or clone authority */
#if CONF_WITH_PREEMPTION
    BOOL irq_reserved, irq_linked;
#endif
    UQUAD copy_actor;
    UQUAD reservation_ticket, reservation_id, owner_number;
    UQUAD attachment_ticket; /* distinct role; never an R2 hold or access grant */
    VADDR exact_address, exact_bytes;
    void *owner_identity;
    UWORD reservation_rights, reservation_flags;
    BOOL captured, retire_private, retire_running, retire_committed;
    UQUAD retire_heap_birth;
    VADDR retire_address, retire_bytes;
#if CONF_WITH_PRIVATE_CLONE
    /* Canonical copied reservation, not an externally owned source R2 hold.
     * Its lifetime is the existing PROCESS mapping membership; it owns no
     * reference to the root which contains it. */
    BOOL private_snapshot, snapshot_cleanup;
    KASPACE_SCOPE *snapshot_scope;
#endif
    KASPACE_LEASE *next;
};

static void reap_retired(KASPACE *space);
static BOOL scope_live(const KASPACE_SCOPE *scope);
static BOOL snapshot_live(const KASPACE_LEASE *lease)
{
#if CONF_WITH_PRIVATE_CLONE
    if (lease->private_snapshot)
        return !lease->snapshot_scope || scope_live(lease->snapshot_scope);
#else
    UNUSED(lease);
#endif
    return TRUE;
}
static BOOL reservation_lookup(KASPACE *space,VADDR address,VADDR bytes,
                               KASPACE_RESERVATION_INFO *result,BOOL pending);
static BOOL independent_backing_owner(KASPACE *,VADDR,VADDR,UWORD,BOOL);
static BOOL reservation_range_matches(KASPACE *space,UQUAD birth,VADDR address,VADDR bytes,UWORD rights)
{
    VADDR at=address,end=address+bytes;
    while (at<end) {
        KASPACE_RESERVATION_INFO info;
        if (!reservation_lookup(space,at,1,&info,TRUE) || info.identity!=birth ||
            (info.flags&KASPACE_RESERVATION_CAPTURED) || info.rights!=rights) return FALSE;
        at=info.address+info.bytes;
    }
    return TRUE;
}
static BOOL mapping_live(KASPACE *space,KASPACE_SCOPE *scope,UQUAD birth,VADDR address,VADDR bytes)
{
    KASPACE_LEASE *lease;
    if (scope_live(scope)) return TRUE;
    for (lease=space->leases;lease;lease=lease->next)
        if (lease->attachment_ticket && lease->reservation_id==birth && !lease->revoked &&
            address>=lease->exact_address && address-lease->exact_address<lease->exact_bytes &&
            bytes<=lease->exact_bytes-(address-lease->exact_address)) return TRUE;
    return FALSE;
}
static BOOL pending_overlap(KASPACE *space,VADDR address,VADDR bytes)
{
    ULONG i;
    for (i=0;i<space->heap.count;i++) {
        KASPACE_HEAP_BLOCK *block=&space->heap.blocks[i];
        if (!mapping_live(space,block->scope,block->reservation,block->va,(VADDR)block->pages*USER_PAGE_SIZE) &&
            address<block->va+(VADDR)block->pages*USER_PAGE_SIZE &&
            block->va<address+bytes) return TRUE;
    }
#if CONF_WITH_MMAP
    {
        MMAP_REGION *region;
        for (region=space->mmap.regions;region;region=region->next)
            if (!mapping_live(space,region->scope,region->reservation,region->address,region->length) &&
                address<(UQUAD)region->address+region->length &&
                region->address<address+bytes) return TRUE;
    }
#endif
#if CONF_WITH_PRIVATE_CLONE
    {
        KASPACE_LEASE *lease;
        for (lease=space->leases;lease;lease=lease->next)
            if (lease->private_snapshot && !snapshot_live(lease) &&
                address<lease->last+USER_PAGE_SIZE && lease->first<address+bytes) return TRUE;
    }
#endif
    return FALSE;
}

static BOOL scope_live(const KASPACE_SCOPE *scope)
{ return !scope || scope->members; } /* NULL: legacy root-owned metadata */

static UQUAD mapping_actor(void)
{
    return ksched_context_id(); /* current continuation, no retain or checkpoint */
}
BOOL kaspace_mutation_busy(const KASPACE *space)
{ return !space || space->mutating || space->reaping; }
BOOL kaspace_mutation_reentrant(const KASPACE *space)
{
    UQUAD actor=mapping_actor();
    return space && ((space->mutating && space->mutation_actor==actor) ||
                     (space->reaping && space->reap_actor==actor));
}
static BOOL kaspace_mutation_begin_owned(KASPACE *space)
{
    if (kaspace_mutation_busy(space)) return FALSE;
    space->mutating=TRUE;space->mutation_actor=mapping_actor();
    return TRUE;
}
BOOL kaspace_mutation_begin(KASPACE *space)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_MAPPING);
    BOOL result=kaspace_mutation_begin_owned(space);
    kowner_leave(&owner_guard);
    return result;
}
void kaspace_mutation_end(KASPACE *space)
{
    KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_MAPPING);
    if (!space || !space->mutating || space->mutation_actor!=mapping_actor())
        panic("mapping mutation owner changed");
    space->mutating=FALSE;space->mutation_actor=0;
    kowner_leave(&guard);
#if CONF_WITH_MMAP
    kaspace_mmap_coalesce(space);
#endif
    reap_retired(space);
}

#if CONF_WITH_PRIVATE_CLONE_TEST
static UWORD fail_mapping_after;
void kaspace_test_fail_mapping_after(UWORD count) { fail_mapping_after=count; }
static void *mapping_alloc(ULONG bytes)
{
    if (fail_mapping_after && !--fail_mapping_after) return NULL;
    return kalloc(bytes);
}
#else
#define mapping_alloc(bytes) kalloc(bytes)
#endif

static LONG member_new(KASPACE *space,UQUAD number,void *identity,KASPACE_MEMBER **result,
                        BOOL mapping_mutation)
{
    KASPACE_SCOPE *scope;
    KASPACE_MEMBER *member;
    if (!space || !number || !identity || !result || *result) return EINVAL;
    if (space->reaping || (space->mutating && !mapping_mutation)) return EACCDN;
    scope=mapping_alloc(sizeof(*scope));
    if (!scope) return ENSMEM;
    member=mapping_alloc(sizeof(*member));
    if (!member) { kfree(scope);return ENSMEM; }
    if (!kaspace_share(space)) { kfree(member);kfree(scope);return ENSMEM; }
    scope->space=space;scope->members=member;scope->next=space->scopes;
    member->scope=scope;member->number=number;member->identity=identity;
    member->next=member->owner_next=NULL;
    space->scopes=scope;
    *result=member;
    return E_OK;
}

LONG kaspace_member_new(KASPACE *space,UQUAD number,void *identity,KASPACE_MEMBER **result)
{ return member_new(space,number,identity,result,FALSE); }

LONG kaspace_member_add_scope(KASPACE *space,UQUAD number,void *identity,
                              KASPACE_MEMBER **members,KASPACE_SCOPE **scope)
{
    KASPACE_MEMBER *member=NULL;
    LONG error;
    if (!space || !space->mutating || space->mutation_actor!=mapping_actor() ||
        !members || !kaspace_member_matches(*members,space,number,identity) ||
        !scope || *scope) return EACCDN;
    error=member_new(space,number,identity,&member,TRUE);
    if (!error) {
        member->owner_next=*members;
        *members=member;
        *scope=member->scope;
    }
    return error;
}

LONG kaspace_member_inherit(const KASPACE_MEMBER *source,UQUAD number,void *identity,
                           KASPACE_MEMBER **result)
{
    KASPACE_MEMBER *prepared=NULL,*copy,**tail=&prepared;
    const KASPACE_MEMBER *at;
    if (!source || !number || !identity || !result || *result) return EINVAL;
    for (at=source;at;at=at->owner_next) {
        if (!at->identity || !at->number || !at->scope->members ||
            at->scope->space->mutating || at->scope->space->reaping) goto denied;
        copy=mapping_alloc(sizeof(*copy));
        if (!copy) goto failed;
        if (!kaspace_share(at->scope->space)) { kfree(copy);goto failed; }
        copy->scope=at->scope;copy->number=number;copy->identity=identity;
        copy->next=at->scope->members;at->scope->members=copy;
        copy->owner_next=NULL;*tail=copy;tail=&copy->owner_next;
    }
    *result=prepared;
    return E_OK;
denied:
    kaspace_member_release(&prepared);
    return EACCDN;
failed:
    kaspace_member_release(&prepared);
    return ENSMEM;
}

KASPACE_SCOPE *kaspace_member_scope(const KASPACE_MEMBER *member)
{ return member && member->identity && member->number ? member->scope : NULL; }

BOOL kaspace_member_selects(const KASPACE_MEMBER *member,const KASPACE_SCOPE *scope)
{
    for (;member;member=member->owner_next)
        if (member->scope==scope) return TRUE;
    return FALSE;
}

BOOL kaspace_member_matches(const KASPACE_MEMBER *member,const KASPACE *space,
                            UQUAD number,const void *identity)
{
    const KASPACE_MEMBER *at;
    if (!member || !space || !number || !identity) return FALSE;
    for (at=member;at;at=at->owner_next)
        if (at->scope->space!=space || at->number!=number || at->identity!=identity ||
            !at->scope->members) return FALSE;
    return TRUE;
}

void kaspace_member_claim_private(KASPACE_MEMBER *member)
{
    KASPACE *space;
    KASPACE_SCOPE *general;
    ULONG i;
    if (!member || member->next || member->owner_next) panic("invalid private mapping owner");
    space=member->scope->space;
    general=member->scope;
    for (i=0;i<space->heap.count;i++) {
        if (space->heap.blocks[i].scope) panic("private clone inherited mapping owner");
        space->heap.blocks[i].scope=general;
    }
#if CONF_WITH_PRIVATE_CLONE
    {
        KASPACE_LEASE *lease;
        for (lease=space->leases;lease;lease=lease->next) if (lease->private_snapshot) {
            if (lease->snapshot_scope) panic("private capture inherited mapping owner");
            lease->snapshot_scope=general;
        }
    }
#endif
#if CONF_WITH_MMAP
    {
        MMAP_REGION *region;
        for (region=space->mmap.regions;region;region=region->next) {
            if (region->scope) panic("private clone inherited mmap owner");
            region->scope=general;
        }
    }
#endif
}

void kaspace_member_release(KASPACE_MEMBER **members)
{
    KASPACE_MEMBER *member,*retired,*next,**at;
    KOWNER_GUARD guard;
    if(!members)return;
    kowner_enter(&guard,KOWNER_MAPPING);
    retired=*members;*members=NULL;
    for(member=retired;member;member=member->owner_next) {
        for(at=&member->scope->members;*at && *at!=member;at=&(*at)->next) { }
        if(!*at)panic("mapping membership detached twice");
        *at=member->next;member->identity=NULL;member->number=0;
        member->retiring_space=member->scope->space;
    }
    kowner_leave(&guard);
    for(member=retired;member;member=next) {
        KASPACE *space=member->retiring_space;
        next=member->owner_next;kfree(member);
        reap_retired(space);
        kaspace_put(space);
    }
}

#if CONF_WITH_X86_64_MEMTEST
static UWORD fail_lease_after;
#endif

BOOL kaspace_lease_valid(const KASPACE_LEASE *lease)
{
    VADDR page;
    if (!lease || lease->copying || lease->revoked || lease->attachment_ticket || !snapshot_live(lease)) return FALSE;
    /* A revocable alias cannot become fresh ownership or a publication seal
     * after its mapping owner exits. Already durable execution views retain
     * their protected resident mappings until their own safe release. */
    if (!lease->held && pending_overlap(lease->space,lease->first,
            lease->last-lease->first+USER_PAGE_SIZE)) return FALSE;
    if (lease->reservation_ticket) {
        if (lease->captured) return lease->held;
        return (lease->reservation_rights&lease->access)==lease->access &&
               reservation_range_matches(lease->space,lease->reservation_id,lease->exact_address,
                                          lease->exact_bytes,lease->reservation_rights);
    }
    for (page = lease->first; ; page += USER_PAGE_SIZE) {
        UWORD prot;
        if (!
#if CONF_WITH_PRIVATE_CLONE
            aspace_logical_protection(lease->space->backend, page, &prot)
#else
            aspace_translate(lease->space->backend, page, NULL, &prot)
#endif
            ||
            (prot & lease->access) != lease->access) return FALSE;
        if (page == lease->last) return TRUE;
    }
}

LONG kaspace_lease_acquire(KASPACE *space, VADDR address, VADDR bytes,
                          UWORD access, KASPACE_LEASE **result)
{
    KASPACE_LEASE *lease;
    if (!result || *result || !space || !bytes || address >= USER_VA_LIMIT ||
        bytes > USER_VA_LIMIT - address || !(access & ASPACE_PROT_USER) ||
        (access & ~(ASPACE_PROT_USER | ASPACE_PROT_WRITE | ASPACE_PROT_EXEC))) return EINVAL;
    {
        BOOL denied;
        KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_MAPPING);
        denied=space->mutating || space->reaping || pending_overlap(space,address,bytes);
        kowner_leave(&guard);
        if(denied)return EACCDN;
    }
#if CONF_WITH_X86_64_MEMTEST
    if (fail_lease_after && !--fail_lease_after) return ENSMEM;
#endif
    lease = kalloc(sizeof(*lease));
    if (!lease) return ENSMEM;
    memset(lease,0,sizeof(*lease));
    lease->reservation_ticket = lease->reservation_id = lease->owner_number = 0;
    lease->attachment_ticket=0;
    lease->owner_identity = NULL; lease->exact_address = lease->exact_bytes = 0;
    lease->reservation_rights = lease->reservation_flags = 0; lease->captured = FALSE;
    lease->retire_address=lease->retire_bytes=0; lease->retire_private=lease->retire_running=lease->retire_committed=FALSE;
    lease->retire_heap_birth=0;
#if CONF_WITH_PRIVATE_CLONE
    lease->private_snapshot=lease->snapshot_cleanup=FALSE;lease->snapshot_scope=NULL;
#endif
    lease->space = space;
    lease->first = address & ~(VADDR)(USER_PAGE_SIZE - 1);
    lease->last = (address + bytes - 1) & ~(VADDR)(USER_PAGE_SIZE - 1);
    lease->access = access;
    lease->revoked = lease->sealed = lease->held = lease->stack = FALSE;
    {
        LONG error=E_OK;
        KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_MAPPING);
        if (space->mutating || space->reaping || pending_overlap(space,address,bytes)) error=EACCDN;
        else if (!kaspace_lease_valid(lease)) error=EIMBA;
        else if (lease_ids==~(UQUAD)0 || !kaspace_share(space)) error=ENSMEM;
        else {
            lease->identity=++lease_ids;lease->next=space->leases;
            space->leases=lease;*result=lease;
        }
        kowner_leave(&guard);
        if(error)kfree(lease);
        return error;
    }
}

#if CONF_WITH_PRIVATE_CLONE_TEST
LONG kaspace_test_fail_copy_at(KASPACE *space,VADDR address)
{
    UQUAD actor=mapping_actor();

    if (!space || !actor || !address || address>=USER_VA_LIMIT) return EINVAL;
    space->fail_copy_actor=actor;
    space->fail_copy_address=address;
    return E_OK;
}
#endif

LONG kaspace_copy_begin(KASPACE *space,VADDR address,VADDR bytes,BOOL write,KASPACE_LEASE **out)
{
    KASPACE_LEASE *lease;
    LONG error=E_OK;
    KOWNER_GUARD guard;
    if(!space || !out || *out || !bytes || address>=USER_VA_LIMIT || bytes>USER_VA_LIMIT-address)
        return EINVAL;
#if CONF_WITH_PRIVATE_CLONE_TEST
    /* Only the arming continuation's next write to this address fails. */
    if (write && space->fail_copy_actor && address==space->fail_copy_address &&
        mapping_actor()==space->fail_copy_actor) {
        space->fail_copy_actor=0;
        space->fail_copy_address=0;
        return ENSMEM;
    }
#endif
    lease=kalloc(sizeof(*lease));if(!lease)return ENSMEM;
    memset(lease,0,sizeof(*lease));
    lease->space=space;lease->first=address&~(VADDR)(USER_PAGE_SIZE-1);
    lease->last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
    lease->access=ASPACE_PROT_USER|(write?ASPACE_PROT_WRITE:0);
    lease->copying=TRUE;lease->copy_actor=mapping_actor();
    kowner_enter(&guard,KOWNER_MAPPING);
    if(space->mutating || space->reaping || pending_overlap(space,address,bytes))
        error=EACCDN;
    else if(lease_ids==~(UQUAD)0 || !kaspace_share(space))error=ENSMEM;
    else {
        lease->identity=++lease_ids;lease->next=space->leases;space->leases=lease;
        *out=lease;
    }
    kowner_leave(&guard);
    if(error)kfree(lease);
    return error;
}
BOOL kaspace_copy_valid(const KASPACE_LEASE *lease)
{
    VADDR page;
    BOOL valid=FALSE;
    KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_MAPPING);
    if(lease && lease->copying && !lease->revoked && lease->copy_actor==mapping_actor() &&
       !lease->space->mutating && !lease->space->reaping) {
        valid=TRUE;
        for(page=lease->first;;page+=USER_PAGE_SIZE) {
            UWORD rights;
            if(!aspace_translate(lease->space->backend,page,NULL,&rights) ||
               (rights&lease->access)!=lease->access) { valid=FALSE;break; }
            if(page==lease->last)break;
        }
    }
    kowner_leave(&guard);
    return valid;
}

BOOL kaspace_copy_hold_mapping(KASPACE_LEASE *lease)
{
    KOWNER_GUARD guard;
    BOOL held;

    kowner_enter(&guard,KOWNER_MAPPING);
    held=lease && lease->copying && !lease->revoked &&
         lease->copy_actor==mapping_actor() && lease->access==ASPACE_PROT_USER &&
         !lease->space->mutating && !lease->space->reaping;
    if (held) {
        lease->copying=FALSE;
        lease->copy_actor=0;
        lease->held=TRUE;
    }
    kowner_leave(&guard);
    return held;
}

#if CONF_WITH_PREEMPTION
LONG kaspace_irq_reserve(KASPACE_LEASE **out)
{
    KASPACE_LEASE *lease;
    KOWNER_GUARD guard;
    if (!out || *out) return EINVAL;
    lease=kalloc(sizeof(*lease));
    if (!lease) return ENSMEM;
    memset(lease,0,sizeof(*lease));
    kowner_enter(&guard,KOWNER_MAPPING);
    if (lease_ids==~(UQUAD)0) {
        kowner_leave(&guard);kfree(lease);return ENSMEM;
    }
    lease->identity=++lease_ids;
    lease->irq_reserved=TRUE;
    *out=lease;
    kowner_leave(&guard);
    return E_OK;
}
BOOL kaspace_irq_activate(KASPACE_LEASE *lease,KASPACE *space,VADDR address,UWORD access)
{
    VADDR page=address&~(VADDR)(USER_PAGE_SIZE-1);
    UWORD resident_rights,logical_rights;
    BOOL result=FALSE,retained;
    KOWNER_GUARD guard;
    kowner_enter(&guard,KOWNER_MAPPING);
    retained=lease && lease->irq_reserved && lease->irq_linked && lease->space==space &&
        lease->held && !lease->revoked && page>=lease->first && page<=lease->last &&
        (lease->access&access)==access;
    if (!lease || !lease->irq_reserved || !space ||
        (lease->space && lease->space!=space) || address>=USER_VA_LIMIT ||
        (access!=(ASPACE_PROT_USER|ASPACE_PROT_EXEC) &&
         access!=(ASPACE_PROT_USER|ASPACE_PROT_WRITE)) ||
        (!retained && pending_overlap(space,page,USER_PAGE_SIZE)) ||
        !aspace_translate(space->backend,page,NULL,&resident_rights) ||
        !(resident_rights&ASPACE_PROT_USER) ||
#if CONF_WITH_PRIVATE_CLONE
        !aspace_logical_protection(space->backend,page,&logical_rights) ||
#else
        !aspace_translate(space->backend,page,NULL,&logical_rights) ||
#endif
        (logical_rights&access)!=access ||
        (!retained && !aspace_irq_range_owned(space->backend,page,USER_PAGE_SIZE) &&
         !independent_backing_owner(space,page,USER_PAGE_SIZE,access,TRUE))) goto done;
    /* A mutation owner can be parked at an existing safe checkpoint while
     * this USER peer executes. Its busy flag must not prevent timer departure
     * and starve that owner. Mapping exclusion stabilizes these resident
     * queries; existing commit gates recheck held ranges before changing a
     * leaf. No callback/yield lies between that check and the backend edit.
     * Pending ownership still rejects fresh views above. */
    /* A COW stack may be resident read-only: RTE/RFE/IRETQ does not write
     * user memory. The existing COW path retains its logical write authority. */
    /* The existing KTHREAD owns this root through execution reclamation.
     * Do not acquire new reference rights at the first timer interruption:
     * ordinary failure/conservation observations must remain invariant. */
    lease->space=space;
    lease->first=lease->last=page;lease->access=access;
    lease->revoked=FALSE;lease->held=TRUE;
    lease->stack=(access&ASPACE_PROT_WRITE)!=0;
    if(!lease->irq_linked) {
        lease->next=space->leases;space->leases=lease;lease->irq_linked=TRUE;
    }
    result=TRUE;
done:
    kowner_leave(&guard);
    return result;
}
BOOL kaspace_irq_park(KASPACE_LEASE *lease)
{
    KASPACE_LEASE **link;
    BOOL parked=FALSE;
    KOWNER_GUARD guard;
    kowner_enter(&guard,KOWNER_MAPPING);
    if (lease && lease->irq_reserved && lease->irq_linked) {
        for (link=&lease->space->leases;*link && *link!=lease;link=&(*link)->next) { }
        if (!*link) panic("IRQ lease: missing active owner");
        *link=lease->next;lease->next=NULL;
        lease->irq_linked=FALSE;lease->held=FALSE;lease->stack=FALSE;
        parked=TRUE;
    }
    /* No resource destruction or pending-map reaping on an IRQ tail. */
    kowner_leave(&guard);
    return parked;
}
void kaspace_reap_deferred(KASPACE *space)
{
    kowner_assert_unlocked();
    if(space)reap_retired(space);
}
#endif

static BOOL kaspace_lease_hold_private_owned(KASPACE_LEASE *lease)
{
    if (!kaspace_lease_valid(lease) || lease->held ||
        !aspace_private_range_ok(lease->space->backend, lease->first,
                lease->last - lease->first + USER_PAGE_SIZE)) return FALSE;
    lease->held = TRUE;
    return TRUE;
}
BOOL kaspace_lease_hold_private(KASPACE_LEASE *lease)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_MAPPING);
    BOOL result=kaspace_lease_hold_private_owned(lease);
    kowner_leave(&owner_guard);
    return result;
}

LONG kaspace_stack_hold_acquire(KASPACE *space, VADDR address, VADDR bytes, KASPACE_LEASE **result)
{
    KASPACE_LEASE *lease = NULL;
    VADDR page, last;
    LONG error;
    if (!result || *result || !space || !bytes || address >= USER_VA_LIMIT ||
        bytes > USER_VA_LIMIT - address) return EINVAL;
    last = (address + bytes - 1) & ~(VADDR)(USER_PAGE_SIZE - 1);
    for (page = address & ~(VADDR)(USER_PAGE_SIZE - 1); ; page += USER_PAGE_SIZE) {
        BOOL reserved = kaspace_heap_contains(space, page);
#if CONF_WITH_MMAP
        MMAP_REGION *region;
        for (region = space->mmap.regions; !reserved && region; region = region->next)
            if (mapping_live(space,region->scope,region->reservation,region->address,region->length) &&
                !region->backing && page >= region->address &&
                page < (UQUAD)region->address + region->length &&
                (region->prot & (ASPACE_PROT_USER | ASPACE_PROT_WRITE)) ==
                    (ASPACE_PROT_USER | ASPACE_PROT_WRITE)) reserved = TRUE;
#endif
        if (!reserved) return EACCDN;
        if (page == last) break;
    }
    error = kaspace_lease_acquire(space, address, bytes, ASPACE_PROT_USER | ASPACE_PROT_WRITE, &lease);
    if (error) return error;
    if (!kaspace_lease_hold_private(lease)) { kaspace_lease_release(&lease); return EACCDN; }
    lease->stack = TRUE;
#if CONF_WITH_USER_CALLBACKS
    lease->stack_base = address;
    lease->stack_size = bytes;
#endif
    *result = lease;
    return E_OK;
}

KASPACE *kaspace_stack_hold_space(const KASPACE_LEASE *hold)
{
    return hold && hold->stack && hold->held && kaspace_lease_valid(hold) ? hold->space : NULL;
}

#if CONF_WITH_USER_CALLBACKS
BOOL kaspace_stack_hold_bounds(const KASPACE_LEASE *hold, VADDR *bottom, VADDR *top)
{
    if (!kaspace_stack_hold_space(hold)) return FALSE;
    *bottom = hold->stack_base;
    *top = hold->stack_base + hold->stack_size;
    return TRUE;
}
#endif

#if CONF_WITH_PRIVATE_CLONE && CONF_WITH_SAVED_RETURN
LONG kaspace_stack_hold_private_copy(KASPACE *space,VADDR address,VADDR bytes,KASPACE_LEASE **result)
{
    KASPACE_LEASE *lease=NULL;
    LONG error;
    if (!result || *result) return EINVAL;
    error=kaspace_lease_acquire(space,address,bytes,ASPACE_PROT_USER|ASPACE_PROT_WRITE,&lease);
    if (error) return error;
    if (!kaspace_lease_hold_private(lease)) { kaspace_lease_release(&lease);return EACCDN; }
    lease->stack=TRUE;
#if CONF_WITH_USER_CALLBACKS
    lease->stack_base = address;
    lease->stack_size = bytes;
#endif
    *result=lease;
    return E_OK;
}
#endif

static BOOL kaspace_lease_seal_owned(KASPACE_LEASE *const *leases, UWORD count)
{
    UWORD i;
    if (!leases || !count) return FALSE;
    for (i = 0; i < count; i++) if (!kaspace_lease_valid(leases[i])) return FALSE;
    for (i = 0; i < count; i++) leases[i]->sealed = TRUE;
    return TRUE;
}
BOOL kaspace_lease_seal(KASPACE_LEASE *const *leases, UWORD count)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_MAPPING);
    BOOL result=kaspace_lease_seal_owned(leases,count);
    kowner_leave(&owner_guard);
    return result;
}

static void reap_retired(KASPACE *space);

void kaspace_lease_release(KASPACE_LEASE **handle)
{
    KASPACE_LEASE *lease, **link;
    KASPACE *space;
    if (!handle || !*handle) return;
    lease = *handle; *handle = NULL; space = lease->space;
#if CONF_WITH_PREEMPTION
    if (lease->irq_reserved) {
        kaspace_irq_park(lease);
        kowner_assert_unlocked();
        kfree(lease);
        /* kthread_reap invokes its execution reclaimer before its root put.
         * Replacement instead retains the old root in its existing handoff
         * transaction until these moved slots have retired. */
        if (space) reap_retired(space);
        return;
    }
#endif
    {
        KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_MAPPING);
        for (link = &space->leases; *link && *link != lease; link = &(*link)->next) { }
        if(!*link)panic("mapping lease released after retirement");
        *link = lease->next;
        kowner_leave(&guard);
    }
    kowner_assert_unlocked();
    kfree(lease);
    reap_retired(space); /* this detached lease still owns its root reference */
    kaspace_put(space);
}

BOOL kaspace_next_held(const KASPACE *space,VADDR from,VADDR to,VADDR *first,VADDR *end)
{
    const KASPACE_LEASE *lease;
    VADDR begin=to,limit=from;
    if (!space || !first || !end || from>=to || to>USER_VA_LIMIT) return FALSE;
    for (lease=space->leases;lease;lease=lease->next) {
        VADDR lo,hi;
        if (!lease->held && !lease->sealed) continue;
        lo=lease->first>from?lease->first:from;
        hi=lease->last+USER_PAGE_SIZE<to?lease->last+USER_PAGE_SIZE:to;
        if (lo>=hi) continue;
        if (lo<begin || (lo==begin && hi>limit)) { begin=lo;limit=hi; }
    }
    if (begin>=limit) return FALSE;
    *first=begin;*end=limit;return TRUE;
}

static BOOL kaspace_mapping_can_change_owned(const ASPACE *backend, VADDR address, VADDR bytes, const KASPACE_LEASE *own_stack)
{
    KASPACE *space;
    KASPACE_LEASE *lease;
    VADDR first, last;
    if (!bytes || address >= USER_VA_LIMIT || bytes > USER_VA_LIMIT - address) return FALSE;
    first = address & ~(VADDR)(USER_PAGE_SIZE - 1);
    last = (address + bytes - 1) & ~(VADDR)(USER_PAGE_SIZE - 1);
    for (space = spaces; space && space->backend != backend; space = space->next) { }
    if (!space) return TRUE; /* backend not yet adopted */
#if CONF_WITH_PREEMPTION
    if(aspace_retired_pin_overlap(backend,address,bytes))return FALSE;
#endif
    if (pending_overlap(space,first,last-first+USER_PAGE_SIZE)) return FALSE;
    for (lease = space->leases; lease; lease = lease->next)
        if (lease != own_stack && (lease->copying || lease->sealed || lease->held) && first <= lease->last && lease->first <= last) return FALSE;
    return TRUE;
}
BOOL kaspace_mapping_can_change(const ASPACE *backend, VADDR address, VADDR bytes)
{
    return kaspace_mapping_can_resize(backend, address, bytes, NULL);
}
BOOL kaspace_mapping_can_resize(const ASPACE *backend, VADDR address, VADDR bytes, const KASPACE_LEASE *own_stack)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_MAPPING);
    BOOL result=kaspace_mapping_can_change_owned(backend,address,bytes,own_stack);
    kowner_leave(&owner_guard);
    return result;
}
static BOOL kaspace_mapping_change_owned(ASPACE *backend, VADDR address, VADDR bytes)
{
    KASPACE *space;
    KASPACE_LEASE *lease;
    VADDR first, last;
    if (!kaspace_mapping_can_change(backend,address,bytes)) return FALSE;
    first = address & ~(VADDR)(USER_PAGE_SIZE - 1);
    last = (address + bytes - 1) & ~(VADDR)(USER_PAGE_SIZE - 1);
    for (space = spaces; space && space->backend != backend; space = space->next) { }
    if (!space) return TRUE; /* backend not yet adopted */
    for (lease = space->leases; lease; lease = lease->next)
        if (!lease->attachment_ticket && first <= lease->last && lease->first <= last) lease->revoked = TRUE;
    return TRUE;
}
BOOL kaspace_mapping_change(ASPACE *backend, VADDR address, VADDR bytes)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_MAPPING);
    BOOL result=kaspace_mapping_change_owned(backend,address,bytes);
    kowner_leave(&owner_guard);
    return result;
}
/* Retirement may widen a destruction fence, never an owner's backing
 * authority. Page materialization uses the immutable exact hold, rounded only
 * to the hardware page granularity. A consumed ticket is cleanup ownership. */
static BOOL reservation_backing_contains(const KASPACE_LEASE *lease,
                                         VADDR first, VADDR last)
{
    return snapshot_live(lease) && lease->reservation_ticket && lease->captured && lease->held &&
           !lease->revoked && lease->exact_bytes &&
           first >= (lease->exact_address & ~(VADDR)(USER_PAGE_SIZE-1)) &&
           last <= ((lease->exact_address+lease->exact_bytes-1) &
                    ~(VADDR)(USER_PAGE_SIZE-1));
}

static BOOL independent_backing_owner(KASPACE *space, VADDR address,
                                     VADDR bytes, UWORD rights, BOOL resident)
{
    KASPACE_RESERVATION_INFO info;
    KASPACE_LEASE *lease;
    VADDR first=address&~(VADDR)(USER_PAGE_SIZE-1);
    VADDR last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
    /* Live ordinary metadata owns its backing, including FILE_BACKING for
     * a file mapping. Captured fallback requires its exact live ticket; an
     * immutable captured description alone cannot retain a file backend. */
    if (kaspace_reservation_info(space,address,bytes,&info) &&
        !(info.flags&KASPACE_RESERVATION_CAPTURED) && rights==info.rights) return TRUE;
    for (lease=space->leases;lease;lease=lease->next)
        if (reservation_backing_contains(lease,first,last) &&
            !(lease->reservation_flags&KASPACE_RESERVATION_INACCESSIBLE) &&
            ((resident && (rights&lease->reservation_rights)==rights) ||
             ((lease->reservation_flags&KASPACE_RESERVATION_LAZY) &&
              rights==lease->reservation_rights))) return TRUE;
        else if (lease->reservation_ticket && !lease->captured && lease->held &&
                 !lease->revoked && lease->exact_bytes &&
                 first>=(lease->exact_address&~(VADDR)(USER_PAGE_SIZE-1)) &&
                 last<=((lease->exact_address+lease->exact_bytes-1)&~(VADDR)(USER_PAGE_SIZE-1)) &&
                 rights==lease->reservation_rights &&
                 reservation_range_matches(space,lease->reservation_id,address,bytes,rights)) return TRUE;
        /* A bare private hold authenticated resident anonymous ownership at
         * acquisition and keeps its logical mapping stable across COW. It
         * grants no reservation or absent-page materialization authority. */
        else if (resident && lease->held && !lease->sealed && !lease->revoked &&
#if CONF_WITH_PREEMPTION
                 !lease->irq_reserved && /* a return fence is not a backing owner */
#endif
                 !lease->reservation_ticket && !lease->reservation_id &&
                 !lease->captured && !lease->attachment_ticket &&
                 !lease->exact_bytes && !lease->retire_bytes &&
                 first>=lease->first && last<=lease->last) return TRUE;
    return FALSE;
}

/* Pending canonical metadata retains real backing, but is not fresh ownership
 * or broad fault authority. Only existing exact durable views can use it. */
static BOOL pending_backing_allowed(KASPACE *space,VADDR address,VADDR bytes,UWORD rights)
{
    KASPACE_RESERVATION_INFO pending,live;
    KASPACE_LEASE *lease;
    VADDR first=address&~(VADDR)(USER_PAGE_SIZE-1);
    VADDR last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
    VADDR page;
    if (!pending_overlap(space,first,last-first+USER_PAGE_SIZE)) return TRUE;
    for (page=first;;page+=USER_PAGE_SIZE) {
        BOOL allowed=FALSE;
        if (!reservation_lookup(space,page,USER_PAGE_SIZE,&pending,TRUE) ||
            (kaspace_reservation_info(space,page,USER_PAGE_SIZE,&live) &&
             !(live.flags&KASPACE_RESERVATION_CAPTURED))) allowed=TRUE;
        else for (lease=space->leases;lease;lease=lease->next) {
            if (lease->reservation_ticket && lease->reservation_id==pending.identity &&
                lease->held && !lease->revoked && rights==pending.rights && rights==lease->reservation_rights &&
                page>=(lease->exact_address&~(VADDR)(USER_PAGE_SIZE-1)) &&
                page<=((lease->exact_address+lease->exact_bytes-1)&~(VADDR)(USER_PAGE_SIZE-1)) &&
                (!lease->captured || ((pending.flags&KASPACE_RESERVATION_LAZY) &&
                                      (lease->reservation_flags&KASPACE_RESERVATION_LAZY)))) { allowed=TRUE;break; }
            if (lease->stack && lease->held && !lease->revoked &&
                page>=lease->first && page<=lease->last &&
                rights==(ASPACE_PROT_USER|ASPACE_PROT_WRITE) &&
                (pending.flags&KASPACE_RESERVATION_LAZY)) { allowed=TRUE;break; }
        }
        if (!allowed) return FALSE;
        if (page==last) return TRUE;
    }
}

static BOOL kaspace_materialization_change_owned(ASPACE *backend, VADDR address,
                                   VADDR bytes, UWORD rights)
{
    KASPACE *space;
    KASPACE_LEASE *lease;
    VADDR first, last;
    if (!bytes || address >= USER_VA_LIMIT || bytes > USER_VA_LIMIT-address) return FALSE;
    first = address & ~(VADDR)(USER_PAGE_SIZE-1);
    last = (address+bytes-1) & ~(VADDR)(USER_PAGE_SIZE-1);
    for (space=spaces;space && space->backend!=backend;space=space->next) { }
    if (!space) return TRUE;
    if (!pending_backing_allowed(space,address,bytes,rights)) return FALSE;
    for (lease=space->leases;lease;lease=lease->next) {
        if (lease->attachment_ticket) continue;
        if (first > lease->last || lease->first > last) continue;
        if(lease->copying) {
            if((rights&lease->access)!=lease->access || lease->copy_actor!=mapping_actor())return FALSE;
            continue; /* This operation supplies no materialization authority. */
        }
        if (lease->retire_bytes &&
            !reservation_backing_contains(lease,first,last)) {
            /* This overlap is only a cleanup fence. It supplies no rights,
             * and must not veto a different, independently retained owner. */
            if (!independent_backing_owner(space,address,bytes,rights,FALSE)) return FALSE;
            continue;
        }
        if (lease->reservation_ticket) {
            if (!kaspace_lease_valid(lease) ||
                (lease->reservation_flags&KASPACE_RESERVATION_INACCESSIBLE)) return FALSE;
            if (lease->captured) {
                /* Different authenticated owner views can cover the same
                 * stack page. Validate each immutable witness independently. */
                if (!(lease->reservation_flags&KASPACE_RESERVATION_LAZY) ||
                    rights!=lease->reservation_rights) return FALSE;
            } else if (!reservation_range_matches(space,lease->reservation_id,address,bytes,rights)) return FALSE;
        } else if (lease->sealed || lease->held) return FALSE;
    }
    /* Physical translations can change; unsealed alias snapshots are revoked.
     * Reservation holds retain logical birth/rights, never a physical alias. */
    for (lease=space->leases;lease;lease=lease->next)
        if (!lease->copying && !lease->attachment_ticket && !lease->reservation_ticket && !lease->retire_bytes &&
            first <= lease->last && lease->first <= last)
            lease->revoked=TRUE;
    return TRUE;
}
BOOL kaspace_materialization_change(ASPACE *backend, VADDR address,
                                   VADDR bytes, UWORD rights)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_MAPPING);
    BOOL result=kaspace_materialization_change_owned(backend,address,bytes,rights);
    kowner_leave(&owner_guard);
    return result;
}

#if CONF_WITH_PRIVATE_CLONE
static BOOL kaspace_cow_change_owned(ASPACE *backend, VADDR address, VADDR bytes)
{
    KASPACE *space;
    KASPACE_LEASE *lease;
    VADDR first, last;
    if (!bytes || address >= USER_VA_LIMIT || bytes > USER_VA_LIMIT - address) return FALSE;
    first = address & ~(VADDR)(USER_PAGE_SIZE - 1);
    last = (address + bytes - 1) & ~(VADDR)(USER_PAGE_SIZE - 1);
    for (space = spaces; space && space->backend != backend; space = space->next) { }
    if (!space) return TRUE;
    if (pending_overlap(space,first,last-first+USER_PAGE_SIZE)) {
        KASPACE_RESERVATION_INFO info;
        VADDR page;
        for (page=first;;page+=USER_PAGE_SIZE) {
            if (reservation_lookup(space,page,USER_PAGE_SIZE,&info,TRUE) &&
                !pending_backing_allowed(space,page,USER_PAGE_SIZE,info.rights)) return FALSE;
            if (page==last) break;
        }
    }
    for (lease = space->leases; lease; lease = lease->next)
        if(lease->copying) {
            if(first<=lease->last && lease->first<=last && lease->copy_actor!=mapping_actor())return FALSE;
        }
        else if (!lease->attachment_ticket && first <= lease->last && lease->first <= last && (lease->sealed || !lease->held))
            return FALSE;
        else if (lease->private_snapshot && !snapshot_live(lease) &&
                 first<=lease->last && lease->first<=last) {
            VADDR page=first>lease->first?first:lease->first;
            VADDR end=last<lease->last?last:lease->last;
            /* The consumed fence protects reuse; only a different live view
             * can authorize splitting a resident page. Nonlazy captures may
             * retain existing backing, but cannot materialize absent pages. */
            for (;;) {
                UWORD rights;
                if (!aspace_logical_protection(backend,page,&rights) ||
                    !independent_backing_owner(space,page,USER_PAGE_SIZE,rights,TRUE)) return FALSE;
                if (page==end) break;
                page+=USER_PAGE_SIZE;
            }
        }
    return TRUE;
}
BOOL kaspace_cow_change(ASPACE *backend, VADDR address, VADDR bytes)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_MAPPING);
    BOOL result=kaspace_cow_change_owned(backend,address,bytes);
    kowner_leave(&owner_guard);
    return result;
}
#endif

static UQUAD reservation_ids, reservation_tickets;
static UQUAD kaspace_reservation_next_owned(void)
{
    if (reservation_ids == ~(UQUAD)0) return 0;
    return ++reservation_ids;
}
UQUAD kaspace_reservation_next(void)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_MAPPING);
    UQUAD result=kaspace_reservation_next_owned();
    kowner_leave(&owner_guard);
    return result;
}

static BOOL scope_owned(KASPACE_SCOPE *scope,UQUAD number,void *identity)
{
    KASPACE_MEMBER *member;
    if (!scope) return TRUE; /* established unclassified/common root metadata */
    for (member=scope->members;member;member=member->next)
        if (member->number==number && member->identity==identity) return TRUE;
    return FALSE;
}

BOOL kaspace_private_source_owned(const KASPACE *space,UQUAD number,const void *identity)
{
    const KASPACE_SCOPE *scope;
    const KASPACE_LEASE *lease;
    if (!space || !number || !identity) return FALSE;
    for (scope=space->scopes;scope;scope=scope->next) {
        const KASPACE_MEMBER *member;
        for (member=scope->members;member;member=member->next)
            if (member->number!=number || member->identity!=identity) return FALSE;
    }
    for (lease=space->leases;lease;lease=lease->next)
        if(lease->copying)return FALSE;
        else if (lease->attachment_ticket && !lease->revoked &&
            (lease->owner_number!=number || lease->owner_identity!=identity)) return FALSE;
    return TRUE;
}

BOOL kaspace_mapping_owned(KASPACE *space,UQUAD number,void *identity,UQUAD birth,
                           VADDR address,VADDR bytes)
{
    VADDR at=address,end;
    if (!space || !number || !identity || !birth || !bytes ||
        address>=USER_VA_LIMIT || bytes>USER_VA_LIMIT-address) return FALSE;
    end=address+bytes;
    while (at<end) {
        KASPACE_RESERVATION_INFO info;
        KASPACE_SCOPE *scope=NULL;
        KASPACE_LEASE *lease;
        ULONG i;
        BOOL owned;
        if (!reservation_lookup(space,at,1,&info,FALSE) || info.identity!=birth ||
            (info.flags&KASPACE_RESERVATION_CAPTURED)) return FALSE;
        for (i=0;i<space->heap.count;i++)
            if (space->heap.blocks[i].reservation==birth && space->heap.blocks[i].va==info.address)
                { scope=space->heap.blocks[i].scope;break; }
#if CONF_WITH_MMAP
        if (i==space->heap.count) {
            MMAP_REGION *region;
            for (region=space->mmap.regions;region;region=region->next)
                if (region->reservation==birth && region->address==info.address) { scope=region->scope;break; }
        }
#endif
        owned=scope_owned(scope,number,identity);
        if (!owned) for (lease=space->leases;lease;lease=lease->next)
            if (lease->attachment_ticket && !lease->revoked && lease->reservation_id==birth &&
                lease->owner_number==number && lease->owner_identity==identity &&
                at>=lease->exact_address && at-lease->exact_address<lease->exact_bytes &&
                (end<info.address+info.bytes?end:info.address+info.bytes)-at<=
                    lease->exact_bytes-(at-lease->exact_address)) { owned=TRUE;break; }
        if (!owned) return FALSE;
        at=info.address+info.bytes;
    }
    return TRUE;
}

static KASPACE_LEASE *attachment_find(const KASPACE_ATTACHMENT *token,UQUAD number,void *identity)
{
    KASPACE *space;
    KASPACE_LEASE *lease;
    if (!token || !token->ticket || !number || !identity) return NULL;
    for (space=spaces;space;space=space->next)
        for (lease=space->leases;lease;lease=lease->next)
            if (lease->attachment_ticket==token->ticket && lease->owner_number==number &&
                lease->owner_identity==identity && !lease->revoked) return lease;
    return NULL;
}

#if CONF_WITH_MMAP
static MMAP_REGION *attachment_split_node(const MMAP_REGION *region)
{
    MMAP_REGION *node=mapping_alloc(sizeof(*node));
    if (!node) return NULL;
    if (region->backing && !fileback_try_hold(region->backing)) { kfree(node);return NULL; }
    *node=*region;
    return node;
}
static void attachment_split(MMAP_REGION *region,VADDR at,MMAP_REGION *tail)
{
    *tail=*region; /* its independent FILE_BACKING reference is pre-acquired */
    tail->offset+=(ULONG)(at-region->address);tail->address=(ULONG)at;
    tail->length=region->length-(ULONG)(at-region->address);
    region->length=(ULONG)(at-region->address);region->next=tail;
}
#endif

LONG kaspace_attachment_acquire(KASPACE *space,UQUAD birth,VADDR address,VADDR bytes,
        UQUAD source_number,void *source,UQUAD target_number,void *target,KASPACE_ATTACHMENT *result)
{
    KASPACE_LEASE *lease;
    ULONG i;
#if CONF_WITH_MMAP
    MMAP_REGION *first=NULL,*last=NULL,*left=NULL,*right=NULL;
#endif
    if (!result || result->ticket || !target_number || !target || !bytes ||
        (address&(USER_PAGE_SIZE-1)) || (bytes&(USER_PAGE_SIZE-1))) return EINVAL;
    if (!kaspace_mapping_owned(space,source_number,source,birth,address,bytes)) return EACCDN;
    if (space->mutating || space->reaping) return EACCDN;
    for (i=0;i<space->heap.count;i++)
        if (space->heap.blocks[i].reservation==birth) {
            if (space->heap.blocks[i].va!=address ||
                (VADDR)space->heap.blocks[i].pages*USER_PAGE_SIZE!=bytes) return EINVAL;
            break;
        }
    if (reservation_tickets==~(UQUAD)0) return ENSMEM;
#if CONF_WITH_X86_64_MEMTEST
    if (fail_lease_after && !--fail_lease_after) return ENSMEM;
#endif
    lease=mapping_alloc(sizeof(*lease));
    if (!lease) return ENSMEM;
#if CONF_WITH_MMAP
    if (i==space->heap.count) {
        MMAP_REGION *region;
        for (region=space->mmap.regions;region;region=region->next) {
            if (address>=region->address && address<(UQUAD)region->address+region->length) first=region;
            if (address+bytes>region->address && address+bytes<=(UQUAD)region->address+region->length) last=region;
        }
        if (!first || !last) { kfree(lease);return EACCDN; }
        if (address>first->address && !(left=attachment_split_node(first))) goto failed;
        if (address+bytes<(UQUAD)last->address+last->length && !(right=attachment_split_node(last))) goto failed;
    }
#endif
    if (!kaspace_share(space)) goto failed;
    memset(lease,0,sizeof(*lease));
    lease->space=space;lease->reservation_id=birth;
    lease->exact_address=address;lease->exact_bytes=bytes;
    lease->first=address;lease->last=address+bytes-USER_PAGE_SIZE;
    lease->owner_number=target_number;lease->owner_identity=target;
    lease->attachment_ticket=++reservation_tickets;
#if CONF_WITH_MMAP
    if (left) { attachment_split(first,address,left);if (last==first) last=left; }
    if (right) attachment_split(last,address+bytes,right);
#endif
    lease->next=space->leases;space->leases=lease;
    result->ticket=lease->attachment_ticket;
    return E_OK;
failed:
#if CONF_WITH_MMAP
    if (left) { fileback_put(left->backing);kfree(left); }
    if (right) { fileback_put(right->backing);kfree(right); }
#endif
    kfree(lease);
    return ENSMEM;
}

LONG kaspace_attachment_duplicate(const KASPACE_ATTACHMENT *source,UQUAD source_number,void *source_identity,
                                  UQUAD number,void *identity,KASPACE_ATTACHMENT *result)
{
    KASPACE_LEASE *lease=attachment_find(source,source_number,source_identity),*copy;
    KASPACE_RESERVATION_INFO info;
    VADDR at;
    if (!result || result->ticket || !number || !identity) return EINVAL;
    if (!lease) return EACCDN;
    /* Removed holes convey no authority. At least one surviving exact birth
     * is required; replacement births in the old interval are never adopted. */
    for (at=lease->exact_address;at<lease->exact_address+lease->exact_bytes;at+=USER_PAGE_SIZE)
        if (reservation_lookup(lease->space,at,1,&info,FALSE) && info.identity==lease->reservation_id) break;
    if (at==lease->exact_address+lease->exact_bytes) return EACCDN;
    if (reservation_tickets==~(UQUAD)0) return ENSMEM;
    copy=mapping_alloc(sizeof(*copy));
    if (!copy) return ENSMEM;
    if (!kaspace_share(lease->space)) { kfree(copy);return ENSMEM; }
    *copy=*lease;copy->attachment_ticket=++reservation_tickets;
    copy->owner_number=number;copy->owner_identity=identity;
    copy->next=lease->space->leases;lease->space->leases=copy;
    result->ticket=copy->attachment_ticket;
    return E_OK;
}

BOOL kaspace_attachment_release(KASPACE_ATTACHMENT *token,UQUAD number,void *identity)
{
    KASPACE_LEASE *lease=attachment_find(token,number,identity),**at;
    KASPACE *space;
    if (!lease) return FALSE;
    space=lease->space;token->ticket=0;
    for (at=&space->leases;*at!=lease;at=&(*at)->next) { }
    *at=lease->next;lease->attachment_ticket=0;lease->owner_identity=NULL;
    kfree(lease);
#if CONF_WITH_MMAP
    kaspace_mmap_coalesce(space);
#endif
    reap_retired(space);kaspace_put(space);
    return TRUE;
}

void kaspace_attachment_release_owner(KASPACE *space,UQUAD number,void *identity)
{
    KASPACE_LEASE **at,*lease;
    ULONG roots=0;
    if (!space) return;
    for (at=&space->leases;(lease=*at);) {
        if (lease->attachment_ticket && lease->owner_number==number && lease->owner_identity==identity) {
            *at=lease->next;lease->attachment_ticket=0;lease->owner_identity=NULL;kfree(lease);roots++;
        } else at=&lease->next;
    }
#if CONF_WITH_MMAP
    kaspace_mmap_coalesce(space);
#endif
    reap_retired(space);
    while (roots) { roots--;kaspace_put(space); }
}

LONG kaspace_attachment_inherit(KASPACE *space,UQUAD source_number,void *source,UQUAD number,void *identity)
{
    KASPACE_LEASE *lease;
    LONG error;
    if (!space || !number || !identity || source_number==number || source==identity) return EINVAL;
    for (lease=space->leases;lease;lease=lease->next)
        if (lease->attachment_ticket && lease->owner_number==source_number && lease->owner_identity==source) {
            KASPACE_ATTACHMENT from,to={0};
            from.ticket=lease->attachment_ticket;
            error=kaspace_attachment_duplicate(&from,source_number,source,number,identity,&to);
            if (error==EACCDN) continue; /* all old bytes explicitly unmapped */
            if (error) { kaspace_attachment_release_owner(space,number,identity);return error; }
        }
    return E_OK;
}

BOOL kaspace_mapping_same_owners(KASPACE *space,UQUAD birth,VADDR a,VADDR an,VADDR b,VADDR bn)
{
    KASPACE_LEASE *lease;
    for (lease=space->leases;lease;lease=lease->next)
        if (lease->attachment_ticket && lease->reservation_id==birth) {
            BOOL first=a>=lease->exact_address && a+an<=lease->exact_address+lease->exact_bytes;
            BOOL second=b>=lease->exact_address && b+bn<=lease->exact_address+lease->exact_bytes;
            if (first!=second) return FALSE;
        }
    return TRUE;
}

#if CONF_WITH_MMAP
void kaspace_mmap_coalesce(KASPACE *space)
{
    MMAP_REGION *region;
    if (!space || space->reaping || space->mutating) return;
    space->reaping=TRUE; /* backing release may drop the last conflicting hold */
    space->reap_actor=mapping_actor();
    for (region=space->mmap.regions;region && region->next;) {
        MMAP_REGION *next=region->next;
        if ((UQUAD)region->address+region->length==next->address &&
#if ARCH_M68K
            region->block_id==next->block_id &&
#endif
            region->reservation==next->reservation && region->scope==next->scope &&
            region->prot==next->prot && region->backing==next->backing &&
            (!region->backing || (UQUAD)region->offset+region->length==next->offset) &&
            kaspace_mapping_same_owners(space,region->reservation,region->address,region->length,
                                        next->address,next->length)) {
            region->length+=next->length;region->next=next->next;
            kaspace_mmap_adjust_scan(next, region);
            fileback_put(next->backing);kfree(next);
        } else region=next;
    }
    space->reaping=FALSE;
    space->reap_actor=0;
    reap_retired(space);
}
#endif

static BOOL reservation_lookup(KASPACE *space, VADDR address, VADDR bytes,
                               KASPACE_RESERVATION_INFO *result,BOOL pending)
{
    ULONG i;
    if (!space || !result || !bytes || address >= USER_VA_LIMIT ||
        bytes > USER_VA_LIMIT-address) return FALSE;
    for (i=0;i<space->heap.count;i++) {
        KASPACE_HEAP_BLOCK *block = &space->heap.blocks[i];
        VADDR length = (VADDR)block->pages*USER_PAGE_SIZE;
        if ((pending || mapping_live(space,block->scope,block->reservation,block->va,length)) &&
            block->reservation && address >= block->va && address-block->va < length &&
            bytes <= length-(address-block->va)) {
            result->address = block->va; result->bytes = length;
            result->identity = block->reservation;
            result->rights = (block->flags&KASPACE_HEAP_GUARD)?0:ASPACE_PROT_USER|ASPACE_PROT_WRITE;
            result->flags = (block->flags&KASPACE_HEAP_GUARD)?KASPACE_RESERVATION_INACCESSIBLE:KASPACE_RESERVATION_LAZY;
            return TRUE;
        }
    }
#if CONF_WITH_MMAP
    {
        MMAP_REGION *region;
        for (region=space->mmap.regions;region;region=region->next)
            if ((pending || mapping_live(space,region->scope,region->reservation,region->address,region->length)) &&
                region->reservation && address >= region->address &&
                address-region->address < region->length) {
                MMAP_REGION *last=region;
                VADDR end=(VADDR)region->address+region->length;
                while (end<address+bytes && last->next) {
                    MMAP_REGION *next=last->next;
                    if (next->address!=end || next->reservation!=region->reservation ||
                        next->prot!=region->prot || next->backing!=region->backing ||
                        (region->backing && (UQUAD)last->offset+last->length!=next->offset) ||
                        (!pending && !mapping_live(space,next->scope,next->reservation,next->address,next->length))) break;
                    end=(VADDR)next->address+next->length;last=next;
                }
                if (end<address+bytes) continue;
                result->address = region->address; result->bytes = end-region->address;
                result->identity = region->reservation; result->rights = region->prot;
                result->flags = region->backing ? 0 : KASPACE_RESERVATION_LAZY;
                if (!region->prot) result->flags |= KASPACE_RESERVATION_INACCESSIBLE;
                return TRUE;
            }
    }
#endif
    return FALSE;
}

BOOL kaspace_reservation_info(KASPACE *space, VADDR address, VADDR bytes,
                             KASPACE_RESERVATION_INFO *result)
{
    if (!space || !result || !bytes || address >= USER_VA_LIMIT ||
        bytes > USER_VA_LIMIT-address) return FALSE;
    if(reservation_lookup(space,address,bytes,result,FALSE)) return TRUE;
    {
        KASPACE_LEASE *lease;
        for (lease=space->leases;lease;lease=lease->next)
            if (lease->reservation_ticket && lease->captured && lease->held && !lease->revoked &&
                snapshot_live(lease) &&
                address >= lease->exact_address && address-lease->exact_address < lease->exact_bytes &&
                bytes <= lease->exact_bytes-(address-lease->exact_address)) {
                result->address = lease->exact_address;
                result->bytes = lease->exact_bytes;
                result->identity = lease->reservation_id;
                result->rights = lease->reservation_rights;
                result->flags = lease->reservation_flags|KASPACE_RESERVATION_CAPTURED;
                return TRUE;
            }
    }
    return FALSE;
}

static LONG reservation_install(KASPACE *space, const KASPACE_RESERVATION_INFO *info,
        VADDR address, VADDR bytes, UWORD rights, UQUAD owner_number,
        void *owner_identity, KASPACE_RESERVATION_HOLD *result)
{
    KASPACE_LEASE *lease;
    if (!result || result->ticket || !space || !info || !info->identity ||
        !owner_number || !owner_identity || !bytes ||
        info->address >= USER_VA_LIMIT || info->bytes > USER_VA_LIMIT-info->address ||
        address < info->address || address-info->address >= info->bytes ||
        bytes > info->bytes-(address-info->address) ||
        (!(rights & ASPACE_PROT_USER) && !(rights==0 && info->rights==0 &&
          (info->flags&KASPACE_RESERVATION_INACCESSIBLE))) ||
        (rights & ~(ASPACE_PROT_USER|ASPACE_PROT_WRITE|ASPACE_PROT_EXEC)) ||
        (info->flags & ~(KASPACE_RESERVATION_LAZY|KASPACE_RESERVATION_CAPTURED|KASPACE_RESERVATION_INACCESSIBLE))) return EINVAL;
    if ((info->rights & rights) != rights) return EACCDN;
    if (space->mutating || space->reaping) return EACCDN;
    if (reservation_tickets == ~(UQUAD)0) return ENSMEM;
#if CONF_WITH_X86_64_MEMTEST
    if (fail_lease_after && !--fail_lease_after) return ENSMEM;
#endif
    if (lease_ids == ~(UQUAD)0) return ENSMEM;
    lease = kalloc(sizeof(*lease));
    if (!lease) return ENSMEM;
    if (!kaspace_share(space)) { kfree(lease); return ENSMEM; }
    memset(lease,0,sizeof(*lease));
    lease->space = space; lease->first = address & ~(VADDR)(USER_PAGE_SIZE-1);
    lease->last = (address+bytes-1) & ~(VADDR)(USER_PAGE_SIZE-1);
    lease->access = rights; lease->held = TRUE;
    lease->exact_address = address; lease->exact_bytes = bytes;
    lease->reservation_id = info->identity; lease->owner_number = owner_number;
    lease->reservation_rights = info->rights; lease->reservation_flags = info->flags;
    lease->captured = (info->flags & KASPACE_RESERVATION_CAPTURED) != 0;
    lease->owner_identity = owner_identity; lease->reservation_ticket = ++reservation_tickets;
    lease->identity=++lease_ids;
    lease->next = space->leases; space->leases = lease;
    result->ticket = lease->reservation_ticket;
    return E_OK;
}

LONG kaspace_reservation_hold(KASPACE *space, UQUAD identity,
        VADDR address, VADDR bytes, UWORD rights, UQUAD owner_number,
        void *owner_identity, KASPACE_RESERVATION_HOLD *result)
{
    KASPACE_RESERVATION_INFO info;
    if (!result || result->ticket || !identity || !owner_number || !owner_identity ||
        (rights & ~(ASPACE_PROT_USER|ASPACE_PROT_WRITE|ASPACE_PROT_EXEC))) return EINVAL;
    if (!kaspace_reservation_info(space,address,bytes,&info) || info.identity!=identity) return EACCDN;
    return reservation_install(space,&info,address,bytes,rights,owner_number,owner_identity,result);
}

LONG kaspace_reservation_hold_captured(KASPACE *space,
        const KASPACE_RESERVATION_INFO *description, VADDR address, VADDR bytes,
        UWORD rights, UQUAD owner_number, void *owner_identity, KASPACE_RESERVATION_HOLD *result)
{
    KASPACE_RESERVATION_INFO info;
    if (!description) return EINVAL;
    info = *description; info.flags |= KASPACE_RESERVATION_CAPTURED;
    return reservation_install(space,&info,address,bytes,rights,owner_number,owner_identity,result);
}

BOOL kaspace_retained_lazy_protection(KASPACE *space, VADDR address, UWORD *rights)
{
    KASPACE_LEASE *lease;
    if (!space || !rights) return FALSE;
    /* Page backing is deliberately separate from exact reservation authority. */
    for (lease=space->leases;lease;lease=lease->next)
        if (reservation_backing_contains(lease,address&~(VADDR)(USER_PAGE_SIZE-1),
                                        address&~(VADDR)(USER_PAGE_SIZE-1)) &&
            (lease->reservation_flags&KASPACE_RESERVATION_LAZY) &&
            !(lease->reservation_flags&KASPACE_RESERVATION_INACCESSIBLE)) {
            *rights=lease->reservation_rights; return TRUE;
        }
    return FALSE;
}

static KASPACE_LEASE *reservation_find(const KASPACE_RESERVATION_HOLD *hold)
{
    KASPACE *space;
    KASPACE_LEASE *lease;
    if (!hold || !hold->ticket) return NULL;
    for (space=spaces;space;space=space->next)
        for (lease=space->leases;lease;lease=lease->next)
            if (lease->reservation_ticket == hold->ticket) return lease;
    return NULL;
}

void *kaspace_reservation_owner(const KASPACE_RESERVATION_HOLD *hold)
{
    KASPACE_LEASE *lease = reservation_find(hold);
    return lease ? lease->owner_identity : NULL;
}

LONG kaspace_reservation_duplicate(const KASPACE_RESERVATION_HOLD *source,
        void *owner_identity, KASPACE_RESERVATION_HOLD *result)
{
    KASPACE_LEASE *lease = reservation_find(source), *copy;
    if (!result || result->ticket) return EINVAL;
    if (!lease || !owner_identity || lease->owner_identity != owner_identity ||
        !kaspace_lease_valid(lease)) return EACCDN;
    if (reservation_tickets == ~(UQUAD)0) return ENSMEM;
#if CONF_WITH_X86_64_MEMTEST
    if (fail_lease_after && !--fail_lease_after) return ENSMEM;
#endif
    if (lease_ids == ~(UQUAD)0) return ENSMEM;
    copy = kalloc(sizeof(*copy));
    if (!copy) return ENSMEM;
    if (!kaspace_share(lease->space)) { kfree(copy); return ENSMEM; }
    *copy = *lease; copy->identity=++lease_ids; copy->reservation_ticket = ++reservation_tickets;
    copy->retire_address=copy->retire_bytes=0; copy->retire_private=copy->retire_running=copy->retire_committed=FALSE;
    copy->retire_heap_birth=0;
    copy->first=copy->exact_address&~(VADDR)(USER_PAGE_SIZE-1);
    copy->last=(copy->exact_address+copy->exact_bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
    copy->next = lease->space->leases; lease->space->leases = copy;
    result->ticket = copy->reservation_ticket;
    return E_OK;
}

/* Consume a stopped owner's range without allocating a second registry.
 * The existing overlapping reservation lease becomes the no-fail cleanup owner.
 * Expanding its mutation barrier never expands its exact authenticated bounds. */
static BOOL retire_range(KASPACE *space, VADDR address, VADDR bytes, BOOL private,
                         UQUAD heap_birth)
{
    KASPACE_LEASE *lease;
    VADDR first,last;
    if (!space || !bytes || (address&(USER_PAGE_SIZE-1)) ||
        (bytes&(USER_PAGE_SIZE-1)) || address>=USER_VA_LIMIT || bytes>USER_VA_LIMIT-address) return FALSE;
    if (kaspace_mapping_can_change(space->backend,address,bytes)) {
        if (private) return aspace_release_lazy(space->backend,address,bytes);
        aspace_unborrow(space->backend,address,bytes); return TRUE;
    }
    first=address; last=address+bytes-USER_PAGE_SIZE;
    for (lease=space->leases;lease;lease=lease->next)
        if (lease->reservation_ticket && lease->held && !lease->revoked &&
            first<=lease->last && lease->first<=last && !lease->retire_bytes) {
            lease->retire_address=address; lease->retire_bytes=bytes;
            lease->retire_private=private;
            lease->retire_heap_birth=heap_birth;
            if (first<lease->first) lease->first=first;
            if (last>lease->last) lease->last=last;
            return TRUE;
        }
    return FALSE;
}
BOOL kaspace_retire_private(KASPACE *space, VADDR address, VADDR bytes)
{ return retire_range(space,address,bytes,TRUE,0); }

/* A shared stack is an ordinary reservation. Descendants must still be able
 * to duplicate that exact birth while its backing is held after owner exit.
 * The existing final cleanup fence also owns removal of its canonical record. */
static void remove_retired_heap(KASPACE *space,VADDR address,VADDR bytes,UQUAD birth)
{
    ULONG i;
    for(i=0;i<space->heap.count;i++) {
        KASPACE_HEAP_BLOCK *block=&space->heap.blocks[i];
        if(block->va==address && block->reservation==birth &&
           (VADDR)block->pages*USER_PAGE_SIZE==bytes &&
           (block->flags&KASPACE_HEAP_RETIRED)) {
            memmove(block,block+1,(--space->heap.count-i)*sizeof(*block));
            return;
        }
    }
    panic("retired heap lost its exact reservation birth");
}
BOOL kaspace_retire_heap(KASPACE *space,VADDR address,UQUAD birth)
{
    ULONG i;VADDR bytes;BOOL immediate;
    if(!space || !birth) return FALSE;
    for(i=0;i<space->heap.count;i++) {
        KASPACE_HEAP_BLOCK *block=&space->heap.blocks[i];
        if(block->va!=address || block->reservation!=birth) continue;
        if(block->flags&KASPACE_HEAP_RETIRED) return FALSE;
        bytes=(VADDR)block->pages*USER_PAGE_SIZE;
        immediate=kaspace_mapping_can_change(space->backend,address,bytes);
        block->flags|=KASPACE_HEAP_RETIRED;
        if(!retire_range(space,address,bytes,TRUE,birth)) {
            block->flags&=~KASPACE_HEAP_RETIRED;
            return FALSE;
        }
        if(immediate) remove_retired_heap(space,address,bytes,birth);
        return TRUE;
    }
    return FALSE;
}
BOOL kaspace_retire_borrow(KASPACE *space, VADDR address, VADDR bytes)
{
    VADDR first=address&~(VADDR)(USER_PAGE_SIZE-1);
    VADDR end;
    if (!bytes || address>=USER_VA_LIMIT || bytes>USER_VA_LIMIT-address) return FALSE;
    end=(address+bytes+USER_PAGE_SIZE-1)&~(VADDR)(USER_PAGE_SIZE-1);
    /* Borrow pins are keyed by their ORIGINAL, possibly short byte extent. */
    if (kaspace_mapping_can_change(space->backend,first,end-first)) {
        aspace_unborrow(space->backend,address,bytes); return TRUE;
    }
    {
        KASPACE_LEASE *lease,*candidate=NULL;
        for (lease=space->leases;lease;lease=lease->next) {
            /* One held view can outlive arbitrarily many overlapping exact
             * borrow pins. Keep their ownership in the existing backend pin
             * records, and coalesce ONLY the cleanup fence, not pin extents. */
            if (lease->retire_bytes && !lease->retire_private && !lease->retire_running &&
                first<=lease->last && lease->first<end) { candidate=lease;break; }
            if (!candidate && lease->reservation_ticket && lease->held && !lease->revoked &&
                first<=lease->last && lease->first<end && !lease->retire_bytes) candidate=lease;
        }
        if (candidate) {
            if (!aspace_defer_unborrow(space->backend,address,bytes)) return FALSE;
            if (candidate->retire_bytes) {
                VADDR old_end=candidate->retire_address+candidate->retire_bytes;
                if (old_end>end) end=old_end;
                if (candidate->retire_address<first) first=candidate->retire_address;
            }
            candidate->retire_address=first;candidate->retire_bytes=end-first;
            candidate->retire_private=FALSE;
            if (first<candidate->first) candidate->first=first;
            if (end-USER_PAGE_SIZE>candidate->last) candidate->last=end-USER_PAGE_SIZE;
            return TRUE;
        }
    }
#if CONF_WITH_PREEMPTION
    /* A resident automatic IRQ view may be the only conflicting holder.
     * Consume this exact pin's existing backend record without allocating an
     * R2 cleanup record or borrowing another PROCESS's disposal authority. */
    return aspace_defer_unborrow(space->backend,address,bytes);
#else
    return FALSE;
#endif
}
static BOOL retirement_unblocked(KASPACE *space,VADDR address,VADDR bytes)
{
    KASPACE_LEASE *lease;
    VADDR first=address&~(VADDR)(USER_PAGE_SIZE-1);
    VADDR last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
    for (lease=space->leases;lease;lease=lease->next)
        if (first<=lease->last && lease->first<=last && (lease->copying || lease->sealed || lease->held) &&
            !(lease->retire_bytes && !lease->reservation_ticket)) return FALSE;
    return TRUE;
}
BOOL kaspace_retirement_change(ASPACE *backend,VADDR address,VADDR bytes,BOOL private)
{
    KASPACE *space;
    KASPACE_LEASE *lease,*authority=NULL;
    VADDR first,last;
    if (!bytes || address>=USER_VA_LIMIT || bytes>USER_VA_LIMIT-address) return FALSE;
    for (space=spaces;space && space->backend!=backend;space=space->next) { }
    if (!space) return FALSE;
#if CONF_WITH_PREEMPTION
    if(space->retiring_pin && !private && !space->retiring_committed &&
       address==space->retiring_address && bytes==space->retiring_bytes &&
       retirement_unblocked(space,address,bytes)) {
        space->retiring_committed=TRUE;
        first=address&~(VADDR)(USER_PAGE_SIZE-1);last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
        for(lease=space->leases;lease;lease=lease->next)
            if(!lease->attachment_ticket && !lease->held && !lease->sealed && !lease->retire_bytes &&
               first<=lease->last && lease->first<=last)lease->revoked=TRUE;
        return TRUE;
    }
#endif
    if (private && space->retiring_birth && !space->retiring_committed &&
        address==space->retiring_address && bytes==space->retiring_bytes) {
        KASPACE_RESERVATION_INFO info;
        if (!reservation_lookup(space,address,bytes,&info,TRUE) ||
            info.identity!=space->retiring_birth || info.address!=address || info.bytes!=bytes ||
            !pending_overlap(space,address,bytes) || !retirement_unblocked(space,address,bytes)) return FALSE;
        space->retiring_committed=TRUE;
        first=address&~(VADDR)(USER_PAGE_SIZE-1);last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
        for (lease=space->leases;lease;lease=lease->next)
            if (!lease->attachment_ticket && !lease->held && !lease->sealed && !lease->retire_bytes &&
                first<=lease->last && lease->first<=last) lease->revoked=TRUE;
        return TRUE;
    }
    for (lease=space->leases;lease;lease=lease->next)
        if (lease->retire_running && !lease->retire_committed && !lease->reservation_ticket && lease->retire_bytes==bytes &&
            lease->retire_address==address && lease->retire_private==private) { authority=lease; break; }
    if (!authority || !retirement_unblocked(space,address,bytes)) return FALSE;
    authority->retire_committed=TRUE; /* this exact backend commit cannot be replayed */
    first=address&~(VADDR)(USER_PAGE_SIZE-1); last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
    for (lease=space->leases;lease;lease=lease->next)
        if (!lease->attachment_ticket && !lease->held && !lease->sealed && !lease->retire_bytes && first<=lease->last && lease->first<=last)
            lease->revoked=TRUE;
    return TRUE;
}
static void reap_retired(KASPACE *space)
{
    KASPACE_LEASE **at,*lease;
    ULONG roots=0;
    if (space->reaping || space->mutating) return;
    space->reaping=TRUE;
    space->reap_actor=mapping_actor();
    for (;;) {
#if CONF_WITH_PRIVATE_CLONE
        /* A callback may have dropped the last member since the previous
         * iteration. Consume authority before any further teardown callback.
         * An existing cleanup job retains its exact mode and fence; after it
         * commits, this same record retires the canonical private extent. */
        for (lease=space->leases;lease;lease=lease->next)
            if (lease->private_snapshot && lease->snapshot_scope &&
                !scope_live(lease->snapshot_scope)) {
                /* Logical authority ends now; the held cleanup barrier must
                 * still protect its whole extent while an independent R2
                 * holds retirement, including valid resident COW writes. */
                lease->reservation_ticket=0;lease->revoked=TRUE;
                if (!lease->retire_bytes) {
                    lease->retire_private=TRUE;lease->snapshot_cleanup=TRUE;
                    lease->retire_address=lease->exact_address&~(VADDR)(USER_PAGE_SIZE-1);
                    lease->retire_bytes=((lease->exact_address+lease->exact_bytes-1)&
                        ~(VADDR)(USER_PAGE_SIZE-1))-lease->retire_address+USER_PAGE_SIZE;
                }
            }
#endif
        for (lease=space->leases;lease;lease=lease->next)
            if (lease->retire_bytes && !lease->reservation_ticket && !lease->retire_running &&
                retirement_unblocked(space,lease->retire_address,lease->retire_bytes)) break;
        if (!lease) {
            ULONG i;
            VADDR address=0,bytes=0;
            UQUAD birth=0;
            for (i=0;i<space->heap.count;i++) {
                KASPACE_HEAP_BLOCK *block=&space->heap.blocks[i];
                if (!mapping_live(space,block->scope,block->reservation,block->va,(VADDR)block->pages*USER_PAGE_SIZE) &&
                        retirement_unblocked(space,block->va,
                        (VADDR)block->pages*USER_PAGE_SIZE) &&
                        aspace_release_lazy_retired_allowed(space->backend,block->va,
                        (VADDR)block->pages*USER_PAGE_SIZE)) {
                    address=block->va;bytes=(VADDR)block->pages*USER_PAGE_SIZE;
                    birth=block->reservation;break;
                }
            }
#if CONF_WITH_MMAP
            if (!birth) {
                MMAP_REGION *region;
                for (region=space->mmap.regions;region;region=region->next)
                    if (!mapping_live(space,region->scope,region->reservation,region->address,region->length) &&
                        retirement_unblocked(space,region->address,region->length) &&
                        aspace_release_lazy_retired_allowed(space->backend,region->address,region->length)) {
                        address=region->address;bytes=region->length;birth=region->reservation;break;
                    }
            }
#endif
#if CONF_WITH_PREEMPTION
            if(!birth) {
                VADDR from=0;
                BOOL found=FALSE;
                while(aspace_retired_pin_next(space->backend,from,&address,&bytes)) {
                    if(retirement_unblocked(space,address,bytes)) {found=TRUE;break;}
                    from=address+USER_PAGE_SIZE;
                }
                if(found) {
                    space->retiring_pin=TRUE;space->retiring_committed=FALSE;
                    space->retiring_address=address;space->retiring_bytes=bytes;
                    aspace_unborrow_retired(space->backend,address,bytes);
                    if(!space->retiring_committed)panic("IRQ pin retirement lost ownership");
                    space->retiring_pin=FALSE;space->retiring_committed=FALSE;
                    space->retiring_address=space->retiring_bytes=0;
                    continue;
                }
            }
#endif
            if (!birth) break;
            space->retiring_birth=birth;space->retiring_address=address;space->retiring_bytes=bytes;
            space->retiring_committed=FALSE;
            if (!aspace_release_lazy_retired(space->backend,address,bytes) || !space->retiring_committed)
                panic("ordinary reservation retirement lost ownership");
            /* Backend callbacks may move the heap vector. Reauthenticate the
             * exact published job; no raw node pointer crosses that boundary. */
            for (i=0;i<space->heap.count;i++)
                if (space->heap.blocks[i].reservation==birth && space->heap.blocks[i].va==address &&
                    (VADDR)space->heap.blocks[i].pages*USER_PAGE_SIZE==bytes) break;
            if (i<space->heap.count) {
                memmove(&space->heap.blocks[i],&space->heap.blocks[i+1],
                        (space->heap.count-i-1)*sizeof(space->heap.blocks[0]));
                space->heap.count--;
            }
#if CONF_WITH_MMAP
            else {
                MMAP_REGION **link,*region;
                for (link=&space->mmap.regions;*link;link=&(*link)->next)
                    if ((*link)->reservation==birth && (*link)->address==address && (*link)->length==bytes) break;
                if (!*link) panic("ordinary cleanup metadata lost during reentry");
                region=*link;*link=region->next;
                space->mmap.bytes-=region->length;
                if (region->image)
                    space->mmap.image_bytes-=region->length;
                kaspace_mmap_adjust_scan(region, region->next);
                fileback_put(region->backing);kfree(region);
            }
#else
            else panic("ordinary cleanup metadata lost during reentry");
#endif
            space->retiring_birth=0;space->retiring_address=space->retiring_bytes=0;
            space->retiring_committed=FALSE;
            continue;
        }
        /* Consumed retirement fences do not deadlock one another. Keep ALL
         * fences published throughout backend cleanup/reentry; only this
         * exact in-flight job can authorize its no-yield leaf commit. */
        lease->retire_running=TRUE;
        if (lease->retire_private) {
            if (!aspace_release_lazy_retired(space->backend,lease->retire_address,lease->retire_bytes))
                panic("retired reservation lost private ownership");
        } else aspace_unborrow_retired(space->backend,lease->retire_address,lease->retire_bytes);
        if (!lease->retire_committed) panic("retirement backend skipped its ownership commit");
        if(lease->retire_heap_birth)
            remove_retired_heap(space,lease->retire_address,lease->retire_bytes,
                                lease->retire_heap_birth);
#if CONF_WITH_PRIVATE_CLONE
        if (lease->private_snapshot && !lease->snapshot_cleanup) {
            /* A prior borrow/private cleanup fence does not replace ownership
             * of the copied logical reservation. Reuse its consumed record;
             * no allocation or root retain is needed after member loss. */
            lease->retire_address=lease->retire_bytes=0;lease->retire_heap_birth=0;
            lease->retire_running=lease->retire_committed=FALSE;
            continue;
        }
#endif
        for (at=&space->leases;*at && *at!=lease;at=&(*at)->next) { }
        if (!*at) panic("retirement cleanup owner lost during reentry");
        *at=lease->next;
#if CONF_WITH_PRIVATE_CLONE
        if (!lease->private_snapshot)
#endif
            roots++;
        kfree(lease);
    }
    {
        KASPACE_SCOPE **link,*scope;
        for (link=&space->scopes;(scope=*link);) {
            ULONG i;
            BOOL used=scope->members!=NULL;
            for (i=0;!used && i<space->heap.count;i++) used=space->heap.blocks[i].scope==scope;
#if CONF_WITH_PRIVATE_CLONE
            for (lease=space->leases;!used && lease;lease=lease->next)
                used=lease->private_snapshot && lease->snapshot_scope==scope;
#endif
#if CONF_WITH_MMAP
            {
                MMAP_REGION *region;
                for (region=space->mmap.regions;!used && region;region=region->next) used=region->scope==scope;
            }
#endif
            if (used) link=&scope->next;
            else { *link=scope->next;kfree(scope); }
        }
    }
    space->reaping=FALSE;
    space->reap_actor=0;
    while (roots) { roots--; kaspace_put(space); }
}

BOOL kaspace_reservation_release(KASPACE_RESERVATION_HOLD *hold, void **owner_identity)
{
    KASPACE *space;
    KASPACE_LEASE **link, *lease;
    if (!hold || !hold->ticket || !owner_identity || *owner_identity) return FALSE;
    /* Authenticate against live registry/list membership before dereferencing
     * any retained storage; a copied spent ticket cannot touch recycled space. */
    for (space=spaces;space;space=space->next)
        for (link=&space->leases;*link;link=&(*link)->next)
            if ((*link)->reservation_ticket == hold->ticket) {
                lease = *link; hold->ticket = 0; *link = lease->next;
                *owner_identity = lease->owner_identity;
                if (lease->retire_bytes) {
                    lease->owner_identity=NULL; lease->owner_number=0; lease->reservation_ticket=0;
                    lease->next=space->leases; space->leases=lease;
                    reap_retired(space); /* this record keeps the root if still blocked */
                } else {
                    kfree(lease); reap_retired(space); kaspace_put(space);
                }
                return TRUE;
            }
    return FALSE;
}

#if CONF_WITH_X86_64_MEMTEST
static BOOL fail_next_adoption;
void kaspace_test_fail_lease_after(UWORD count) { fail_lease_after = count; }
void kaspace_test_fail_next(void) { fail_next_adoption = TRUE; }
#endif

#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
ULONG kaspace_test_live(void)
{
    const KASPACE *space;
    ULONG count = 0;
    for (space = spaces; space; space = space->next) count++;
    return count;
}
ULONG kaspace_test_references(void)
{
    const KASPACE *space;
    ULONG count = 0;
    for (space = spaces; space; space = space->next) count += space->refs;
    return count;
}
#endif

#if CONF_WITH_PRIVATE_CLONE_TEST
void kaspace_test_mapping_snapshot(const ASPACE *backend,uint32_t *values)
{
    KASPACE *space;
    for (space=spaces;space;space=space->next) {
        KASPACE_SCOPE *scope;
        KASPACE_LEASE *lease;
        ULONG i;
        values[MLT_ALL_PRIVATE]+=aspace_private_pages(space->backend);
        values[MLT_ALL_TABLES]+=aspace_table_pages(space->backend);
        values[MLT_ALL_PINS]+=aspace_test_pin_count(space->backend,FALSE);
        if (space->backend!=backend) continue;
        values[MLT_HEAP]=space->heap.count;values[MLT_HEAP_CAPACITY]=space->heap.capacity;
        values[MLT_ROOT_REFS]=space->refs;
        for (scope=space->scopes;scope;scope=scope->next) {
            KASPACE_MEMBER *member;
            values[MLT_SCOPES]++;
            for (member=scope->members;member;member=member->next) values[MLT_MEMBERS]++;
        }
        for (lease=space->leases;lease;lease=lease->next) {
            if (lease->attachment_ticket) values[MLT_ATTACHMENTS]++;
            if (lease->reservation_ticket) values[MLT_HOLDS]++;
            if (lease->stack) values[MLT_STACK_HOLDS]++;
            if (lease->retire_bytes) values[MLT_FENCES]++;
        }
        for (i=0;i<space->heap.count;i++) {
            KASPACE_HEAP_BLOCK *block=&space->heap.blocks[i];
            if (!mapping_live(space,block->scope,block->reservation,block->va,(VADDR)block->pages*USER_PAGE_SIZE))
                values[MLT_PENDING]++;
        }
#if CONF_WITH_MMAP
        {
            MMAP_REGION *region;
            values[MLT_BYTES]=(uint32_t)space->mmap.bytes;
            for (region=space->mmap.regions;region;region=region->next) {
                values[MLT_MMAP]++;
                if (!mapping_live(space,region->scope,region->reservation,region->address,region->length))
                    values[MLT_PENDING]++;
            }
        }
#endif
    }
}
#endif

KASPACE *kaspace_adopt(ASPACE *backend)
{
    KASPACE *space;
    if (!backend) return NULL;
#if CONF_WITH_X86_64_MEMTEST
    if (fail_next_adoption) { fail_next_adoption = FALSE; return NULL; }
#endif
    space = kalloc(sizeof(*space));
    if (!space) return NULL;
    space->backend = backend;
    space->refs = 1;
    space->leases = NULL;
    space->scopes=NULL;space->retiring_birth=0;
    space->retiring_address=space->retiring_bytes=0;
    space->retiring_committed=space->reaping=FALSE;
    space->mutating=FALSE;
    space->mutation_actor=space->reap_actor=0;
#if CONF_WITH_PRIVATE_CLONE_TEST
    space->fail_copy_actor=0;
    space->fail_copy_address=0;
#endif
    space->heap.blocks = NULL;
    space->heap.count = space->heap.capacity = 0;
#if CONF_WITH_MMAP
    space->mmap.regions = NULL;
    space->mmap.bytes = 0;
    space->mmap.image_bytes = 0;
#endif
    {
        KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_MAPPING);
        space->next=spaces;spaces=space;
        kowner_leave(&guard);
    }
    return space;
}

static KASPACE *kaspace_share_owned(KASPACE *space)
{
    if (!space || space->refs == (ULONG)0xffffffffUL) return NULL;
    space->refs++;
    return space;
}
KASPACE *kaspace_share(KASPACE *space)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_MAPPING);
    KASPACE * result=kaspace_share_owned(space);
    kowner_leave(&owner_guard);
    return result;
}

ASPACE *kaspace_backend(const KASPACE *space)
{
    return space ? space->backend : NULL;
}

KASPACE_HEAP *kaspace_heap(KASPACE *space)
{
    return space ? &space->heap : NULL;
}

BOOL kaspace_heap_contains(KASPACE *space, UQUAD address)
{
    ULONG i;
    if (!space) return FALSE;
    for (i = 0; i < space->heap.count; i++) {
        const KASPACE_HEAP_BLOCK *b = &space->heap.blocks[i];
        if (mapping_live(space,b->scope,b->reservation,b->va,(VADDR)b->pages*USER_PAGE_SIZE) &&
            address >= b->va && address < (UQUAD)b->va + (UQUAD)b->pages * USER_PAGE_SIZE)
            return TRUE;
    }
    return FALSE;
}

BOOL kaspace_heap_protection(KASPACE *space,UQUAD address,UWORD *rights)
{
    ULONG i;
    if(!space || !rights) return FALSE;
    for(i=0;i<space->heap.count;i++) {
        KASPACE_HEAP_BLOCK *block=&space->heap.blocks[i];
        if(address>=block->va && address-block->va<(VADDR)block->pages*USER_PAGE_SIZE) {
            *rights=(block->flags&KASPACE_HEAP_GUARD)?0:ASPACE_PROT_USER|ASPACE_PROT_WRITE;return TRUE;
        }
    }
    return FALSE;
}

int kaspace_heap_demand_page(KASPACE *space, UQUAD address, UWORD access)
{
#if CONF_WITH_DEMAND_PAGING
    VADDR va;UWORD rights;
    if (!kaspace_heap_protection(space,address,&rights)) return -1;
    if(!rights || (access & ~rights)) return 0;
    va = (VADDR)address;
    if (!pending_backing_allowed(space,va&~(VADDR)(USER_PAGE_SIZE-1),USER_PAGE_SIZE,
                                ASPACE_PROT_USER|ASPACE_PROT_WRITE)) return 0;
#if CONF_WITH_PRIVATE_CLONE
    {
        int result = aspace_cow_fault(space->backend, va, access);
        if (result >= 0) return result;
    }
#endif
    if (aspace_translate(space->backend, va, NULL, NULL)) return 0;
    return aspace_fault_in(space->backend, va, ASPACE_PROT_USER | ASPACE_PROT_WRITE) ? 1 : 2;
#else
    UNUSED(space); UNUSED(address); UNUSED(access);
    return -1;
#endif
}

#if CONF_WITH_MMAP
KASPACE_MMAP *kaspace_mmap(KASPACE *space)
{
    return space ? &space->mmap : NULL;
}

/* Trusted loader insertion of one private image mapping (#1102): the caller
 * owns image placement and validation, this installs canonical metadata only.
 * `backing` may be NULL for an anonymous zero page; otherwise it is retained
 * with its own reference. Used only on unpublished construction spaces. */
static LONG mmap_insert_region(KASPACE *space, VADDR address, VADDR bytes, UWORD prot,
                               FILE_BACKING *backing, ULONG offset, BOOL image)
{
    MMAP_REGION *region, **link;

    if (!space || (address & (VADDR)(USER_PAGE_SIZE - 1)) ||
        (bytes & (VADDR)(USER_PAGE_SIZE - 1)) || !bytes ||
        address >= USER_VA_LIMIT || bytes > USER_VA_LIMIT - address)
        return EINVAL;
    if (backing && offset > INT32_MAX) return EINVAL;
    region = kalloc(sizeof(*region));
    if (!region) return ENSMEM;
#if ARCH_M68K
    region->block_id = region->block_parent = 0;
    region->block_base = region->block_end = 0;
#endif
    region->address = (ULONG)address;
    region->length = (ULONG)bytes;
    region->prot = prot;
    region->backing = backing;
    region->offset = offset;
    region->image = image;
    region->reservation = kaspace_reservation_next();
    region->scope = NULL;
    if (!region->reservation) { kfree(region); return ENSMEM; }
    fileback_hold(backing);
    for (link = &space->mmap.regions; *link && (*link)->address < address;
         link = &(*link)->next)
        ;
    region->next = *link;
    *link = region;
    space->mmap.bytes += bytes;
    if (image)
        space->mmap.image_bytes += bytes;
    return E_OK;
}

LONG kaspace_mmap_insert(KASPACE *space, VADDR address, VADDR bytes, UWORD prot,
                         FILE_BACKING *backing, ULONG offset)
{
    MMAP_REGION *region;

    if (!space) return EINVAL;
    for (region = space->mmap.regions; region; region = region->next)
        if (address < (VADDR)region->address + region->length &&
            (VADDR)region->address < address + bytes)
            return EACCDN;
    return mmap_insert_region(space, address, bytes, prot, backing, offset, FALSE);
}

/* ELF byte ranges are disjoint, but adjacent segments can share boundary
 * pages. Keep compatible pages at either end of the run, regardless of
 * which segment was mapped first. The remaining range is inserted once. */
LONG kaspace_mmap_insert_image(KASPACE *space, VADDR address, VADDR bytes,
                               UWORD prot, FILE_BACKING *backing, ULONG offset)
{
    MMAP_REGION *region;
    VADDR end;

    if (!space || address >= USER_VA_LIMIT || bytes > USER_VA_LIMIT - address ||
        ((address | bytes) & (VADDR)(USER_PAGE_SIZE - 1)) ||
        (backing && offset > INT32_MAX))
        return EINVAL;
    if (!bytes)
        return E_OK;
    end = address + bytes;
    for (region = space->mmap.regions; region && region->address < end; region = region->next) {
        VADDR region_end = (VADDR)region->address + region->length;

        if (region_end <= address)
            continue;
        if (!region->image || region->prot != prot || region->backing != backing)
            return EPLFMT;
        if (backing && (UQUAD)region->offset + address != (UQUAD)offset + region->address)
            return EPLFMT;
        if (region->address > address) {
            if (region_end < end)
                return EPLFMT;   /* overlap in the interior of a load run */
            end = region->address;
            break;
        }
        if (region_end >= end)
            return E_OK;
        if (backing)
            offset += (ULONG)(region_end - address);
        address = region_end;
    }
    return mmap_insert_region(space, address, end - address, prot, backing, offset, TRUE);
}

static MMAP_REGION *mmap_find(KASPACE *space, UQUAD address)
{
    MMAP_REGION *region;
    if (!space) return NULL;
    for (region = space->mmap.regions; region; region = region->next)
        if (address >= region->address && address < (UQUAD)region->address + region->length)
            return region;
    return NULL;
}

BOOL kaspace_mmap_protection(KASPACE *space, UQUAD address, UWORD *protection)
{
    MMAP_REGION *region = mmap_find(space, address);
    if (!region || !mapping_live(space,region->scope,region->reservation,region->address,region->length)) return FALSE;
    if (protection) *protection = region->prot;
    return TRUE;
}

#if ARCH_M68K
UQUAD kaspace_unbound_mmap_identity(KASPACE *space, const MMAP_REGION *region, VADDR end)
{
    UQUAD identity = region->reservation;
    VADDR cursor = region->address;

    if (!identity) return 0;
    /* Mprot may split a reservation without changing its allocation identity. */
    for (; region && region->address == cursor; region = region->next) {
        if (region->reservation != identity || region->block_base ||
            !mapping_live(space,region->scope,identity,region->address,region->length)) return 0;
        cursor += region->length;
        if (cursor >= end) return identity;
    }
    return 0;
}
#endif

BOOL kaspace_file_overlaps(const KASPACE *space, const void *identity, ULONG from, ULONG to,
                          VADDR address, ULONG bytes)
{
    const MMAP_REGION *region;
    UQUAD end;

    if (!space || !bytes || address >= USER_VA_LIMIT || bytes > USER_VA_LIMIT - address)
        return FALSE;
    end = (UQUAD)address + bytes;
    for (region = space->mmap.regions; region; region = region->next) {
        UQUAD low = address > region->address ? address : region->address;
        UQUAD high = (UQUAD)region->address + region->length;

        if (high > end) high = end;
        if (low >= high || !fileback_is_shared(region->backing) ||
            !fileback_matches(region->backing, identity))
            continue;
        if (region->offset + (low - region->address) < to &&
            region->offset + (high - region->address) > from)
            return TRUE;
    }
    return FALSE;
}

#if CONF_WITH_CUIS && CONF_WITH_CDIS_SURFACES
/* The compositor calls with IRQs masked. Each step costs one root, region,
 * or page-table lookup, even when there are no resident tracked pages. */
void kaspace_sample_shared(ULONG budget)
{
    if (!shared_scan.space) scan_space(spaces);
    while (budget-- && shared_scan.space) {
        KASPACE *space = shared_scan.space;
        MMAP_REGION *region = shared_scan.region;
        VADDR address;

        if (space->mutating || space->reaping || !region) {
            scan_space(space->next);
            continue;
        }
        address = shared_scan.address;
        if (address < region->address) address = region->address;
        if (address - region->address >= region->length || !fileback_is_shared(region->backing)) {
            shared_scan.region = region->next;
            continue;
        }
        shared_scan.address = aspace_sample_shared_page(space->backend, address);
    }
}
#endif

#if CONF_WITH_CDIS_SURFACES
/* The synchronous CDIS query collects the requested backing immediately.
 * As in revocation, every resident operation in the walk is non-sleeping. */
BOOL kaspace_collect_shared_page(const void *identity, ULONG offset, PADDR physical)
{
    KASPACE *space;
    BOOL changed = FALSE;
    for (space = spaces; space; space = space->next) {
        MMAP_REGION *region;
        for (region = space->mmap.regions; region; region = region->next) {
            VADDR va;
            if (offset < region->offset || offset - region->offset >= region->length ||
                !fileback_is_shared(region->backing) || !fileback_matches(region->backing, identity))
                continue;
            va = region->address + (offset - region->offset);
            if (aspace_collect_shared(space->backend, va, physical)) changed = TRUE;
        }
    }
    return changed;
}
#endif

BOOL kaspace_file_revoke(const void *identity, ULONG from, ULONG to,
                         BUFFER_SHARED_PAGE *page, const ASPACE *except, VADDR at)
{
    unsigned pass;

    if (page && page->pins) return FALSE;
    /* The VM and resident providers run on one CPU without switching during
     * this walk. Validate every alias before changing any translation. */
    for (pass = 0; pass < 2; pass++) {
        KASPACE *space;
        ULONG observed = 0;

        for (space = spaces; space; space = space->next) {
            MMAP_REGION *region;

            for (region = space->mmap.regions; region; region = region->next) {
                ULONG low, high;
                VADDR va, end;

                if (!fileback_matches(region->backing,identity) ||
                    (page && !fileback_is_shared(region->backing)))
                    continue;
                low = from > region->offset ? from : region->offset;
                high = to < region->offset + region->length ? to : region->offset + region->length;
                if (low >= high) continue;
                va = region->address + ((low - region->offset) & ~(ULONG)(USER_PAGE_SIZE - 1));
                end = region->address + high - region->offset;
                for (; va < end; va += USER_PAGE_SIZE) {
                    PADDR physical;

                    if ((space->backend == except && va == at) ||
                        !aspace_translate(space->backend,va,&physical,NULL) ||
                        (page && physical != page->physical))
                        continue;
                    observed++;
                    if (!pass) {
                        if (!aspace_release_lazy_allowed(space->backend,va,USER_PAGE_SIZE))
                            return FALSE;
                    } else if (!aspace_release_lazy(space->backend,va,USER_PAGE_SIZE))
                        panic("file mapping changed during revocation");
                }
            }
        }
        /* An unpublished clone can hold an alias while allocating its tables. */
        if (!pass && page && !buffer_is_zero_page(page->physical) &&
            observed != page->aliases)
            return FALSE;
    }
    return TRUE;
}

static int mmap_back(KASPACE *space, MMAP_REGION *region, VADDR va, UWORD access)
{
    if (!pending_backing_allowed(space,va&~(VADDR)(USER_PAGE_SIZE-1),USER_PAGE_SIZE,region->prot)) return 0;
    if (region->backing) {
        UQUAD page = va & ~(UQUAD)(USER_PAGE_SIZE - 1);
        UQUAD offset = region->offset + (page - region->address);
        BOOL write = (access & ASPACE_PROT_WRITE) != 0;

        if (offset > INT32_MAX || !fileback_in_live_range(region->backing,(ULONG)offset))
            return 3;
        /* Image mappings promise the file version their metadata validated;
         * ordinary mappings may mix pages across later mutations. */
        if (region->image && !fileback_current(region->backing))
            return 3;
        if (fileback_is_shared(region->backing)) {
            PADDR physical;
            LONG rc = fileback_shared_page(region->backing,(ULONG)offset,FALSE,&physical);

            if (rc < 0) return 3;
            if (physical == BUFFER_PAGE_NONE && write) {
                BUFFER_SHARED_PAGE *zero = buffer_zero_record();

                /* A present zero leaf will be replaced in place. Validate
                 * its own VM fences before publishing the new data page. */
                if (!kaspace_materialization_change(space->backend,(VADDR)page,
                                                    USER_PAGE_SIZE,region->prot))
                    return 2;
                if (zero && !kaspace_file_revoke(fileback_identity(region->backing),(ULONG)offset,
                                                (ULONG)offset + USER_PAGE_SIZE,zero,
                                                space->backend,(VADDR)page))
                    return 2;
                rc = fileback_shared_page(region->backing,(ULONG)offset,TRUE,&physical);
                if (rc < 0) return rc == ENSMEM ? 2 : 3;
            }
            if (physical == BUFFER_PAGE_NONE) physical = buffer_zero_page();
            if (physical == BUFFER_PAGE_NONE) return 2;
#if CONF_WITH_CDIS_SURFACES && ARCH_ARM
            if (write) {
                int handled = aspace_handle_watched_write(space->backend, va, access);
                if (handled >= 0) return handled;
                buffer_shared_written(physical);
            }
#endif
            return aspace_fault_shared(space->backend,va,physical,region->prot);
        }
        return aspace_fault_file(space->backend, va, region->backing, (ULONG)offset,
                region->prot, (access & ASPACE_PROT_WRITE) != 0);
    }
    return aspace_fault_in(space->backend, va, region->prot) ? 1 : 2;
}

int kaspace_mmap_fault(KASPACE *space, UQUAD address, UWORD access)
{
    MMAP_REGION *region = mmap_find(space, address);
    if (!region) return -1;
    if (!(region->prot & ASPACE_PROT_USER) || (access & ~region->prot)) return 0;
    return mmap_back(space, region, (VADDR)address, access);
}

int kaspace_mmap_demand_page(KASPACE *space, UQUAD address, UWORD access)
{
    MMAP_REGION *region = mmap_find(space, address);
    VADDR va;
    if (!region) return -1;
    if (!(region->prot & ASPACE_PROT_USER) || (access & ~region->prot)) return 0;
    va = (VADDR)address;
    if (!pending_backing_allowed(space,va&~(VADDR)(USER_PAGE_SIZE-1),USER_PAGE_SIZE,region->prot)) return 0;
#if CONF_WITH_PRIVATE_CLONE
    {
        int result = aspace_cow_fault(space->backend, va, access);
        if (result >= 0) return result;
    }
#endif
#if CONF_WITH_CDIS_SURFACES && ARCH_ARM
    if (fileback_is_shared(region->backing)) {
        int handled = aspace_handle_watched_write(space->backend, va, access);
        if (handled >= 0) return handled;
    }
#endif
    if (aspace_translate(space->backend, va, NULL, NULL) &&
        !((access & ASPACE_PROT_WRITE) && aspace_file_cow(space->backend, va)))
        return 0;
    return mmap_back(space, region, va, access);
}

void kaspace_shutdown_file_mappings(void)
{
    KASPACE *space=spaces?kaspace_share(spaces):NULL;
    while (space) {
        KASPACE *next=space->next?kaspace_share(space->next):NULL;
        MMAP_REGION **link = &space->mmap.regions, *region;
        if (!kaspace_mutation_begin(space)) { kaspace_put(space);space=next;continue; }
        while ((region = *link)) {
            if (!region->backing ||
                !aspace_release_lazy(space->backend, region->address, region->length)) {
                link = &region->next;
                continue;
            }
            *link = region->next;
            space->mmap.bytes -= region->length;
            if (region->image)
                space->mmap.image_bytes -= region->length;
            kaspace_mmap_adjust_scan(region, region->next);
            fileback_put(region->backing);
            kfree(region);
        }
        kaspace_mutation_end(space);
        kaspace_put(space);space=next;
    }
    fileback_reap();
}
#endif

void kaspace_put(KASPACE *space)
{
    KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_MAPPING);
    if (!space) { kowner_leave(&guard);return; }
    if(!space->refs)panic("ASPACE reference underflow");
    if (--space->refs) { kowner_leave(&guard);return; }
#if CONF_WITH_CUIS && CONF_WITH_CDIS_SURFACES
    if (shared_scan.space == space) scan_space(space->next);
#endif
    {
        KASPACE **link;
        for (link = &spaces; *link; link = &(*link)->next)
            if (*link == space) { *link = space->next; break; }
    }
    kowner_leave(&guard);
    kowner_assert_unlocked();
    aspace_destroy(space->backend);
#if CONF_WITH_PRIVATE_CLONE
    while (space->leases) {
        KASPACE_LEASE *lease=space->leases;
        if (!lease->private_snapshot) panic("last root released with external reservation owner");
        space->leases=lease->next;kfree(lease);
    }
#endif
    kfree(space->heap.blocks);
#if CONF_WITH_MMAP
    while (space->mmap.regions) {
        MMAP_REGION *region = space->mmap.regions;
        space->mmap.regions = region->next;
        fileback_put(region->backing);
        kfree(region);
    }
#endif
    while (space->scopes) {
        KASPACE_SCOPE *scope=space->scopes;
        if (scope->members) panic("last root released with mapping members");
        space->scopes=scope->next;kfree(scope);
    }
    kfree(space);
}

#if CONF_WITH_PRIVATE_CLONE
BOOL kaspace_has_captured_lazy(const KASPACE *source)
{
    const KASPACE_LEASE *lease;
    if (!source) return TRUE;
    for (lease=source->leases;lease;lease=lease->next)
        if (lease->reservation_ticket && lease->captured && lease->held && !lease->revoked &&
            (lease->reservation_flags & KASPACE_RESERVATION_LAZY)) return TRUE;
    return FALSE;
}

/* Install only authenticated logical extents. No source owner, physical alias,
 * consumed cleanup ticket or expanded retirement fence crosses the clone. */
static LONG clone_capture_range(KASPACE *copy,const KASPACE_LEASE *source,
                                VADDR address,VADDR bytes,UWORD rights)
{
    KASPACE_LEASE *lease,**at;
    UQUAD birth;
    for (lease=copy->leases;lease;lease=lease->next)
        if (lease->exact_address==address && lease->exact_bytes==bytes &&
            lease->reservation_rights==rights &&
            lease->reservation_flags==source->reservation_flags) return E_OK;
    if (lease_ids==~(UQUAD)0 || reservation_tickets==~(UQUAD)0 ||
        !(birth=kaspace_reservation_next())) return ENSMEM;
    lease=kalloc(sizeof(*lease));
    if (!lease) return ENSMEM;
    memset(lease,0,sizeof(*lease));
    lease->identity=++lease_ids;lease->reservation_ticket=++reservation_tickets;
    lease->space=copy;
    lease->first=address&~(VADDR)(USER_PAGE_SIZE-1);
    lease->last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
    lease->exact_address=address;lease->exact_bytes=bytes;
    lease->reservation_id=birth;lease->reservation_rights=rights;
    lease->reservation_flags=source->reservation_flags;
    lease->access=source->access&rights;lease->held=lease->captured=TRUE;
    lease->private_snapshot=TRUE;
    /* Preserve source witness precedence for exact-info/lazy queries. */
    for (at=&copy->leases;*at;at=&(*at)->next) { }
    *at=lease;
    return E_OK;
}

static LONG clone_captures(const KASPACE *source,KASPACE *copy)
{
    const KASPACE_LEASE *lease;
    for (lease=source->leases;lease;lease=lease->next) {
        VADDR page,last,run=0,end;
        BOOL in_run=FALSE;
        UWORD rights;
        if (!lease->reservation_ticket || !lease->captured || !kaspace_lease_valid(lease)) continue;
        rights=lease->reservation_rights; /* the immutable captured ceiling */
        page=lease->exact_address&~(VADDR)(USER_PAGE_SIZE-1);
        last=(lease->exact_address+lease->exact_bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
        end=lease->exact_address+lease->exact_bytes;
        for (;;) {
            KASPACE_RESERVATION_INFO ordinary;
            BOOL represented=reservation_lookup((KASPACE *)source,page,USER_PAGE_SIZE,&ordinary,FALSE);
            LONG error;
#if CONF_WITH_MMAP
            if (!represented && aspace_file_cow(source->backend,page)) return EACCDN;
#endif
            /* Heap/mmap already copies its exact logical owner and FILE_BACKING.
             * A captured witness must not become anonymous backing over it. */
            if (!represented && !in_run) {
                run=page<lease->exact_address?lease->exact_address:page;in_run=TRUE;
            }
            if (in_run && (represented || page==last)) {
                VADDR finish=represented?page:end;
                if (finish>run) {
                    error=clone_capture_range(copy,lease,run,finish-run,rights);
                    if (error) return error;
                }
                in_run=FALSE;
            }
            if (page==last) break;
            page+=USER_PAGE_SIZE;
        }
    }
    return E_OK;
}
#endif

static LONG clone_prepared(const KASPACE *source, KASPACE **result)
{
#if CONF_WITH_PRIVATE_CLONE
    KASPACE *copy;
    LONG error = ENSMEM;
    if (!source || !result || *result) return EINVAL;
    {
        const KASPACE_LEASE *lease;
        for(lease=source->leases;lease;lease=lease->next)
            if(lease->copying)return EACCDN;
    }
    /* A surviving subrange hold does not own the rest of a consumed snapshot
     * cleanup fence. Keep COW usable for that hold, but do not copy the whole
     * backend until final retirement removes the unowned resident leaves. */
    if (pending_overlap((KASPACE *)source,0,USER_VA_LIMIT)) return EACCDN;
    copy = kalloc(sizeof(*copy));
    if (!copy) return ENSMEM;
    memset(copy,0,sizeof(*copy));
    copy->refs = 1;
    if (source->heap.count) {
        if (source->heap.count > ~(ULONG)0 / sizeof(*copy->heap.blocks)) goto failed;
        copy->heap.blocks = kalloc(source->heap.count * sizeof(*copy->heap.blocks));
        if (!copy->heap.blocks) goto failed;
        memcpy(copy->heap.blocks, source->heap.blocks, source->heap.count * sizeof(*copy->heap.blocks));
        copy->heap.count = copy->heap.capacity = source->heap.count;
        {
            ULONG i;
            for (i=0;i<copy->heap.count;i++) {
                copy->heap.blocks[i].scope=NULL;
                if (!(copy->heap.blocks[i].reservation=kaspace_reservation_next())) goto failed;
            }
        }
    }
#if CONF_WITH_MMAP
    {
        MMAP_REGION *region, **tail = &copy->mmap.regions;
        for (region = source->mmap.regions; region; region = region->next) {
            MMAP_REGION *cloned = kalloc(sizeof(*cloned));
            if (!cloned) goto failed;
            *cloned = *region; cloned->next = NULL;
            cloned->scope=NULL;
            if (!(cloned->reservation=kaspace_reservation_next())) { kfree(cloned); goto failed; }
            if (cloned->backing && !fileback_try_hold(cloned->backing)) {
                kfree(cloned); error = EAGAIN; goto failed;
            }
            *tail = cloned; tail = &cloned->next;
        }
        copy->mmap.bytes = source->mmap.bytes;
        copy->mmap.image_bytes = source->mmap.image_bytes;
    }
#endif
    error=clone_captures(source,copy);
    if (error) goto failed;
    /* Revalidate after all allocation/backing callbacks. The source mutation
     * admission prevents mapping changes; retired owner scopes still revoke
     * the operation before any backend write-protection. */
    if(pending_overlap((KASPACE *)source,0,USER_VA_LIMIT)) { error=EACCDN;goto failed; }
    /* All generic allocations precede backend source write-protection. */
    error = aspace_clone(source->backend, &copy->backend);
    if (error) goto failed;
    {
        KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_MAPPING);
        copy->next=spaces;spaces=copy;
        kowner_leave(&guard);
    }
    *result = copy;
    return E_OK;
failed:
    while (copy->leases) {
        KASPACE_LEASE *lease=copy->leases;
        copy->leases=lease->next;kfree(lease);
    }
    kfree(copy->heap.blocks);
#if CONF_WITH_MMAP
    while (copy->mmap.regions) {
        MMAP_REGION *region = copy->mmap.regions;
        copy->mmap.regions = region->next;
        fileback_put(region->backing); kfree(region);
    }
#endif
    kfree(copy);
    return error;
#else
    (void)source;
    if (result) *result = NULL;
    return EINVFN;
#endif
}

LONG kaspace_clone(const KASPACE *source,KASPACE **result)
{
#if CONF_WITH_PRIVATE_CLONE
    KASPACE *held=NULL;
    KASPACE_LEASE *lease;
    LONG error;
    KOWNER_GUARD guard;
    if(!source || !result || *result)return EINVAL;
    kowner_enter(&guard,KOWNER_MAPPING);
    for(lease=source->leases;lease && !lease->copying;lease=lease->next) { }
    if(!lease && !kaspace_mutation_busy(source) &&
       !pending_overlap((KASPACE *)source,0,USER_VA_LIMIT)) {
        held=kaspace_share((KASPACE *)source);
        if(held && !kaspace_mutation_begin(held))panic("clone mapping admission changed");
    }
    kowner_leave(&guard);
    if(!held)return EACCDN;
    error=clone_prepared(source,result);
    kaspace_mutation_end(held);
    kaspace_put(held);
    return error;
#else
    return clone_prepared(source,result);
#endif
}

#include "kaspace_permission.h"

#if CONF_WITH_SHARED_VM_PEXEC && CONF_WITH_PRIVATE_CLONE_TEST
#include "shared_pexec_test.h"

void kaspace_shared_snapshot(const ASPACE *current,SHARED_PEXEC_SNAPSHOT *out)
{
    const KASPACE *space;
    for(space=spaces;space;space=space->next) {
        const KASPACE_LEASE *lease;ULONG i;
        out->count[SP_SPACES]++;out->count[SP_SPACE_REFS]+=space->refs;
        aspace_shared_snapshot(space->backend,out);
        for(lease=space->leases;lease;lease=lease->next) {
            out->count[SP_LEASES]++;
            if(lease->reservation_ticket) out->count[SP_RESERVATION_HOLDS]++;
            if(lease->retire_bytes) out->count[SP_FENCES]++;
        }
        out->count[SP_HEAP_RESERVATIONS]+=space->heap.count;
        for(i=0;i<space->heap.count;i++)
            if(space->heap.blocks[i].flags&KASPACE_HEAP_RETIRED) out->count[SP_RETIRED_HEAP]++;
        if(space->heap.blocks) out->count[SP_VECTOR_BLOCKS]++;
        out->count[SP_VECTOR_BYTES]+=(uint64_t)space->heap.capacity*sizeof(*space->heap.blocks);
#if CONF_WITH_MMAP
        {
            const MMAP_REGION *region;
            for(region=space->mmap.regions;region;region=region->next) {
                out->count[SP_MMAP_REGIONS]++;
                if(space->backend==current) out->count[SP_CURRENT_MMAP]++;
            }
        }
#else
        UNUSED(current);
#endif
    }
}
#endif
