/* Exercise Pexec's deferred rejection with real disposal and disk wrappers. */
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#include "string.h"
#include "fs.h"
#include "gemerror.h"
#include "bdosstub.h"
#include "mem.h"
#include "proc.h"
#include "kproc.h"
#include "ksched.h"
#include "procmem.h"
#include "process.h"

#if CONF_WITH_MULTITHREADING
PD *run; /* modeled CPU slot: this fixture does not link the dispatcher */
#endif
#if CONF_WITH_MULTITHREADING
static FS_ERROR_STATE fixture_error;
FS_ERROR_STATE *fs_error_current(void) { return &fixture_error; }
#else
FS_ERROR_STATE fs_legacy_error;
#endif
#define CHECK(c) do { if (!(c)) { fprintf(stderr,"deferred rollback:%d: %s\n",__LINE__,#c); abort(); } } while (0)

/* Static, non-PIE blocks fit in the GEMDOS basepage's 32-bit pointers. */
static PD parent, pending;
static UBYTE image_area[sizeof(PD)+16] __attribute__((aligned(16)));
#define image (*(PD *)image_area)
static char environment[128];
static const void *owners[2];
static char cleanup_owner;
#if CONF_WITH_MULTITHREADING
static ULONG model_cleanup_depth;
void ksched_cleanup_begin(KSCHED_CLEANUP_SCOPE *scope)
{ CHECK(!scope->active);scope->active=TRUE;scope->depth=++model_cleanup_depth; }
void ksched_cleanup_end(KSCHED_CLEANUP_SCOPE *scope)
{ CHECK(scope->active && scope->depth==model_cleanup_depth);model_cleanup_depth--;scope->active=FALSE; }
#endif

void panic(const char *format, ...) { fprintf(stderr,"panic: %s\n",format); abort(); }
static SBYTE parent_files[NUMSTD], child_files[NUMSTD];
static UBYTE parent_dirs[NUMCURDIR], child_dirs[NUMCURDIR];
static unsigned allocations, records, disposals, attempts, interrupted;
static unsigned references[2], invalidations, directory_releases;
static unsigned inject_errors;
static BOOL return_close_error;
static BOOL fake_completion, deny_mutation;
static unsigned completion_stage;
static PD *pending_request;
static LONG rejection;




static BOOL observer_mode, fail_observer_retain, deny_start;
static LONG header_error, load_error, directory_error, spawn_result;
static unsigned observer_refs, publications;
static KPROC **observer_output;

FTAB sft[OPNFILES];
DIRTBL_ENTRY dirtbl[NCURDIR];
MPB pmd, pmdalt;
int has_alt_ram;

