/* Real KPROC runtime ownership and MMU/allocator, with hosted physical
 * providers. (#1018 removed the interpreted shared-VM staging it once held.) */
#define TEST_PHYSICAL_PAGES 2048 /* actual 8 MiB RAM, including production reserve */
#define main borrow_regression_main
#include "procmem_borrow.c"
#undef main
#include "../bdos/kproc.c"
WORD bootdev=2;
#if KPROC_LEGACY_PRG && CONF_WITH_IMAGE_POLICY_TEST
static void legacy_image_policy(void)
{
    KPROC source={0};
    static struct { PD pd;UBYTE text[TEST_PAGE]; } legacy;
    PD *pd;
    KPROC_IMAGE_POLICY first,second;
    ULONG metadata=metadata_live,ram=physical_live;
    pd=&legacy.pd;memset(&legacy,0,sizeof(legacy));
    source.pd=pd;source.references=1;source.number=301;kproc_list=&source;
    source.user_start=(UBYTE *)pd;source.user_end=(UBYTE *)(&legacy+1);kproc_mark_legacy(pd);
    pd->p_tbase=PTR_TO_USERPTR_UNCHECKED((UBYTE *)(pd+1));pd->p_tlen=128;
    CHECK(kproc_record_legacy_text(pd,128) && source.legacy_text_entry==(VADDR)(uintptr_t)(pd+1));
    CHECK(!source.entry); /* Classic launcher enters the TPA directly. */
    source.aspace=aspace_create();source.active_space=kaspace_adopt(source.aspace);source.started=TRUE;
    CHECK(source.aspace && source.active_space && kproc_image_policy_capture(&source,&first)==E_OK);
    CHECK(first.legacy && first.legacy_text_recorded && first.legacy_text_bytes==128 &&
          first.entry==(VADDR)(uintptr_t)(pd+1) && !first.has_image && !first.program.nseg);
    /* Writable public fields do not change the immutable loader snapshot. */
    pd->p_tbase=0;pd->p_tlen=0;
    CHECK(kproc_image_policy_capture(&source,&second)==E_OK && !memcmp(&first,&second,sizeof(first)));
    CHECK(!kproc_record_legacy_text(pd,0) && source.legacy_text_entry==first.entry);
    kproc_list=NULL;kaspace_put(source.active_space);
    CHECK(metadata_live==metadata && physical_live==ram);
    puts("Immutable PRG policy: authenticated loader entry/text, unchanged by writable basepage fields, exact cleanup: PASS");
}
#endif
/* Scheduling is modeled here; native regression checks owner/ticket nesting. */
void ksched_cleanup_begin(KSCHED_CLEANUP_SCOPE *scope)
{ CHECK(!scope->active);scope->active=TRUE; }
void ksched_cleanup_end(KSCHED_CLEANUP_SCOPE *scope)
{ CHECK(scope->active);scope->active=FALSE; }
BOOL ksched_wait_ready(BOOL (*ready)(void *),void *argument)
{ CHECK(ready(argument));return TRUE; }
struct kthread { KPROC *process;KASPACE *space;KTHREAD *next; };
KPROC *kthread_process(const KTHREAD *thread) {return thread->process;}
KASPACE *kthread_aspace(const KTHREAD *thread) {return thread->space;}
KTHREAD **kthread_next_link(KTHREAD *thread) {return &thread->next;}
static UBYTE image_file_token;
static ULONG image_file_refs;
#define IMAGE_FILE ((FILE_BACKING *)&image_file_token)

LONG fileback_read(FILE_BACKING *backing,ULONG offset,void *buffer,ULONG size)
{
    CHECK(backing == IMAGE_FILE && offset < 2 * TEST_PAGE && size == TEST_PAGE);
    memset(buffer, 7, size);
    return E_OK;
}
#if CONF_WITH_MMAP
void fileback_put(FILE_BACKING *backing)
{
    if (backing) {
        CHECK(backing == IMAGE_FILE && image_file_refs);
        image_file_refs--;
    }
}
void fileback_put_page(FILE_BACKING *backing) { fileback_put(backing); }
void fileback_hold(FILE_BACKING *backing)
{
    if (backing) {
        CHECK(backing == IMAGE_FILE);
        image_file_refs++;
    }
}
BOOL fileback_try_hold(FILE_BACKING *backing) { fileback_hold(backing);return TRUE; }
LONG fileback_get(LONG handle,FILE_BACKING **backing)
{ (void)handle;(void)backing;abort();return EIHNDL; }
ULONG fileback_size(const FILE_BACKING *backing) { (void)backing;abort();return 0; }

