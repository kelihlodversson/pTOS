/* Production descriptor namespace + SFT close; disk/PROCESS execution modeled. */
#define main legacy_close_fixture_main
#define kproc_file_references_allowed legacy_reference_admission
#define kproc_file_owner_invalidate legacy_invalidate
#define flush legacy_flush
#define CLOSE_FIXTURE_CUSTOM_HEAP
#include "fs_close.c"
#undef CLOSE_FIXTURE_CUSTOM_HEAP
#undef flush
#undef kproc_file_owner_invalidate
#undef kproc_file_references_allowed
#undef main
#include "process_files.h"
#include "kproc.h"
#include "kowner.h"
#include "fpoll_kernel.h"
extern void *malloc(size_t);
extern void free(void *);
struct kproc { PD *pd;UQUAD number;ULONG refs;BOOL dead;PROCESS_FILES files; };
static PD child_pd,other_pd;
static KPROC processes[3];
static unsigned allocations,frees, fail_at = UINT32_MAX;
static BOOL fail_allocation,rebind_retained;
#if CONF_WITH_FPOLL_TIME64
static FS_FILE_REFERENCE poll_pin = FS_FILE_REFERENCE_INIT;
static UQUAD poll_generation;
static BOOL pin_during_flush;
static unsigned poll_wakes;
void fpoll_notify(void) { poll_wakes++; }
#endif
void *kalloc(ULONG bytes)
{ void *p;kowner_assert_unlocked();if(fail_allocation || allocations == fail_at)return NULL;p=malloc(bytes);if(p)allocations++;return p; }
void kfree(void *p) { kowner_assert_unlocked();if(p){frees++;free(p);} }
PROCESS_FILES *kproc_files(PD *pd)
{ int i;for(i=0;i<3;i++)if(processes[i].pd==pd)return &processes[i].files;return NULL; }
PROCESS_FILES *kproc_ref_files(KPROC *p) { return p?&p->files:NULL; }
UQUAD kproc_ref_number(const KPROC *p) { return p?p->number:0; }
PD *kproc_live_pd(const KPROC *p) { return p&&!p->dead?p->pd:NULL; }
KPROC *kproc_retain(PD *pd)
{ int i;for(i=0;i<3;i++)if(processes[i].pd==pd&&!processes[i].dead){processes[i].refs++;return &processes[i];}return NULL; }
KPROC *kproc_retain_identity(KPROC *p) { if(!p||!p->refs)return NULL;p->refs++;return p; }
KPROC *kproc_retain_live(KPROC *p) { if(!p||p->dead)return NULL;p->refs++;return p; }
void kproc_release(KPROC *p) { if(p){CHECK(p->refs>1);p->refs--;} }
BOOL kproc_file_references_allowed(PD *pd)
{ PROCESS_FILES *t=kproc_files(pd);return !t||!t->retiring; }
void kproc_note_file_cleanup(PD *pd,LONG error,BOOL transferred)
{ (void)pd;(void)error;(void)transferred; }
void kproc_note_file_owner_cleanup(KPROC *p,LONG error,BOOL transferred)
{ (void)p;(void)error;(void)transferred; }
void kproc_standard_file_refs(ULONG *refs)
{
    int i;
    memset(refs, 0, OPNFILES * sizeof(*refs));
    for (i = 0; i < 3; i++) {
        PROCESS_FD fd = -1;
        const PROCESS_FILE_BINDING *binding;

        while ((fd = process_files_next(&processes[i].files, fd, &binding)) >= 0)
            if (binding->file && fs_owner_legacy_handle(binding->file) >= NUMSTD)
                refs[fs_owner_legacy_handle(binding->file) - NUMSTD]++;
    }
}
void kproc_file_owner_invalidate(FTAB *file)
{
    int i;

    for (i = 0; i < 3; i++)
        process_files_invalidate(&processes[i].files, file);
}
void flush(BCB *b)
{
    if(rebind_retained){rebind_retained=FALSE;CHECK(ixforce(0,NUMSTD+1,&owner)==E_OK);}
#if CONF_WITH_FPOLL_TIME64
    if (pin_during_flush) {
        WORD bios = 0;

        pin_during_flush = FALSE;
        CHECK(fs_sft_busy(0) && !fs_sft_accessible(0));
        CHECK(process_files_poll_pin(kproc_files(run), 0, 0, &poll_pin, &bios, &poll_generation) == E_OK);
        CHECK(poll_pin.owned && poll_pin.owner == &sft[0] && !bios && poll_generation);
        CHECK(fs_reference_ready(&poll_pin, FS_READY_READ) == EAGAIN);
    }
#endif
    legacy_flush(b);
}
static void init_process(int i,PD *pd)
{
    int j;CHECK(processes[i].refs<=1);
    memset(pd,0,sizeof(*pd));for(j=0;j<NUMSTD;j++)pd->p_uft[j]=-1;
    processes[i].pd=pd;processes[i].refs=1;processes[i].dead=FALSE;processes[i].number++;
    CHECK(process_files_prepare(&processes[i].files,pd));
    CHECK(process_files_init(&processes[i].files,&processes[i],pd->p_uft));
}
static WORD open_bound(void)
{
    LONG descriptor;
    open_file();
    CHECK(process_files_open_begin(run,&sft[0],NUMSTD-1)==ENHNDL);
    descriptor=process_files_open_begin(run,&sft[0],INT32_MAX);CHECK(descriptor>=NUMSTD);
    CHECK(process_files_open_end(run,descriptor,&sft[0],FALSE)==E_OK);
    return (WORD)descriptor;
}
static void inherit_files(UWORD policy)
{
    KPROC_FILE_SNAPSHOT *snapshot=NULL;
    CHECK(kproc_files_snapshot_begin(&processes[0],&snapshot)==E_OK);
    CHECK(kproc_files_snapshot_prepare(snapshot,&processes[1],policy)==E_OK);
    CHECK(kproc_files_snapshot_validate(snapshot));
    CHECK(kproc_files_snapshot_seal(snapshot)==E_OK && kproc_files_snapshot_seal(snapshot)==E_OK);
    run=&other_pd;CHECK(!kproc_files_snapshot_validate(snapshot));
    kproc_files_snapshot_commit(snapshot,&processes[1]);
    run=&owner;CHECK(!processes[0].files.snapshot);
    kproc_files_snapshot_end(&snapshot);
    CHECK(!snapshot);
}
static WORD xfs_second(void)
{
    LONG descriptor;
    CHECK(fs_sft_claim(1));sft[1].f_own=run;sft[1].f_use=1;sft[1].f_ofd=NULL;
    bind_xfs_file(1);sft[1].f_xfs->fp.pos=13;
    descriptor=process_files_open_begin(run,&sft[1],INT32_MAX);CHECK(descriptor>=NUMSTD);
    CHECK(process_files_open_end(run,descriptor,&sft[1],FALSE)==E_OK);
    return (WORD)descriptor;
}
#if CONF_WITH_FPIPE
static PROCESS_FD pipe_result[2];
BOOL kproc_user_copy_range(KPROC_USER_COPY *output, ULONG offset, void *value, ULONG size)
{
    CHECK(offset == 0 && size == sizeof(pipe_result) && output->bytes == size);
    memcpy(pipe_result, value, size);
    return TRUE;
}