void bzero(void *p, size_t size) { memset(p,0,size); }
void *procmem_alloc(ULONG bytes, UWORD flags)
{
    void *block = allocations ? (void *)&image : (void *)environment;
    CHECK(allocations < 2 && flags == PROCMEM_ZERO);
    CHECK(bytes <= (allocations ? sizeof(image_area) : sizeof(environment)));
    memset(block,0,bytes);
    owners[allocations++] = NULL;
    return block;
}
BOOL procmem_contains(const void *p) { return p == &image || p == environment; }
BOOL procmem_free(void *p) { CHECK(procmem_contains(p) && allocations); allocations--; return TRUE; }
ULONG procmem_size(const void *p)
{ return p==&image ? sizeof(image_area) : p==environment ? sizeof(environment) : 0; }
UQUAD procmem_gen(const void *p) { return procmem_contains(p) ? 1 : 0; }
BOOL procmem_mutation_allowed(const void *p, UQUAD generation, VADDR offset, VADDR bytes)
{
    CHECK(procmem_contains(p) && generation==1 && !offset);
    CHECK(bytes==procmem_size(p));
    return !deny_mutation; /* modeled hold; real allocator tickets tested separately */
}
const void *procmem_owner(const void *p) { return owners[p == &image ? 1 : 0]; }
ULONG procmem_pins(const void *p) { return 0; }
BOOL kproc_allocation_disposal_allowed(const void *base)
{ CHECK(procmem_contains(base)); return TRUE; }
void set_owner(void *p, PD *owner) { CHECK(procmem_contains(p)); owners[p == &image ? 1 : 0] = owner; }
void procmem_free_owned(const void *owner, void (*before)(void *))
{
    CHECK((owner==&image || owner==&cleanup_owner) && !records && allocations==2);
    if (owners[0]!=owner && owners[1]!=owner) return;
    CHECK(owners[0]==owner && owners[1]==owner);
    if (before) { before(environment); before(&image); }
    allocations=0;disposals++;
}
void procmem_keep(const void *p, ULONG bytes, void (*before)(void *))
{ (void)p; (void)bytes; (void)before; abort(); }
SBYTE *kproc_uft(PD *p) { CHECK(p == &parent || (p == &image && records)); return p == &parent ? parent_files : child_files; }
void kproc_standard_file_refs(ULONG *refs)
{
    unsigned i;
    memset(refs,0,OPNFILES*sizeof(*refs));
    for (i = 0; i < NUMSTD; i++) {
        if (parent_files[i] >= NUMSTD) refs[parent_files[i]-NUMSTD]++;
        if (records && child_files[i] >= NUMSTD) refs[child_files[i]-NUMSTD]++;
    }
}
UBYTE *kproc_curdir(PD *p) { CHECK(p == &parent || (p == &image && records)); return p == &parent ? parent_dirs : child_dirs; }
BOOL kproc_create(PD *p) { CHECK(p == &image && !records); records++; return TRUE; }
void kproc_destroy(PD *p)
{
    CHECK(p == &image && records == 1);
    /* A close error must not jump past the remaining references. */
    CHECK(references[0] == 2 && references[1] == 1);
    CHECK(directory_releases == (observer_mode && load_error ? 0U : 2U) &&
          dirtbl[3].use == 1 && dirtbl[4].use == 1);
    records--;
}
BOOL kproc_unlaunched(PD *p) { return p == &image && records; }
KPROC *kproc_retain(PD *p)
{
    if (observer_mode) {
        CHECK(p==&image);
        if (fail_observer_retain) { fail_observer_retain=FALSE; return NULL; }
        observer_refs++;
    }
    return (KPROC *)p;
}
void kproc_release(KPROC *p)
{
    if (observer_mode && p) { CHECK(observer_refs); observer_refs--; }
}
BOOL kproc_begin_disposal(KPROC *p, PD **pd) { *pd = (PD *)p; return TRUE; }
BOOL kproc_prepare_discard(KPROC *process)
{
    CHECK(process==(KPROC *)&image && records && allocations==2);
    owners[0]=owners[1]=&cleanup_owner; /* canonical cleanup ownership model */
    return TRUE;
}
void kproc_finish_discard_allocations(KPROC *process)
{
    CHECK(process==(KPROC *)&image && !records);
    if (allocations && owners[0]==&cleanup_owner) procmem_free_owned(&cleanup_owner,kproc_unborrow);
}

BOOL kproc_pending_completion(const KPROC *p, UWORD *status)
{
    CHECK(p == (KPROC *)&image);
    if (!fake_completion) return FALSE;
    *status = 37;
    return TRUE;
}
void kproc_publish_observers(KPROC *p) { (void)p; }
void kproc_complete(PD *p, UWORD status)
{
    CHECK(fake_completion && p == &image && status == 37 && !completion_stage++);
}
void ksched_exiting(PD *p, UWORD status)
{
    CHECK(fake_completion && p == &image && status == 37 && completion_stage++ == 1 && records);
}
void ksched_exited_identity(KPROC *process, PD *p)
{
    CHECK(fake_completion && p == &image && completion_stage++ == 2 && !records && !allocations);
}
void kproc_require_no_threads(PD *p) { (void)p; }
void x86_64_memtest_disposal_committed(PD *p) { (void)p; }
BOOL kproc_discard(PD *p) { CHECK(!records); return FALSE; }
BOOL kproc_borrow(PD *p, void *block) { CHECK(p == &parent && procmem_contains(block)); return TRUE; }
void kproc_unborrow(void *block) { CHECK(procmem_contains(block)); }
ULONG kproc_borrow_count(PD *p, void *block) { return 0; }
void kproc_set_executable_name(PD *p, const char *path) { CHECK(p == &image && path); }

