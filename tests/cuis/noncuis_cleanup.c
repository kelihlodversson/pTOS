/* Real proc_free_owned()/kdos_fclose() cleanup with an interrupted close. */
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#include "gemerror.h"
#include "fs.h"
#if !CONF_WITH_XFS
void fat_dir_exit(PD *process) { (void)process; }
#endif

#include "mem.h"
#include "proc.h"
#include "kproc.h"
#include "procmem.h"
#include "bdosstub.h"
#include "string.h"

#if CONF_WITH_MULTITHREADING
static FS_ERROR_STATE fixture_error;
FS_ERROR_STATE *fs_error_current(void) { return &fixture_error; }
#else
FS_ERROR_STATE fs_legacy_error;
#endif
#define CHECK(c) do { if (!(c)) { fprintf(stderr,"non-CUIS cleanup:%d: %s\n",__LINE__,#c); abort(); } } while (0)
static PD owner, child;
static SBYTE child_files[NUMSTD];
static UBYTE child_dirs[NUMCURDIR];
static unsigned record, allocations, references, attempts, invalidations, directories;
static unsigned first_closes;
static BOOL exhaust,cleanup_started,probe_retirement,staged_only,residual_only;
static OFD independent_file;
static unsigned blocked_rebinds;
static unsigned transferred;
void panic(const char *format, ...) { fprintf(stderr,"panic: %s\n",format); abort(); }
BOOL kproc_begin_file_cleanup(PD *pd)
{ CHECK(pd==&child && record); CHECK(!cleanup_started); cleanup_started=TRUE; return TRUE; }
BOOL kproc_file_references_allowed(PD *pd) { return pd!=&child || !cleanup_started; }
SBYTE get_default_handle(int i) { (void)i; return -1; }
void kproc_note_file_cleanup(PD *pd,LONG error,BOOL transfer)
{ CHECK(pd==&child); if (transfer) { CHECK(error==EWRITF); transferred++; } }
void kproc_file_owner_invalidate(FTAB *file_owner)
{
    WORD handle = fs_owner_legacy_handle(file_owner); unsigned i; for(i=0;i<NUMSTD;i++) if(child_files[i]==handle) child_files[i]=-1; }
void kproc_standard_file_refs(ULONG *refs)
{ unsigned i; memset(refs,0,OPNFILES*sizeof(*refs));
  for (i=0;i<NUMSTD;i++) if (child_files[i]>=NUMSTD) refs[child_files[i]-NUMSTD]++; }
FTAB sft[OPNFILES];
DIRTBL_ENTRY dirtbl[NCURDIR];