static void pair_slot_exhaustion(void)
{
    FTAB *backends[] = { &sft[0], &sft[1] };
    KPROC_USER_COPY output = {0};
    unsigned active = allocations - frees;

    output.pd = run;
    output.bytes = sizeof(pipe_result);
    pipe_result[0] = pipe_result[1] = -1;
    CHECK(process_files_open_pair(run, backends, &output, 0, NUMSTD, TRUE) == ENHNDL);
    CHECK(allocations - frees == active && !kproc_files(run)->page_count);
    CHECK(pipe_result[0] == -1 && pipe_result[1] == -1);
}
#endif

static void sparse_bindings(void)
{
    const PROCESS_FD above_word = 0x10000L;
    PROCESS_FILES *table = kproc_files(&owner);
    const PROCESS_FILE_BINDING *binding;
    PROCESS_FILE_CLOSE pending = PROCESS_FILE_CLOSE_INIT;
    KOWNER_GUARD guard;
    FS_CLOSE_REPORT report = {0};
    KPROC_FILE_SNAPSHOT *snapshot = NULL;
    UQUAD generation;
    unsigned i, previous_pages, active_allocations;
    WORD descriptor, bios = 0;
    FS_FILE_REFERENCE poll_reference = FS_FILE_REFERENCE_INIT;

    run = &owner;
#if CONF_WITH_FPIPE
    pair_slot_exhaustion();
#endif
    descriptor = open_bound();
    CHECK(process_files_duplicate(run, descriptor, run, 0x8000, INT16_MAX) == EIHNDL);
    CHECK(process_files_duplicate(run, descriptor, run, INT16_MAX, INT16_MAX) == INT16_MAX);
    CHECK(xclose_fd(INT16_MAX) == E_OK);
    fail_allocation = TRUE;
    CHECK(process_files_duplicate(run, descriptor, run, above_word, INT32_MAX) == ENSMEM);
    fail_allocation = FALSE;
    CHECK(table->page_count == 1 && sft[0].f_use == 1);
    CHECK(process_files_duplicate(run, descriptor, run, above_word, INT32_MAX) == above_word);
    CHECK(process_files_duplicate(run, descriptor, run, INT32_MAX, INT32_MAX) == INT32_MAX);
    CHECK(getofd(INT32_MAX) == &file && table->page_count == 3);
    CHECK(process_files_next(table, above_word, &binding) == INT32_MAX);
    CHECK(process_files_next(table, INT32_MAX, &binding) == -1);
    CHECK(process_files_fdflags(run, above_word, TRUE, GEMDOS_FD_CLOEXEC) == E_OK);

    CHECK(process_files_close_begin(run, INT32_MAX, &pending) == E_OK);
    CHECK(table->page_count == 3);
    CHECK(process_files_duplicate(run, descriptor, run, INT32_MAX, INT32_MAX) == INT32_MAX);
    CHECK(fs_reference_close(&pending.reference, TRUE, &report) == E_OK);
    CHECK(process_files_close_end(&pending, &report) == E_OK && getofd(INT32_MAX) == &file);

    CHECK(process_files_poll_pin(table, INT32_MAX, 0, &poll_reference, &bios, &generation) == E_OK);
    CHECK(process_files_binding_matches(table, INT32_MAX, generation));
    CHECK(fs_reference_unpin(&poll_reference) == E_OK);
    for (i = 1; i <= 100; i++)
        CHECK(process_files_open_bios(run, -1, INT32_MAX) == NUMSTD + (LONG)i);
    previous_pages = table->page_count;
    active_allocations = allocations - frees;
    fail_at = allocations + 2;
    CHECK(kproc_files_snapshot_begin(&processes[0], &snapshot) == ENSMEM && !snapshot);
    fail_at = UINT32_MAX;
    CHECK(!table->snapshot && allocations - frees == active_allocations);
    CHECK(process_files_bind_bios(&child_pd, 0x20000, -1) == E_OK);
    CHECK(kproc_files_snapshot_begin(&processes[0], &snapshot) == E_OK);
    process_files_close_exact(run, INT32_MAX, generation);
    CHECK(kproc_files_snapshot_prepare(snapshot, &processes[1], PROCESS_FILES_ALL) == E_OK);
    CHECK(kproc_files_snapshot_seal(snapshot) == E_OK);
    kowner_enter(&guard, KOWNER_PROCESS);
    kproc_files_snapshot_commit(snapshot, &processes[1]);
    kowner_leave(&guard);
    kproc_files_snapshot_end(&snapshot);
    CHECK(!process_files_binding_matches(table, INT32_MAX, generation));
    CHECK(table->page_count == previous_pages - 1);
    run = &child_pd;
    CHECK(getofd(INT32_MAX) == &file && getofd(above_word) == &file);
    process_files_retire_image(run);
    CHECK(getofd(above_word) == NULL && getofd(INT32_MAX) == &file);
    CHECK(xclose_fd(INT32_MAX) == E_OK && xclose(descriptor) == E_OK);
    for (i = 1; i <= 100; i++)
        CHECK(xclose_fd(NUMSTD + (LONG)i) == E_OK);
    CHECK(!kproc_files(run)->page_count);
    run = &owner;
    CHECK(xclose_fd(above_word) == E_OK && xclose(descriptor) == E_OK);
    for (i = 1; i <= 100; i++)
        CHECK(xclose_fd(NUMSTD + (LONG)i) == E_OK);
    CHECK(!table->page_count && allocations == frees);
    puts("Sparse INT32_MAX aliases, retained generations, inheritance and bounded batch rollback: PASS");
}