long ixforce(int standard, int handle, PD *p)
{
    CHECK(p == &image && handle >= NUMSTD && handle < NUMSTD+2);
    child_files[standard] = handle;
    references[handle-NUMSTD]++;
    return E_OK;
}
void decr_curdir_usage(int index)
{
    CHECK(index == 3 || index == 4);
    CHECK(dirtbl[index].use == 2);
    dirtbl[index].use--;
    directory_releases++;
}
long xclose(WORD handle)
{
    CHECK(handle >= NUMSTD && handle < NUMSTD+2);
    attempts++;
    if (interrupted < inject_errors) {
        errdrv = interrupted++;
        errcode = EWRITF;
        longjmp(errbuf,1);  /* Handle still live; the disk wrapper must retry. */
    }
    CHECK(references[handle-NUMSTD] > 0);
    references[handle-NUMSTD]--;
    /* A returned error already released its reference and must not retry. */
    return return_close_error ? EWRITF : E_OK;
}
void mark_bcbs_invalid(int drive) { CHECK(drive == (int)invalidations); invalidations++; }
long ixsfirst(char *path, WORD attr, DTAINFO *dta) { return E_OK; }
#if CONF_WITH_XFS
LONG xfs_close_file(struct xfs_file *reader)
{
    CHECK((uintptr_t)reader == NUMSTD+2);
    return E_OK;
}
#elif CONF_WITH_MMAP
void fileback_put(FILE_BACKING *reader)
{
    CHECK((uintptr_t)reader == NUMSTD+2);
}
#endif
LONG kpgmhdrld(char *path, PGMHDR01 *header, PGM_FILE *handle)
{
    memset(header,0,sizeof(*header));
    *handle = (PGM_FILE)(uintptr_t)(NUMSTD+2);
    return header_error;
}
LONG kpgmld(PD *p, PGM_FILE handle, PGMHDR01 *header, const char *path,
            const struct dl_start_vectors *vectors, BOOL legacy_elf_vectors,
            BOOL accessory)
{
    CHECK(p == &image && records == 1 && (uintptr_t)handle == NUMSTD+2 && !vectors);
    CHECK(!legacy_elf_vectors && !accessory);
    return load_error;
}
BOOL ksched_spawn_allowed(void) { return !deny_start; }
LONG fs_set_process_directory(char *directory, PD *process)
{
    CHECK(process == &image && !strcmp(directory,observer_mode ? "C:\\TARGET" : "C:\\MISSING"));
    CHECK(run == &parent && pending_request == &pending);
    return observer_mode ? directory_error : EPTHNF;
}
void proc_align_stack(PD *p) { CHECK(p == &image); }
void invalidate_instruction_cache(const UBYTE *address, ULONG length) { }