#if CONF_WITH_ELF_SHARED
LONG fileback_read_image(FILE_BACKING *backing, ULONG offset, void *buffer, ULONG size)
{
    (void)backing;
    (void)offset;
    (void)buffer;
    (void)size;
    abort(); /* The segment-order fixture only maps anonymous pages. */
}

static void image_load_order(void)
{
    static const unsigned orders[][3] = { {0, 1, 2}, {2, 1, 0}, {0, 2, 1} };
    const VADDR base = PTOS_MMAP_BASE;
    const DL_LOAD segments[] = {
        { .address = base, .memsz = TEST_PAGE + TEST_PAGE / 2, .flags = DL_PF_R | DL_PF_W },
        { .address = base + TEST_PAGE + TEST_PAGE / 2, .offset = TEST_PAGE / 2,
          .memsz = 2 * TEST_PAGE, .flags = DL_PF_R | DL_PF_W },
        { .address = base + 3 * TEST_PAGE + TEST_PAGE / 2, .offset = TEST_PAGE / 2,
          .memsz = TEST_PAGE + TEST_PAGE / 2, .flags = DL_PF_R | DL_PF_W }
    };
    ULONG metadata = metadata_live, ram = physical_live;
    unsigned order;

    for (order = 0; order < ARRAY_SIZE(orders); order++) {
        KPROC process = {0};
        DL_IMAGE plan = {0};
        PROG_LAYOUT layout;
        KASPACE_MMAP *mmap;
        unsigned i;

        process.pending_as = aspace_create();
        process.pending_space = kaspace_adopt(process.pending_as);
        CHECK(process.pending_space);
        plan.nload = ARRAY_SIZE(segments);
        for (i = 0; i < plan.nload; i++)
            plan.loads[i] = segments[orders[order][i]];
        CHECK(image_map_backed(&process, NULL, &plan, 0, TRUE, &layout) == E_OK);
        CHECK(layout.nseg == plan.nload);
        for (i = 0; i < layout.nseg; i++)
            CHECK(layout.seg[i].vaddr == plan.loads[i].address);

        mmap = kaspace_mmap(process.pending_space);
        CHECK(mmap->bytes == 5 * TEST_PAGE && mmap->image_bytes == mmap->bytes);
        for (i = 0; i < 5; i++) {
            VADDR page = base + i * TEST_PAGE;
            UBYTE value;

            CHECK(!aspace_translate(process.pending_as, page, NULL, NULL));
            CHECK(kaspace_mmap_demand_page(process.pending_space, page, ASPACE_PROT_WRITE) == 1);
            CHECK(aspace_copy_from_user(process.pending_as, &value, page, 1) && value == 0);
        }
        kaspace_put(process.pending_space);
        CHECK(metadata_live == metadata && physical_live == ram);
    }
    puts("ELF PT_LOAD order: shared BSS boundaries, lazy allocation and accounting: PASS");
}
#endif