SBYTE *kproc_uft(PD *pd) { if(pd==&owner) return owner.p_uft; CHECK(pd == &child && record); return child_files; }
UBYTE *kproc_curdir(PD *pd) { CHECK(pd == &child && record); return child_dirs; }
BOOL kproc_unlaunched(PD *pd) { return pd == &child && record; }
BOOL kproc_discard(PD *pd) { CHECK(pd == &child && record); record = 0; return TRUE; }
void kproc_unborrow(void *base) { CHECK(base == &child && !record); }
void procmem_free_owned(const void *pd, void (*before)(void *))
{
    CHECK(pd == &owner && allocations == 1);
    before(&child);
    CHECK(!record && references == (exhaust || staged_only || residual_only ? 1U : 0U) && directories == 1);
    CHECK(child_files[0]==get_default_handle(0) &&
          child_files[1]==get_default_handle(1));
    allocations = 0;
}
void decr_curdir_usage(int index) { CHECK(index == 3); directories++; }
void xfs_proc_exit(PD *process)
{
    UBYTE *directories = kproc_curdir(process);
    int drive;

    for (drive = 0; drive < NUMCURDIR; drive++)
        if (directories[drive]) decr_curdir_usage(directories[drive]);
}
void mark_bcbs_invalid(int drive) { CHECK(drive == 0); invalidations++; }
long fs_close_backend(FTAB *file_owner,volatile BOOL *consumed)
{
    WORD handle = fs_owner_legacy_handle(file_owner);
    if (handle==NUMSTD+2) {
        CHECK(sft[2].f_use>0); sft[2].f_use--; *consumed=TRUE;
        if (!sft[2].f_use) { sft[2].f_own=NULL; sft[2].f_ofd=NULL; }
        return E_OK;
    }
    CHECK(handle == NUMSTD || handle == NUMSTD + 1);
    if (probe_retirement && handle==NUMSTD+1 && attempts==1) {
        /* Model a consuming finalizer: the old current alias has already
         * been unpublished before it calls back into real ixforce. */
        child_files[1]=get_default_handle(1);
        references--; sft[1].f_use=0; sft[1].f_own=NULL; *consumed=TRUE;
        CHECK(cleanup_started);
        CHECK(ixforce(0,NUMSTD+2,&child)==EACCDN); /* already visited */
        CHECK(ixforce(1,NUMSTD+2,&child)==EACCDN); /* current */
        CHECK(ixforce(NUMSTD-1,NUMSTD+2,&child)==EACCDN); /* not yet visited */
        blocked_rebinds+=3;
        if (owner.p_uft[0]<0) CHECK(ixforce(0,NUMSTD+2,&owner)==E_OK);
        CHECK(sft[2].f_use==2 && owner.p_uft[0]==NUMSTD+2);
        attempts++;
        return E_OK;
    }
    if (handle == NUMSTD) {
        CHECK(references == (staged_only ? 1U : 2U));
        first_closes++;
        references--;
        sft[0].f_use=0; sft[0].f_own=NULL; *consumed=TRUE;
        return E_OK;
    }
    CHECK(references == 1);
    if (sft[1].f_use>1 && !exhaust) {
        sft[1].f_use--; *consumed=TRUE; return E_OK;
    }
    if (++attempts == 1 || exhaust) {
        errdrv = 0;
        errcode = EWRITF;
        longjmp(errbuf, 1);
    }
    references--;
    sft[1].f_use=0; sft[1].f_own=NULL; *consumed=TRUE;
    return E_OK;
}
int main(void)
{
    run=&owner;
    cleanup_started=FALSE; record = allocations = 1;
    references = 2;
    CHECK(fs_sft_claim(0) && fs_sft_claim(1));
    sft[0].f_own=sft[1].f_own=&child; sft[0].f_use=sft[1].f_use=1;
    child_files[0] = NUMSTD;
    child_files[1] = NUMSTD + 1;
    child_dirs[0] = 3;
    CHECK(fs_sft_claim(2)); sft[2].f_own=&owner; sft[2].f_use=1;
    sft[2].f_ofd=&independent_file; independent_file.o_dfd=&independent_file.o_disk;
    owner.p_uft[0]=-1; probe_retirement=TRUE;
    proc_free_owned(&owner);
    CHECK(!allocations && !record && !references && first_closes == 1 &&
          attempts == 2 && invalidations == 1);
    CHECK(blocked_rebinds==3 && sft[2].f_use==2 && owner.p_uft[0]==NUMSTD+2);
    probe_retirement=FALSE;
    { FS_CLOSE_REPORT result;
      CHECK(fs_close_once(0,FALSE,&result)==E_OK && owner.p_uft[0]<0 && sft[2].f_use==1);
      CHECK(fs_close_once(NUMSTD+2,FALSE,&result)==E_OK && !sft[2].f_use && !sft[2].f_own); }
    puts("Retirement rejects current/earlier/later callback alias attachment; independent owner survives: PASS");
    puts("Non-CUIS process cleanup completes after a disk-error longjmp: PASS");
    cleanup_started=FALSE; record = allocations = 1;
    references = 2;
    attempts = invalidations = directories = first_closes = 0;
    exhaust = TRUE;
    CHECK(fs_sft_claim(0) && fs_sft_claim(1));
    sft[0].f_own=sft[1].f_own=&child; sft[0].f_use=sft[1].f_use=1;
    child_files[0]=NUMSTD; child_files[1]=NUMSTD+1;
    proc_free_owned(&owner);
    CHECK(!allocations && !record && references == 1 && first_closes == 1 &&
          attempts == BLKDEVNUM + 1 && invalidations == BLKDEVNUM + 1 && transferred == 1);
    CHECK(sft[1].f_own && sft[1].f_own != &child);
    /* The final interrupted close still owns its reference. A later successful
     * close releases it once; the earlier handle is never closed twice. */
    exhaust = FALSE;
    {
        FS_CLOSE_REPORT result;
        FS_CLEANUP_TOKEN token;
        FS_CLEANUP_STATUS status;
        token.handle=NUMSTD+1; token.incarnation=sft[1].f_incarnation;
        token.reference=sft[1].f_cleanup_issued;
        CHECK(fs_cleanup_snapshot(&token,&status)==E_OK && status.references==1);
        CHECK(kdos_fclose(NUMSTD+1)==EIHNDL && references==1);
        CHECK(fs_cleanup_retry(&token,&result)==E_OK && !references && first_closes==1);
        CHECK(fs_cleanup_retry(&token,&result)==EIHNDL && !references);
    }
    /* Production invalidation bookkeeping must unpublish aliases before reuse.
     * Then actual proc_free_owned must leave the replacement reference alone. */
    cleanup_started=FALSE; record=allocations=1; references=0; exhaust=FALSE;
    CHECK(fs_sft_claim(1)); sft[1].f_own=&child; sft[1].f_use=1;
    child_files[0]=NUMSTD+1; child_files[1]=get_default_handle(1);
    fs_sft_invalidated(1); sft[1].f_own=NULL; sft[1].f_use=0;
    CHECK(child_files[0]<0 && fs_sft_claim(1));
    sft[1].f_own=&owner; sft[1].f_use=1;
    directories=0;
    proc_free_owned(&owner);
    CHECK(!allocations && !record && !references && sft[1].f_own==&owner && sft[1].f_use==1);
    /* The real PROCESS sweep must not infer a detached checked owner as
     * another explicit descriptor belonging to a retiring source. */
    cleanup_started=FALSE; record=allocations=references=1;
    staged_only=TRUE; directories=0;
    for (attempts=0;attempts<NUMSTD;attempts++) child_files[attempts]=-1;
    CHECK(fs_sft_claim(0)); sft[0].f_own=&child; sft[0].f_use=1; sft[0].f_staged_refs=1;
    proc_free_owned(&owner);
    CHECK(!record && !allocations && references==1 && sft[0].f_use==1 &&
          sft[0].f_staged_refs==1 && sft[0].f_own!=&child);
    {
        FS_FILE_REFERENCE detached=FS_FILE_REFERENCE_INIT;
        FS_CLOSE_REPORT result;
        detached.owner=&sft[0]; detached.incarnation=sft[0].f_incarnation; detached.owned=TRUE;
        CHECK(fs_reference_close(&detached,TRUE,&result)==E_OK && !detached.owned &&
              !sft[0].f_use && !sft[0].f_staged_refs && !references);
    }
    puts("Production PROCESS retirement preserves staged reference without retaining source PD: PASS (host)");
    /* One transferred explicit reference and its standard alias. Repeated
     * numeric close consumes the alias, not the residual owner. */
    fs_sft_invalidated(1); sft[1].f_own=NULL; sft[1].f_use=0;
    cleanup_started=FALSE; record=allocations=references=1;
    residual_only=TRUE; directories=attempts=0;
    { unsigned index; for(index=0;index<NUMSTD;index++) child_files[index]=-1; }
    CHECK(fs_sft_claim(1)); sft[1].f_own=&child; sft[1].f_use=2;
    child_files[0]=NUMSTD+1; exhaust=TRUE;
    {
        FS_CLOSE_REPORT result; FS_CLEANUP_TOKEN token;
        CHECK(fs_close_bounded(NUMSTD+1,TRUE,&result)==EWRITF &&
              result.disposition==FS_CLOSE_TRANSFERRED);
        token=result.token; exhaust=FALSE;
        CHECK(fs_close_once(NUMSTD+1,FALSE,&result)==E_OK &&
              child_files[0]==get_default_handle(0) && sft[1].f_use==1);
        proc_free_owned(&owner);
        CHECK(!record && !allocations && references==1 &&
              sft[1].f_cleanup_refs==1 && sft[1].f_own!=&child);
        CHECK(fs_cleanup_retry(&token,&result)==E_OK && !references);
        CHECK(fs_cleanup_retry(&token,&result)==EIHNDL);
    }
    puts("Production retirement after exhausted ordinary aliases leaves only exact residual owner: PASS (host)");
    puts("Exhausted close retries leave one reference without double release: PASS");
    return 0;
}

void kproc_discard_after_free(PD *pd) { (void)kproc_discard(pd); }