static void native_owner_lifetime(void)
{
    FS_FILE_REFERENCE pin = FS_FILE_REFERENCE_INIT;
    FS_CLOSE_REPORT report = {0};
    FS_CLEANUP_TOKEN ticket;
    FS_CLEANUP_STATUS status;
    FS_HANDLE file;
    FTAB *backend;
    PROCESS_FD descriptor, alias;
    unsigned before = allocations - frees, closed = closes, released = releases;

    run = &owner;
    backend = fs_owner_create();
    CHECK(backend && backend == fs_owner_first());
    bind_xfs_file(0);
    backend->f_xfs = sft[0].f_xfs;
    sft[0].f_xfs = NULL;
    descriptor = process_files_open_begin(run, backend, INT32_MAX);
    CHECK(descriptor == NUMSTD && process_files_open_end(run, descriptor, backend, 0) == E_OK);
    alias = process_files_duplicate(run, descriptor, run, INT32_MAX, INT32_MAX);
    CHECK(alias == INT32_MAX && fs_handle_lookup(alias, &file) == E_OK && file.slot == backend);
    CHECK(ixforce(0, descriptor, &owner) == E_OK && PD_UFT(run)[0] == 0);
    CHECK(fs_handle_lookup(0, &file) == E_OK && file.slot == backend);
    CHECK(fs_reference_pin(&file, &pin) == E_OK);
    CHECK(xclose(descriptor) == E_OK && xclose(0) == E_OK && xclose_fd(alias) == E_OK);
    CHECK(closes == closed && backend->f_use == 1 && backend->f_staged_refs == 1);

    report.error = report.last_error = EWRITF;
    CHECK(fs_reference_dispose(&pin, &report) == E_OK && report.disposition == FS_CLOSE_TRANSFERRED);
    ticket = report.token;
    CHECK(!ticket.handle && ticket.incarnation == backend->f_incarnation);
    CHECK(fs_cleanup_snapshot(&ticket, &status) == E_OK && status.state == FS_CLEANUP_PENDING);
    fs_owner_hold(backend);
    CHECK(fs_cleanup_retry(&ticket, &report) == E_OK && report.disposition == FS_CLOSE_CONSUMED);
    CHECK(fs_cleanup_snapshot(&ticket, &status) == E_OK && status.state == FS_CLEANUP_COMPLETE);
    CHECK(closes == closed + 1 && releases == released + 1 && fs_owner_first() == backend);
    fs_owner_put(backend);
    CHECK(!fs_owner_first() && fs_cleanup_retry(&ticket, &report) == EIHNDL);
    CHECK(allocations - frees == before);
    puts("Native open-file ownership, shared aliases and exact residual cleanup: PASS");
}