/* Other Pexec modes must not run during this regression. */
BOOL ksched_active(void) { abort(); }
LONG ksched_spawn(PD *p)
{
    CHECK(observer_mode && p==&image && records==1);
    CHECK(observer_refs==1 && observer_output && !*observer_output);
    CHECK(references[0]==4 && references[1]==2 && dirtbl[3].use==2 && dirtbl[4].use==2);
    publications++;
    return spawn_result;
}
LONG ksched_process_prepare(PD *p, BOOL deferred, void **slot)
{
    CHECK(p==&image && slot && !*slot && records==1);
    if (deferred) {
        CHECK(!observer_mode && pending_request == &pending);
        CHECK(references[0] == 4 && references[1] == 2);
        CHECK(dirtbl[3].use == 2 && dirtbl[4].use == 2);
        return rejection;
    }
    CHECK(observer_mode);
    CHECK(observer_refs==1 && observer_output && !*observer_output);
    CHECK(!publications);
    if (spawn_result < 0) return spawn_result;
    *slot=p;
    return E_OK;
}
LONG ksched_exec(PD *p, BOOL take, LONG *result) { abort(); }
BOOL kproc_check_launch(PD *p, PD *caller) { abort(); }
ASPACE *kproc_user_aspace(PD *p) { CHECK(deny_mutation && p==&parent); return NULL; }
UQUAD kproc_user_root(PD *p) { abort(); }
BOOL kproc_prepare_user(PD *p, PD *caller) { abort(); }
LONG ksched_nested_prepare(PD *p) { abort(); }
void ksched_nested_enter(PD *p) { abort(); }
void ksched_nested_cancel(PD *p) { CHECK(p == &image); }
void kproc_set_creator(PD *p, PD *caller) { abort(); }
void kproc_hand_over(PD *caller, PD *p) { abort(); }
void kproc_set_parent(PD *p, PD *caller) { abort(); }
void *kproc_clone_startup(PD *p) { abort(); }
UQUAD kproc_ancestors_va(PD *p) { abort(); }
void kproc_mark_started(PD *p) { abort(); }
void proc_launch_prepare(PD *p, void *stack) { abort(); }
void gouser_entry(WORD entry) { abort(); }
void freeit(MD *block, MPB *pool) { abort(); }
long xmfree(void *block) { abort(); }
int kcprintf(const char *format, ...) { abort(); }

