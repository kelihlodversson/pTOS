#ifndef TESTS_ASPACE_UNCLONED_H
#define TESTS_ASPACE_UNCLONED_H

/* MMU fixtures with no anonymous COW leaves. Their page model records the
 * logical permissions directly. File-backed COW uses its own fault hook. */
#if CONF_WITH_PRIVATE_CLONE
BOOL aspace_logical_protection(const ASPACE *as, VADDR address, UWORD *rights)
{
    return aspace_translate(as, address, NULL, rights);
}
int aspace_cow_fault(ASPACE *as, VADDR address, UWORD access)
{
    (void)as; (void)address; (void)access;
    return -1;
}
#endif

#endif