int main(void)
{
    WORD descriptor,duplicate,second;
    FS_HANDLE opened, resolved;
    UQUAD incarnation;
    FS_CLOSE_REPORT report;
    FS_CLEANUP_TOKEN residual;
    KPROC_FILE_SNAPSHOT *snapshot=NULL;
    unsigned before, with_open_file;
    int order;
    init_process(0,&owner);init_process(1,&child_pd);init_process(2,&other_pd);
    /* Initial KPROC precedes stdhdl_init in the real boot path. */
    memset(owner.p_uft,0,sizeof(owner.p_uft));
    CHECK(process_files_prepare(&processes[0].files,&owner));
    CHECK(process_files_init(&processes[0].files,&processes[0],owner.p_uft));
    CHECK(process_files_resolve(&owner,0,&resolved)==EIHNDL);
    for(order=0;order<NUMSTD;order++) CHECK(process_files_bind_bios(&owner,order,-1)==E_OK);
    CHECK(process_files_resolve(&owner,0,&resolved)==E_OK && resolved.bios==-1);
    CHECK(xclose(NUMHANDLES)==EIHNDL && xclose(32767)==EIHNDL);
    puts("Empty initial UFT gains canonical BIOS bindings; invalid local Fclose retains EIHNDL: PASS");
    sparse_bindings();
    native_owner_lifetime();
    for(order=0;order<2;order++) {
        run=&owner;descriptor=open_bound();CHECK(descriptor==NUMSTD);
        CHECK(ixforce(0,descriptor,&owner)==E_OK && sft[0].f_use==2);
        inherit_files(PROCESS_FILES_EXEC);CHECK(sft[0].f_use==4 && !sft[0].f_staged_refs);
        run=order?&owner:&child_pd;CHECK(getofd(descriptor)==&file);
        getofd(descriptor)->o_bytnum=37;
        CHECK(xclose(descriptor)==E_OK && xclose(descriptor)==EIHNDL);
        CHECK(sft[0].f_use==3);
        run=order?&child_pd:&owner;
        CHECK(getofd(descriptor)==&file && getofd(descriptor)->o_bytnum==37);
        CHECK(xclose(descriptor)==E_OK);CHECK(xclose(0)==E_OK);
        run=order?&owner:&child_pd;CHECK(xclose(0)==E_OK);
        CHECK(!sft[0].f_use && !sft[0].f_own && !sft[0].f_staged_refs);
    }
    run = &owner;
    descriptor = open_bound();
    CHECK(process_files_fdflags(run, descriptor, TRUE, 1) == E_OK);
    CHECK(ixforce(0, descriptor, run) == E_OK);
    CHECK(process_files_fdflags(run, 0, FALSE, 0) == 0);
    inherit_files(PROCESS_FILES_EXEC);
    run = &child_pd;
    CHECK(process_files_resolve(run, descriptor, &resolved) == EIHNDL);
    CHECK(xclose(0) == E_OK);
    run = &owner;
    CHECK(process_files_fdflags(run, 0, TRUE, 1) == E_OK);
    inherit_files(PROCESS_FILES_STANDARD);
    run = &child_pd;
    CHECK(process_files_fdflags(run, 0, FALSE, 0) == 1);
    CHECK(process_files_resolve(run, descriptor, &resolved) == EIHNDL);
    CHECK(xclose(0) == E_OK);
    run = &owner;
    CHECK(process_files_fdflags(run, 0, TRUE, 0) == E_OK);
    inherit_files(PROCESS_FILES_ALL);
    run = &child_pd;
    CHECK(process_files_fdflags(run, descriptor, FALSE, 0) == 1);
    process_files_retire_image(run);
    CHECK(process_files_resolve(run, descriptor, &resolved) == EIHNDL);
    CHECK(xclose(0) == E_OK);
    run = &owner;
    CHECK(process_files_fdflags(run, descriptor, TRUE, GEMDOS_FD_CLOFORK) == E_OK);
    CHECK(process_files_fdflags(run, descriptor, TRUE, 4) == EINVAL);
    inherit_files(PROCESS_FILES_EXEC);
    run = &child_pd;
    CHECK(process_files_fdflags(run, descriptor, FALSE, 0) == GEMDOS_FD_CLOFORK);
    process_files_retire_image(run);
    CHECK(xclose(0) == E_OK && xclose(descriptor) == E_OK);
    run = &owner;
    CHECK(process_files_fdflags(run, 0, TRUE, GEMDOS_FD_CLOEXEC) == E_OK);
    duplicate = (WORD)xdup(descriptor);
    CHECK(duplicate >= NUMSTD && duplicate != descriptor);
    inherit_files(PROCESS_FILES_LAUNCH);
    CHECK(process_files_resolve(&child_pd, 0, &resolved) == EIHNDL);
    CHECK(process_files_resolve(&child_pd, descriptor, &resolved) == EIHNDL);
    run = &child_pd;
    CHECK(process_files_fdflags(run, duplicate, FALSE, 0) == 0 && xclose(duplicate) == E_OK);
    run = &owner;
    CHECK(xclose(duplicate) == E_OK);
    CHECK(process_files_fdflags(run, 0, TRUE, GEMDOS_FD_CLOFORK | GEMDOS_FD_CLOEXEC) == E_OK);
    inherit_files(PROCESS_FILES_STANDARD);
    CHECK(process_files_resolve(&child_pd, 0, &resolved) == EIHNDL);
    inherit_files(PROCESS_FILES_ALL);
    CHECK(process_files_resolve(&child_pd, descriptor, &resolved) == EIHNDL);
    CHECK(process_files_resolve(&child_pd, 0, &resolved) == EIHNDL);
    CHECK(xclose(0) == E_OK && xclose(descriptor) == E_OK);
    CHECK(!sft[0].f_use && !sft[0].f_own);
    puts("Independent same-number parent/child bindings, both close orders, shared OFD cursor, exact refs: PASS");
#if CONF_WITH_FPOLL_TIME64
    run = &owner;
    descriptor = open_bound();
    CHECK(ixforce(0, descriptor, &owner) == E_OK);
    pin_during_flush = TRUE;
    poll_wakes = 0;
    CHECK(xclose(descriptor) == E_OK && !pin_during_flush && poll_wakes == 1);
    CHECK(kproc_files(run)->standard_binding[0].generation == poll_generation);
    CHECK(fs_reference_ready(&poll_pin, FS_READY_READ) == FS_READY_READ);
    CHECK(sft[0].f_use == 2 && sft[0].f_staged_refs == 1);
    CHECK(fs_reference_unpin(&poll_pin) == E_OK && !poll_pin.owned);
    CHECK(xclose(0) == E_OK && !sft[0].f_use && !sft[0].f_staged_refs);
    descriptor = open_bound();
    CHECK(fs_reference_pin_poll(&sft[0], poll_pin.incarnation, &poll_pin) == EIHNDL);
    CHECK(!poll_pin.owned && xclose(descriptor) == E_OK);
    puts("Poll pins a live alias during close and rejects a stale SFT incarnation: PASS");
#endif
    run=&owner;descriptor=open_bound();CHECK(ixforce(0,descriptor,&owner)==E_OK);
    duplicate=(WORD)xdup(0);CHECK(duplicate==NUMSTD+1);
    second=xfs_second();CHECK(second==NUMSTD+2);
    CHECK(process_files_resolve(&owner,duplicate,&resolved)==E_OK && resolved.slot==&sft[0]);
    CHECK(getofd(duplicate)==&file && !getofd(second));
    CHECK(fs_handle_lookup(second,&opened)==E_OK && opened.slot==&sft[1] && opened.slot->f_xfs);
    sft[1].f_xfs->fp.pos=29;inherit_files(PROCESS_FILES_ALL);
    CHECK(sft[0].f_use==6 && sft[1].f_use==2);
    CHECK(xclose(descriptor)==E_OK && xclose(duplicate)==E_OK && xclose(0)==E_OK && xclose(second)==E_OK);
    run=&child_pd;CHECK(getofd(duplicate)==&file && fs_handle_lookup(second,&opened)==E_OK);
    CHECK(opened.slot==&sft[1] && opened.slot->f_xfs->fp.pos==29);
    CHECK(xclose(descriptor)==E_OK && xclose(duplicate)==E_OK && xclose(0)==E_OK && xclose(second)==E_OK);
    CHECK(!sft[0].f_use && !sft[1].f_use);run=&owner;
    puts("Displaced local/backend numbers and ALL snapshot retain exact OFD/XFS identities and shared cursors: PASS");
    {
        PD boot;PROCESS_FILES imported;KOWNER_GUARD guard;
        memset(&boot,0,sizeof(boot));for(order=0;order<NUMSTD;order++)boot.p_uft[order]=-1;
        open_file();sft[0].f_own=&boot;run=&boot;boot.p_uft[0]=NUMSTD;sft[0].f_use++;
        CHECK(process_files_inherit(&child_pd,&boot,PROCESS_FILES_EXEC)==E_OK && sft[0].f_use==3);
        CHECK(xclose(0)==E_OK && xclose(NUMSTD)==E_OK && sft[0].f_use==1);
        run=&child_pd;CHECK(getofd(0)==&file && xclose(0)==E_OK && !sft[0].f_use);
        run=&owner;open_file();owner.p_uft[0]=owner.p_uft[1]=NUMSTD;
        CHECK(process_files_prepare(&imported,&owner));
        kowner_enter(&guard,KOWNER_PROCESS);
        CHECK(!process_files_init(&imported,&processes[0],owner.p_uft));
        kowner_leave(&guard);
        process_files_discard_unpublished(&imported);
        owner.p_uft[0]=owner.p_uft[1]=-1;
        CHECK(process_files_prepare(&imported,&owner));
        kowner_enter(&guard,KOWNER_PROCESS);
        CHECK(process_files_init(&imported,&processes[0],owner.p_uft));
        kowner_leave(&guard);
        {
            const PROCESS_FILE_BINDING *binding;
            CHECK(process_files_next(&imported, NUMSTD - 1, &binding) == NUMSTD);
            CHECK(binding->file == &sft[0] && binding->incarnation == sft[0].f_incarnation);
        }
        process_files_retire(&imported);CHECK(!sft[0].f_use);
    }
    puts("Trusted boot standard handoff and preexisting explicit ownership import preserve refs; inconsistent aliases rejected: PASS");
    run=&owner;before=allocations-frees;descriptor=open_bound();with_open_file=allocations-frees;
    {
        PROCESS_FILE_OPERATION operation=PROCESS_FILE_OPERATION_INIT;
        UQUAD epoch=processes[0].files.epoch;
        CHECK(process_files_operation_begin(run,&operation)==E_OK);
        CHECK(processes[0].files.operations==1 && processes[0].files.epoch!=epoch);
        CHECK(kproc_files_snapshot_begin(&processes[0],&snapshot)==EACCDN && !snapshot);
        process_files_operation_end(&operation);process_files_operation_end(&operation);
        CHECK(!processes[0].files.operations);
        CHECK(kproc_files_snapshot_begin(&processes[0],&snapshot)==E_OK);
        CHECK(process_files_operation_begin(run,&operation)==EACCDN);
        process_files_invalidate_epoch(&processes[0].files);
        CHECK(!kproc_files_snapshot_validate(snapshot));kproc_files_snapshot_end(&snapshot);
    }
    fail_allocation=TRUE;CHECK(kproc_files_snapshot_begin(&processes[0],&snapshot)==ENSMEM && !snapshot);fail_allocation=FALSE;
    CHECK(allocations-frees==with_open_file);
    CHECK(kproc_files_snapshot_begin(&processes[0],&snapshot)==E_OK);
    CHECK(xclose(descriptor)==EACCDN && xdup(0)==EACCDN);
    CHECK(ixforce(0,descriptor,&owner)==EACCDN);
    CHECK(kproc_files_snapshot_validate(snapshot));
    kproc_files_snapshot_end(&snapshot);CHECK(xclose(descriptor)==E_OK);
    CHECK(allocations-frees==before);
    puts("Reversible source snapshot rejects competing close/dup/force, allocation failure releases admission: PASS");
    descriptor=open_bound();xfs_second();
    CHECK(kproc_files_snapshot_begin(&processes[0],&snapshot)==E_OK);
    sft[1].f_close_busy=TRUE;
    CHECK(kproc_files_snapshot_prepare(snapshot,&processes[1],PROCESS_FILES_EXEC)==EIHNDL);
    sft[1].f_close_busy=FALSE;kproc_files_snapshot_end(&snapshot);
    CHECK(sft[0].f_use==1 && !sft[0].f_staged_refs && sft[1].f_use==1 && !sft[1].f_staged_refs);
    CHECK(xclose(descriptor)==E_OK && xclose(NUMSTD+1)==E_OK);
    puts("Partial inherited-reference acquisition rolls back only its exact prefix: PASS");
    descriptor=open_bound();file.o_dmd=&media;
    CHECK(kproc_files_snapshot_begin(&processes[0],&snapshot)==E_OK);
    CHECK(kproc_files_snapshot_prepare(snapshot,&processes[1],PROCESS_FILES_EXEC)==E_OK);
    incarnation=sft[0].f_incarnation;
    ofd_invalidate_drive(&media);CHECK(!kproc_files_snapshot_validate(snapshot));
    CHECK(process_files_resolve(&owner,descriptor,&resolved)==EIHNDL);
    kproc_files_snapshot_end(&snapshot);CHECK(!sft[0].f_use && !sft[0].f_staged_refs);
    CHECK(sft[0].f_incarnation==incarnation);
    puts("Authoritative media invalidation revokes exact source/target preparation without blocking teardown: PASS");
    /* Final XFS callback installs the same std number at a successor binding. */
    CHECK(fs_sft_claim(0));sft[0].f_own=run;sft[0].f_use=1;sft[0].f_ofd=NULL;
    bind_xfs_file(0);descriptor=process_files_open_begin(run,&sft[0],INT32_MAX);
    CHECK(process_files_open_end(run,descriptor,&sft[0],FALSE)==E_OK);
    xfs_second();CHECK(ixforce(0,descriptor,&owner)==E_OK);CHECK(xclose(descriptor)==E_OK);
    rebind_standard=TRUE;CHECK(xclose(0)==E_OK);rebind_standard=FALSE;
    CHECK(process_files_resolve(&owner,0,&resolved)==E_OK && resolved.slot==&sft[1] && sft[1].f_use==2);
    CHECK(xclose(0)==E_OK && xclose(NUMSTD+1)==E_OK);
    puts("Consuming finalizer preserves a callback's successor descriptor generation: PASS");
    descriptor=open_bound();xfs_second();CHECK(ixforce(0,descriptor,&owner)==E_OK);CHECK(xclose(descriptor)==E_OK);
    buffer.b_dirty=TRUE;fail_disk=TRUE;rebind_retained=TRUE;
    CHECK(process_files_close(&owner,0,FALSE,&report)==EWRITF && report.disposition==FS_CLOSE_TRANSFERRED);
    CHECK(!rebind_retained && sft[0].f_cleanup_refs==1 && !sft[0].f_staged_refs);
    residual=report.token;fail_disk=FALSE;
    CHECK(process_files_resolve(&owner,0,&resolved)==E_OK && resolved.slot==&sft[1]);
    CHECK(fs_cleanup_retry(&residual,&report)==E_OK && !sft[0].f_use);
    CHECK(xclose(0)==E_OK && xclose(NUMSTD+1)==E_OK);
    puts("Retained close with callback successor transfers the old exact owner to canonical recovery: PASS");
    descriptor=open_bound();inherit_files(PROCESS_FILES_EXEC);
    CHECK(kproc_files_snapshot_begin(&processes[0],&snapshot)==E_OK);
    CHECK(kproc_files_snapshot_prepare(snapshot,&processes[2],PROCESS_FILES_EXEC)==E_OK);
    process_files_retire(&processes[0].files);processes[0].dead=TRUE;
    CHECK(!kproc_files_snapshot_validate(snapshot));kproc_files_snapshot_end(&snapshot);
    run=&child_pd;CHECK(getofd(descriptor)==&file && xclose(descriptor)==E_OK);
    process_files_retire(&processes[1].files);process_files_retire(&processes[2].files);
    CHECK(!sft[0].f_use && !sft[0].f_staged_refs && !sft[0].f_cleanup_refs && allocations==frees);
    CHECK(processes[0].refs==1 && processes[1].refs==1 && processes[2].refs==1);
    puts("Source retirement and failed admission cleanup preserve surviving bindings and exact final baselines: PASS");
    return 0;
}