int main(void)
{
    unsigned errors, returned_error, failure;
    static const LONG failures[] = { ENSMEM, EACCDN };
    char tail[2] = { 0,0 }, env[2] = { 0,0 };
    KPROC *deferred_observer = NULL;
    void *deferred_slot = NULL;
    run = &parent;
    parent_files[0] = parent_files[1] = NUMSTD;
    parent_files[2] = NUMSTD+1;
    parent_dirs[0] = 3; parent_dirs[2] = 4;
    pending_request = &pending;
    for (failure = 0; failure < ARRAY_SIZE(failures); failure++) {
        rejection = failures[failure];
        for (errors = 0; errors <= 2; errors++) {
            for (returned_error = 0; returned_error < 2; returned_error++) {
                CHECK(!allocations && !records);
                references[0] = 2; references[1] = 1;
                dirtbl[3].use = dirtbl[4].use = 1;
                directory_releases = attempts = interrupted = invalidations = 0;
                inject_errors = errors; return_close_error = returned_error;
                CHECK(proc_exec_prepare("NEXT.PRG",tail,env,NULL,1,&deferred_observer,&deferred_slot,NULL) == rejection);
                CHECK(!deferred_observer && !deferred_slot);
                CHECK(pending_request == &pending && run == &parent);
                CHECK(!allocations && !records && attempts == errors+3);
                CHECK(interrupted == errors && invalidations == errors);
            }
        }
    }
    CHECK(disposals == 12);
    references[0] = 2; references[1] = 1;
    dirtbl[3].use = dirtbl[4].use = 1;
    directory_releases = attempts = interrupted = invalidations = 0;
    inject_errors = 0; return_close_error = FALSE;
    CHECK(proc_exec_prepare("NEXT.PRG",tail,env,"C:\\MISSING",1,&deferred_observer,&deferred_slot,NULL) == EPTHNF);
    CHECK(pending_request == &pending && run == &parent);
    CHECK(!allocations && !records && disposals == 13);
    /* Exercise notification ordering for an already committed completion;
     * the real KPROC tests cover the started/stopped eligibility checks. */
    fake_completion = TRUE;
    references[0] = 2; references[1] = 1;
    dirtbl[3].use = dirtbl[4].use = 1;
    directory_releases = attempts = interrupted = invalidations = 0;
    CHECK(proc_exec_prepare("NEXT.PRG",tail,env,NULL,1,&deferred_observer,&deferred_slot,NULL) == rejection);
    CHECK(completion_stage == 3 && !allocations && !records);
    observer_mode=TRUE; fake_completion=FALSE; inject_errors=0;
    {
        KPROC *out=NULL, *sentinel=(KPROC *)123;
        unsigned stage;
        CHECK(proc_exec_observe("NEXT.PRG",tail,env,NULL,NULL)==EINVAL);
        CHECK(proc_exec_observe("NEXT.PRG",tail,env,NULL,&sentinel)==EINVAL && sentinel==(KPROC *)123);
        for (stage=0;stage<7;stage++) {
            LONG expected;
            CHECK(!allocations && !records && !observer_refs && !out);
            references[0]=2; references[1]=1; dirtbl[3].use=dirtbl[4].use=1;
            directory_releases=attempts=interrupted=invalidations=publications=0;
            deny_start=stage==0; header_error=stage==1?EFILNF:0;
            load_error=stage==2?EPLFMT:0; directory_error=stage==3?EPTHNF:0;
            fail_observer_retain=stage==4; spawn_result=stage==5?EAGAIN:123;
            observer_output=&out;
            expected=stage==0?EINVFN:stage==1?EFILNF:stage==2?EPLFMT:
                     stage==3?EPTHNF:stage==4?ENSMEM:stage==5?EAGAIN:123;
            CHECK(proc_exec_observe("NEXT.PRG",tail,env,"C:\\TARGET",&out)==expected);
            if (stage<6) CHECK(!out && !observer_refs && !allocations && !records);
            else {
                CHECK(out==(KPROC *)&image && observer_refs==1 && publications==1);
                proc_discard_scheduled(&image); /* abandon unstarted image, not an invented exit */
                CHECK(!allocations && !records && observer_refs==1);
                kproc_release(out); out=NULL;
            }
            CHECK(references[0]==2 && references[1]==1 && dirtbl[3].use==1 && dirtbl[4].use==1);
        }
        for (stage=0;stage<7;stage++) {
            LONG expected;
            void *prepared=NULL;
            CHECK(!allocations && !records && !observer_refs && !out);
            references[0]=2; references[1]=1; dirtbl[3].use=dirtbl[4].use=1;
            directory_releases=attempts=interrupted=invalidations=publications=0;
            deny_start=stage==0; header_error=stage==1?EFILNF:0;
            load_error=stage==2?EPLFMT:0; directory_error=stage==3?EPTHNF:0;
            fail_observer_retain=stage==4; spawn_result=stage==5?EAGAIN:123;
            observer_output=&out;
            expected=stage==0?EINVFN:stage==1?EFILNF:stage==2?EPLFMT:
                     stage==3?EPTHNF:stage==4?ENSMEM:stage==5?EAGAIN:E_OK;
            CHECK(proc_exec_prepare("NEXT.PRG",tail,env,"C:\\TARGET",0,&out,&prepared,NULL)==expected);
            if (stage<6) CHECK(!prepared && !out && !observer_refs && !allocations && !records);
            else {
                CHECK(out==(KPROC *)&image && observer_refs==1 && !publications && prepared==&image);
                deny_mutation=TRUE;
                CHECK(procmem_mfree(&image)==EACCDN && allocations==2 && records==1 && observer_refs==1);
                deny_mutation=FALSE;
                proc_discard_scheduled(&image); /* abandon unstarted image, not an invented exit */
                CHECK(!allocations && !records && observer_refs==1);
                kproc_release(out); out=NULL;
            }
            CHECK(references[0]==2 && references[1]==1 && dirtbl[3].use==1 && dirtbl[4].use==1);
        }
    }
#if CONF_WITH_MULTITHREADING
    CHECK(!model_cleanup_depth);
#endif
    puts("Ordinary Pexec observer: prepared before publication, unchanged outputs, load/CWD/admission rollback: PASS");
    puts("Deferred rejection releases all references after interrupted close: PASS");
    return 0;
}

PD *ksched_launch_controller(PD *p) { (void)p; return NULL; }

BOOL ksched_dispatching(void) { return ksched_active(); }
BOOL ksched_async_allowed(void) { return ksched_spawn_allowed(); }
void kproc_discard_after_free(PD *pd) { (void)kproc_discard(pd); }
