/* Backing behavior of hosted fixtures that model no shared file provider. */
#if CONF_WITH_MMAP
LONG fileback_get_shared(LONG handle, BOOL write, FILE_BACKING **backing)
{
    (void)handle; (void)write;
    *backing = NULL;
    return EOPNOTSUPP;
}

BOOL fileback_is_shared(const FILE_BACKING *backing)
{
    (void)backing;
    return FALSE;
}

BOOL fileback_shared_writable(const FILE_BACKING *backing)
{
    (void)backing;
    return FALSE;
}

BOOL fileback_matches(const FILE_BACKING *backing, const void *identity)
{
    (void)backing; (void)identity;
    return FALSE;
}

const void *fileback_identity(const FILE_BACKING *backing)
{
    (void)backing;
    abort();
    return NULL;
}

BOOL fileback_hole(FILE_BACKING *backing, ULONG offset, ULONG length)
{
    (void)backing; (void)offset; (void)length;
    return FALSE;
}

BOOL fileback_in_live_range(const FILE_BACKING *backing, ULONG offset)
{
    (void)backing; (void)offset;
    return TRUE;
}

BOOL fileback_current(const FILE_BACKING *backing)
{
    (void)backing;
    return TRUE;
}

LONG fileback_shared_page(FILE_BACKING *backing, ULONG offset, BOOL write, PADDR *physical)
{
    (void)backing; (void)offset; (void)write; (void)physical;
    abort();
    return EOPNOTSUPP;
}

#if defined(TEST_MODEL_NO_SHARED_PTES)
int aspace_fault_shared(ASPACE *as, VADDR va, PADDR physical, UWORD prot)
{
    (void)as; (void)va; (void)physical; (void)prot;
    abort();
    return 3;
}

PADDR buffer_zero_page(void) { abort(); return BUFFER_PAGE_NONE; }
BUFFER_SHARED_PAGE *buffer_zero_record(void) { abort(); return NULL; }
BOOL buffer_is_zero_page(PADDR physical) { (void)physical; return FALSE; }
#if CONF_WITH_CDIS_SURFACES && ARCH_ARM
int aspace_handle_watched_write(ASPACE *as, VADDR va, UWORD access)
{
    (void)as; (void)va; (void)access;
    abort();
}

void buffer_shared_written(PADDR physical) { (void)physical; abort(); }
#endif
#endif
#endif