static void shared_image_mappings(void)
{
    KPROC owner = {0}, peer = {0};
    PD pd = {0};
    VADDR image = PTOS_MMAP_BASE, ordinary = image + 4 * TEST_PAGE;
    ULONG metadata = metadata_live, ram = physical_live;
    UWORD rights = ASPACE_PROT_USER | ASPACE_PROT_WRITE;

    owner.aspace = aspace_create();
    owner.active_space = kaspace_adopt(owner.aspace);
    CHECK(owner.active_space);
    CHECK(kaspace_mmap_insert_image(owner.active_space, image, 3 * TEST_PAGE,
                                    rights, NULL, 0) == E_OK);
    owner.has_image = TRUE;
    owner.layout.nseg = 1;
    owner.layout.seg[0].memsz = 3 * TEST_PAGE;
    owner.lim_data = TEST_PAGE;
    owner.lim_core = 4 * TEST_PAGE;
    CHECK(heap_malloc_bytes(&owner) == 0 && alloc_room(&owner) == TEST_PAGE);

    peer.pd = &pd;
    peer.number = 1;
    peer.aspace = owner.aspace;
    peer.active_space = kaspace_share(owner.active_space);
    kproc_list = &peer;
    CHECK(!peer.image_backed && do_munmap(&pd, image, TEST_PAGE, 0, 0, FALSE) == EACCDN);
    CHECK(do_mprot(&pd, image + TEST_PAGE, TEST_PAGE, PROT_READ) == E_OK);
    CHECK(do_munmap(&pd, image + TEST_PAGE, TEST_PAGE, 0, 0, FALSE) == EACCDN);
    CHECK(kaspace_mmap_insert(owner.active_space, ordinary, TEST_PAGE, rights, NULL, 0) == E_OK);
    CHECK(heap_malloc_bytes(&owner) == TEST_PAGE && alloc_room(&owner) == 0);
    CHECK(do_munmap(&pd, ordinary, TEST_PAGE, 0, 0, FALSE) == E_OK);
    CHECK(heap_malloc_bytes(&owner) == 0 && alloc_room(&owner) == TEST_PAGE);
    kproc_list = NULL;
    kaspace_put(peer.active_space);
    kaspace_put(owner.active_space);
    CHECK(metadata_live == metadata && physical_live == ram);
    puts("Shared ELF image mappings: canonical unmap protection across Mprot splits and allocation limits: PASS");
}

#if CONF_WITH_ELF_SHARED && CONF_WITH_PRIVATE_CLONE
static void fork_then_share_image(void)
{
    KPROC source = {0}, forked = {0}, peer = {0};
    PD source_pd = {0}, forked_pd = {0};
    struct private_image_snapshot snapshot = {0};
    KASPACE_RESERVATION_INFO info;
    VADDR relro = PTOS_MMAP_BASE, file = relro + TEST_PAGE, bss = file + TEST_PAGE;
    UWORD rw = ASPACE_PROT_USER | ASPACE_PROT_WRITE;
    ULONG metadata = metadata_live, ram = physical_live;
    UBYTE value = 42, result;

    source.pd = &source_pd;
    source.number = 1;
    source.aspace = aspace_create();
    source.active_space = kaspace_adopt(source.aspace);
    CHECK(source.active_space);
    CHECK(kaspace_mmap_insert_image(source.active_space, relro, 2 * TEST_PAGE,
                                    rw, IMAGE_FILE, 0) == E_OK);
    CHECK(kaspace_mmap_insert_image(source.active_space, bss, TEST_PAGE, rw, NULL, 0) == E_OK);
    kproc_list = &source;
    CHECK(do_mprot(&source_pd, relro, TEST_PAGE, PROT_READ) == E_OK);
    CHECK(kaspace_mmap_demand_page(source.active_space, file, 0) == 1);
    CHECK(aspace_file_cow(source.aspace, file));

    CHECK(kaspace_clone(source.active_space, &forked.active_space) == E_OK);
    forked.aspace = kaspace_backend(forked.active_space);
    forked.pd = &forked_pd;
    forked.number = 2;
    forked.references = 1;
    forked.clone_guarded = TRUE;
    forked.user_start = procmem_alloc(TEST_PAGE, 0);
    forked.env_start = procmem_alloc(TEST_PAGE, 0);
    CHECK(forked.user_start && forked.env_start);
    forked.user_end = forked.user_start + TEST_PAGE;
    forked.env_end = forked.env_start + TEST_PAGE;
    forked.tpa_gen = procmem_gen(forked.user_start);
    forked.env_gen = procmem_gen(forked.env_start);
    CHECK(procmem_set_owner(forked.user_start, &forked_pd) &&
          procmem_set_owner(forked.env_start, &forked_pd));
    CHECK(aspace_map_procmem(forked.aspace, (VADDR)(uintptr_t)forked.user_start, TEST_PAGE, rw));
    CHECK(aspace_map_procmem(forked.aspace, (VADDR)(uintptr_t)forked.env_start, TEST_PAGE, rw));
    snapshot.has_image = snapshot.image_backed = TRUE;
    snapshot.layout.nseg = 1;
    snapshot.layout.seg[0].vaddr = relro;
    snapshot.layout.seg[0].memsz = 3 * TEST_PAGE;
    forked.private_image = &snapshot;
    private_image_commit(&forked);

    peer.number = 3;
    peer.mapping_preparation = MAPPING_PREPARED;
    kproc_list = &forked;
    CHECK(kproc_shared_dependencies_prepare(&peer, &forked) == E_OK && peer.shared_inherited);
    CHECK(kproc_reservation_info(&forked_pd, file, TEST_PAGE, &info) == E_OK && info.rights == rw);
    CHECK(aspace_file_cow(forked.aspace, file));
    CHECK(!aspace_translate(forked.aspace, bss, NULL, NULL));
    CHECK(kaspace_mmap_demand_page(peer.shared_inherited->space, relro, ASPACE_PROT_WRITE) == 0);
    CHECK(kaspace_mmap_demand_page(peer.shared_inherited->space, file, ASPACE_PROT_WRITE) == 1);
    CHECK(aspace_copy_to_user(forked.aspace, file, &value, 1));
    CHECK(aspace_copy_from_user(source.aspace, &result, file, 1) && result == 7);
    CHECK(kaspace_mmap_demand_page(peer.shared_inherited->space, bss, ASPACE_PROT_WRITE) == 1);
    CHECK(aspace_copy_from_user(forked.aspace, &result, bss, 1) && result == 0);
    CHECK(aspace_copy_to_user(forked.aspace, bss, &value, 1));
    CHECK(kproc_reservation_info(&forked_pd, relro, 3 * TEST_PAGE, &info) == EACCDN);

    kproc_shared_exec_abort(&peer);
    kproc_list = NULL;
    CHECK(forked.references == 1);
    kaspace_put(forked.active_space);
    kaspace_put(source.active_space);
    CHECK(procmem_free(forked.user_start) && procmem_free(forked.env_start));
    CHECK(!image_file_refs && metadata_live == metadata && physical_live == ram);
    puts("Fork then shared image clone: RELRO, writable file COW and untouched BSS: PASS");
}
#endif
#endif
#if defined(BORROW_GENERIC)
void aspace_hw_drop_tables(PADDR root,const PADDR *pages,ULONG count)
{
    struct modeled_root *r=(void *)(uintptr_t)root;ULONG i,j;
    for(i=0;i<r->count;) {
        for(j=0;j<count && r->groups[i].table!=pages[j];j++) ;
        if(j<count) {memmove(&r->groups[i],&r->groups[i+1],(--r->count-i)*sizeof(r->groups[0]));}
        else i++;
    }
}
#endif
static ULONG retired_allocation_notifications;
static void retired_allocation_freed(void *token)
{ CHECK(token==&retired_allocation_notifications);retired_allocation_notifications++; }
static void retiring_construction_borrows(void)
{
    unsigned running;
    for(running=0;running<2;running++) {
        KPROC owner={0};PD owner_pd={0};ASPACE *as;KASPACE *space,*peer;
        KASPACE_RESERVATION_HOLD held={0};KASPACE_RESERVATION_INFO info={0};
        PROCMEM_STATS before,after;void *block,*released=NULL;
        ULONG metadata=metadata_live,ram=physical_live,notices=retired_allocation_notifications;
        procmem_stats(&before);as=aspace_create();space=kaspace_adopt(as);peer=kaspace_share(space);
        CHECK(as && space && peer);selected_root=aspace_root(as);
        block=procmem_alloc(2*TEST_PAGE,0);CHECK(block && procmem_set_owner(block,&owner_pd));
        CHECK(procmem_on_free(block,retired_allocation_freed,&retired_allocation_notifications));
        CHECK(aspace_map_procmem(as,(VADDR)(uintptr_t)block,2*TEST_PAGE,ASPACE_PROT_WRITE));
        owner.pd=&owner_pd;owner.aspace=as;owner.active_space=space;
        owner.borrowed[0].va=(VADDR)(uintptr_t)block;owner.borrowed[0].bytes=2*TEST_PAGE;
        owner.borrowed[0].generation=procmem_gen(block);
        if(running) {
            CHECK(aspace_duplicate_borrow(as,(VADDR)(uintptr_t)block,2*TEST_PAGE));
            info.address=(VADDR)(uintptr_t)block;info.bytes=2*TEST_PAGE;
            info.identity=kaspace_reservation_next();info.rights=ASPACE_PROT_USER|ASPACE_PROT_WRITE;
            CHECK(kaspace_reservation_hold_captured(space,&info,info.address,info.bytes,
                        ASPACE_PROT_USER,42,&owner,&held)==E_OK);
        }
        retire_process_borrows(&owner);CHECK(!owner.borrowed[0].bytes);
        retire_process_borrows(&owner); /* consumed exact reference cannot be retired twice */
        procmem_free_owned(&owner_pd,NULL);
        if(running) {
            CHECK(procmem_size(block) && procmem_pins(block)==2 && !procmem_owner(block));
            CHECK(kaspace_retire_borrow(space,(VADDR)(uintptr_t)block,2*TEST_PAGE));
            CHECK(procmem_size(block) && procmem_pins(block)==2 && aspace_translate(as,info.address,NULL,NULL));
            CHECK(kaspace_reservation_release(&held,&released) && released==&owner);
        }
        CHECK(!procmem_size(block) && !aspace_translate(as,(VADDR)(uintptr_t)block,NULL,NULL));
        CHECK(retired_allocation_notifications==notices+1);
        procmem_stats(&after);CHECK(after.live_allocs==before.live_allocs && after.free_pages==before.free_pages);
        /* The independent same-root peer remains alive: root destruction did
         * not hide a pin or allocation leak. Cached tables remain root-owned. */
        kaspace_put(space);CHECK(kaspace_backend(peer)==as);kaspace_put(peer);
        CHECK(metadata_live==metadata && physical_live==ram);
    }
}
#if CONF_WITH_SHARED_VM_PEXEC
/* 68k shared-VM Pexec only (#1018). */
static void supervisor_clone_metadata(void)
{
    KPROC owner={0};PD pd={0};struct shared_exec_regions held={0};
    KASPACE_RESERVATION_INFO info={0};PROCMEM_HOLD_INFO raw;
    ULONG ram=physical_live,metadata=metadata_live;UQUAD free_before=free_pages;
    KPROC_ALLOCATION_HOLD refused={ {0,0,0} };
    owner.pd=&pd;owner.number=234;owner.references=1;owner.clone_guarded=TRUE;
    owner.aspace=aspace_create();owner.active_space=kaspace_adopt(owner.aspace);
    owner.clone_compat=owner.active_space;owner.clone_maps=3;
    owner.user_start=procmem_alloc(TEST_PAGE,0);owner.env_start=procmem_alloc(TEST_PAGE,0);
    CHECK(owner.user_start && owner.env_start);
    owner.user_end=owner.user_start+TEST_PAGE;owner.env_end=owner.env_start+TEST_PAGE;
    owner.tpa_gen=procmem_gen(owner.user_start);owner.env_gen=procmem_gen(owner.env_start);
    CHECK(procmem_set_owner(owner.user_start,&pd) && procmem_set_owner(owner.env_start,&pd));
    CHECK(aspace_borrow(owner.aspace,(VADDR)(uintptr_t)owner.user_start,TEST_PAGE));
    CHECK(aspace_borrow(owner.aspace,(VADDR)(uintptr_t)owner.env_start,TEST_PAGE));
    kproc_list=&owner;held.space=owner.active_space;
    CHECK(kproc_allocation_hold(&pd,owner.user_start,owner.tpa_gen,0,TEST_PAGE,
              ASPACE_PROT_USER,&refused)==EACCDN);
    CHECK(shared_raw(&held,&owner,owner.user_start,owner.tpa_gen)==E_OK);
    CHECK(shared_raw(&held,&owner,owner.env_start,owner.env_gen)==E_OK);
    CHECK(procmem_hold_info(&held.raw[0].token,&raw) && !raw.rights && raw.bytes==TEST_PAGE);
    CHECK(shared_compat_logical(&held,&owner,owner.user_start,owner.tpa_gen,&owner.reservation_birth[0])==E_OK);
    CHECK(shared_compat_logical(&held,&owner,owner.env_start,owner.env_gen,&owner.reservation_birth[1])==E_OK);
    CHECK(!owns_top_stack(&owner));
    CHECK(kproc_reservation_info(&pd,USER_STACK_TOP-TEST_PAGE,TEST_PAGE,&info)==EACCDN);
    CHECK(kaspace_reservation_info(owner.active_space,(VADDR)(uintptr_t)owner.user_start,TEST_PAGE,&info));
    CHECK(!info.rights && (info.flags&KASPACE_RESERVATION_INACCESSIBLE));
    {
        KTHREAD sibling={&owner,owner.active_space,NULL};
        owner.started=TRUE;owner.threads=&sibling;
        kproc_clone_commit_sibling(&owner,&sibling);
        CHECK(!owns_top_stack(&owner) && !owner.clone_top_stack);
        /* An ordinary image's original stack survives its first and later
         * SAME_PROCESS publications; a generic source never gains one. */
        owner.clone_guarded=FALSE;
        CHECK(kproc_reservation_info(&pd,USER_STACK_TOP-TEST_PAGE,TEST_PAGE,&info)==E_OK);
        kproc_clone_commit_sibling(&owner,&sibling);
        CHECK(owns_top_stack(&owner) && owner.clone_top_stack);
        CHECK(kproc_reservation_info(&pd,USER_STACK_TOP-2*TEST_PAGE,TEST_PAGE,&info)==E_OK);
        kproc_clone_commit_sibling(&owner,&sibling);
        CHECK(owns_top_stack(&owner));
        owner.threads=NULL;owner.started=FALSE;
    }
    {
        KPROC target={0};PD target_pd={0};unsigned prefix;LONG error;
        target.pd=&target_pd;target.number=235;target.references=1;
        target.mapping_preparation=MAPPING_PREPARED;
        for(prefix=1;prefix<16;prefix++) {
            ULONG before=metadata_live,refs=owner.references;
            PROCMEM_STATS a,b;procmem_stats(&a);
            fail_metadata=allocation_call+prefix;
            error=kproc_shared_dependencies_prepare(&target,&owner);fail_metadata=0;
            if(!error) kproc_shared_exec_abort(&target);
            else CHECK(error==ENSMEM && !target.shared_inherited);
            procmem_stats(&b);
            CHECK(metadata_live==before && owner.references==refs &&
                a.live_allocs==b.live_allocs && a.free_pages==b.free_pages);
            if(!error) break;
        }
        CHECK(prefix>4 && prefix<16 && !target.shared_inherited);
    }
    while(held.nlogical) CHECK(kproc_reservation_release(&held.logical[--held.nlogical]));
    while(held.nraw) CHECK(kproc_allocation_release(&held.raw[--held.nraw]));
    CHECK(owner.references==1);kproc_list=NULL;
    aspace_unborrow(owner.aspace,(VADDR)(uintptr_t)owner.user_start,TEST_PAGE);
    aspace_unborrow(owner.aspace,(VADDR)(uintptr_t)owner.env_start,TEST_PAGE);
    CHECK(procmem_free(owner.user_start) && procmem_free(owner.env_start));
    kaspace_put(owner.active_space);
    CHECK(ram==physical_live && metadata==metadata_live && free_before==free_pages);
    puts("Production generic-clone metadata: USER hold rejected, exact no-access lifetime, no phantom top stack and final conservation: PASS (host MMU)");
}
#endif
int main(void)
{
    KPROC source={0};PD source_pd={0};
    window_phys=(PADDR)(uintptr_t)window;free_pages=WINDOW_PAGES;
#if KPROC_LEGACY_PRG && CONF_WITH_IMAGE_POLICY_TEST
    legacy_image_policy();
#endif
    retiring_construction_borrows();
#if CONF_WITH_MMAP
    shared_image_mappings();
#if CONF_WITH_ELF_SHARED
    image_load_order();
#endif
#if CONF_WITH_ELF_SHARED && CONF_WITH_PRIVATE_CLONE
    fork_then_share_image();
#endif
#endif
#if CONF_WITH_SHARED_VM_PEXEC
    supervisor_clone_metadata();
#endif
    source.number=123;source.references=1;
    source.pd=&source_pd;source.aspace=aspace_create();source.active_space=kaspace_adopt(source.aspace);
    CHECK(kaspace_member_new(source.active_space,source.number,&source,&source.mapping_members)==E_OK);
    source.allocation_scope=kaspace_member_scope(source.mapping_members);
    {
        struct shared_exec_regions stack_owner={0};UWORD rights=0;
        KASPACE_RESERVATION_INFO info={0};UQUAD before=free_pages;
        source.stack_size=1024UL*1024;source.shared_exec=&stack_owner;
        kproc_list=&source;
        CHECK(kproc_psetlimit(source.pd,PSETLIMIT_STACK,-1)==1024UL*1024);
        CHECK(kproc_psetlimit(source.pd,PSETLIMIT_STACK,1024UL*1024)==1024UL*1024);
        CHECK(kproc_psetlimit(source.pd,PSETLIMIT_STACK,1024UL*1024+TEST_PAGE)==EACCDN);
        CHECK(!lazy_area(&source,USER_STACK_TOP-2*1024UL*1024,&rights));
        CHECK(!lazy_area(&source,USER_STACK_TOP-TEST_PAGE,&rights));
        CHECK(kproc_reservation_info(source.pd,USER_STACK_TOP-TEST_PAGE,TEST_PAGE,&info)==EACCDN);
        CHECK(!back_page(&source,USER_STACK_TOP-2*1024UL*1024,ASPACE_PROT_WRITE));
        CHECK(free_pages==before && source.stack_size==1024UL*1024);
        kproc_list=NULL;source.shared_exec=NULL;source.stack_size=0;
    }
#if CONF_WITH_MMAP && CONF_WITH_SHARED_VM_PEXEC
    {
        struct shared_exec_regions retained={0};void *identity=NULL;
        MMAP_REGION *region=kalloc(sizeof(*region));UWORD rights=ASPACE_PROT_USER|ASPACE_PROT_WRITE;
        CHECK(region);memset(region,0,sizeof(*region));
        region->address=PTOS_MMAP_BASE;region->length=TEST_PAGE;region->prot=rights;
        region->backing=(FILE_BACKING *)1;region->reservation=kaspace_reservation_next();
        kaspace_mmap(source.active_space)->regions=region;kaspace_mmap(source.active_space)->bytes=TEST_PAGE;
        source.references=1;kproc_list=&source;retained.space=source.active_space;
        CHECK(shared_logical(&retained,&source,region->address,TEST_PAGE,ASPACE_PROT_USER)==E_OK);
        CHECK(retained.nlogical==1 && source.references==2);
        CHECK(kaspace_materialization_change(source.aspace,region->address,TEST_PAGE,rights));
        CHECK(!kaspace_materialization_change(source.aspace,region->address,TEST_PAGE,ASPACE_PROT_USER));
        CHECK(!kaspace_mapping_can_change(source.aspace,region->address,TEST_PAGE));
        CHECK(kaspace_reservation_release(&retained.logical[0],&identity) && identity==&source);
        kproc_release(&source);CHECK(source.references==1);kproc_list=NULL;
        kaspace_mmap(source.active_space)->regions=NULL;kaspace_mmap(source.active_space)->bytes=0;kfree(region);
    }
#endif
    kaspace_member_release(&source.mapping_members);
    kaspace_put(source.active_space);
    CHECK(!metadata_live && !physical_live);
    puts("Production KPROC runtime ownership: stack limits, retained borrows, mapping owners and exact final reclamation: PASS (host MMU)");
    return 0;
}
