/* Explicit shutdown composes production sweep, SFT recovery and FAT reclaim.
 * Disk failures/cluster storage are injected; no CPU switch is modeled. */
#include "emutos.h"
#include "biosext.h" /* panic attributes must precede the reused definition. */
#define FS_SYNC_FIXTURE
#define main close_backend_fixture_main
#include "fs_close.c"
#undef main
#include "../bdos/xshutdown.c"
static unsigned shutdown_errors;
static unsigned provider_syncs, bio_syncs;
static LONG provider_error;
static unsigned media_changes;

LONG fs_media_changed(WORD drive)
{
    CHECK(drive == 0);
    media_changes++;
    buffer.b_bufdrv = -1;
    return E_OK;
}


LONG xfs_sync_providers(void)
{
    provider_syncs++;
    CHECK(fs_sync() == EACCDN);
    return provider_error;
}

LONG xfs_bio_sync_all(void)
{
    bio_syncs++;
    return E_OK;
}

int kprintf(const char *format,...)
{ CHECK(!strncmp(format,"Shutdown:",9)); shutdown_errors++; return 0; }

#if CONF_WITH_PROCESS_FILES
static void native_owner_shutdown(void)
{
    FTAB *first = fs_owner_create();
    FTAB *second = fs_owner_create();
    FS_FILE_REFERENCE staged = FS_FILE_REFERENCE_INIT;

    CHECK(first && second);
    attach_xfs_file(first, 0);
    attach_xfs_file(second, 1);
    CHECK(fs_reference_unpublish(second, second->f_incarnation, &staged) == E_OK);

    close_files();
    CHECK(closes == 1 && releases == 1 && fs_owner_first() == second);
    CHECK(second->f_use == 1 && second->f_staged_refs == 1);
    CHECK(fs_reference_unpin(&staged) == E_OK && !fs_owner_first());
    close_files();
    CHECK(closes == 2 && releases == 2 && shutdown_errors == 2);
    puts("Native owner shutdown reclaims ordinary references and preserves staged ownership: PASS (host)");
}
#endif

int main(void)
{
    FS_CLOSE_REPORT result;
    FS_CLEANUP_TOKEN ticket;
    FS_CLEANUP_STATUS status;
    open_file();
    file.o_dmd=&media; file.o_disk.o_flag=O_UNLINKED; file.o_disk.o_strtcl=2;
    chain_fixture=TRUE; cluster_chain[2]=3; cluster_chain[3]=0xffff;
    buffer.b_dirty=FALSE; buffer.b_dm=&media;
    fail_disk=TRUE;
    CHECK(fs_close_bounded(NUMSTD,TRUE,&result)==EWRITF &&
          result.disposition==FS_CLOSE_TRANSFERRED && !freed);
    ticket=result.token;
    CHECK(file.o_disk.o_strtcl==2 && file.o_disk.o_reclaim_next==3 &&
          (file.o_disk.o_flag&O_RECLAIM_PENDING));
    close_files(); /* still failing: bounded, observable, ownership preserved */
    CHECK(shutdown_errors==1 && !freed && sft[0].f_use==1 && sft[0].f_cleanup_refs==1);
    CHECK(fs_cleanup_snapshot(&ticket,&status)==E_OK && status.state==FS_CLEANUP_PENDING);
    fail_disk=FALSE;
    close_files(); /* explicit shutdown can now finish the service-owned close */
    CHECK(freed==1 && !sft[0].f_use && !sft[0].f_cleanup_refs && !file.o_disk.o_strtcl &&
          !(file.o_disk.o_flag&O_RECLAIM_PENDING) && !cluster_chain[2] && !cluster_chain[3]);
    CHECK(fs_cleanup_snapshot(&ticket,&status)==E_OK && status.state==FS_CLEANUP_COMPLETE);
    CHECK(fs_cleanup_retry(&ticket,&result)==EIHNDL);
    close_files(); CHECK(freed==1 && shutdown_errors==1);
    chain_fixture=FALSE;
    open_file();
    CHECK(ixforce(0,NUMSTD,&owner)==E_OK && sft[0].f_use==2);
    fail_disk=TRUE;
    CHECK(fs_close_bounded(NUMSTD,TRUE,&result)==EWRITF && sft[0].f_cleanup_refs==1);
    fail_disk=FALSE;
    close_files();
    CHECK(freed==2 && !sft[0].f_use && !sft[0].f_cleanup_refs && owner.p_uft[0]<0);
    /* Service recovery must progress without stealing an independent staged
     * owner; final shutdown reports that outstanding owner instead. */
    open_file(); sft[0].f_use=2; sft[0].f_staged_refs=1; fail_disk=TRUE;
    CHECK(fs_close_bounded(NUMSTD,TRUE,&result)==EWRITF && sft[0].f_cleanup_refs==1);
    ticket=result.token; fail_disk=FALSE;
    close_files();
    CHECK(freed==2 && sft[0].f_use==1 && sft[0].f_staged_refs==1 &&
          !sft[0].f_cleanup_refs && shutdown_errors==2);
    CHECK(fs_cleanup_retry(&ticket,&result)==EIHNDL);
    {
        FS_FILE_REFERENCE staged=FS_FILE_REFERENCE_INIT;
        staged.owner=&sft[0]; staged.incarnation=sft[0].f_incarnation; staged.owned=TRUE;
        CHECK(fs_reference_close(&staged,TRUE,&result)==E_OK && !staged.owned &&
              freed==3 && !sft[0].f_staged_refs);
    }
    close_files(); CHECK(shutdown_errors==2 && freed==3);
    open_file();
    sync_disk_error = EWRITF;
    provider_error = EGENRL;
    CHECK(fs_sync() == EWRITF && buffer.b_dirty && buffer.b_bufdrv == 0);
    CHECK(sft[0].f_use == 1 && sft[0].f_ofd == &file && freed == 3);
    CHECK(provider_syncs == 1 && bio_syncs == 1);
    sync_disk_error = E_OK;
    CHECK(fs_sync() == EGENRL && !buffer.b_dirty && sft[0].f_use == 1);
    provider_error = E_OK;
    CHECK(fs_sync() == E_OK && provider_syncs == 3 && bio_syncs == 3);
    buffer.b_dirty = TRUE;
    sync_disk_error = E_CHNG;
    CHECK(fs_sync() == E_CHNG && media_changes == 1 && buffer.b_bufdrv == -1);
    CHECK(fs_sync() == E_OK && media_changes == 1);
    CHECK(fs_close_bounded(NUMSTD, TRUE, &result) == E_OK && freed == 4);
    puts("Global sync preserves live ownership and retries dirty data after failure: PASS");
    puts("Production shutdown recovers service reference without consuming staged owner: PASS (host)");
    puts("Production shutdown: bounded residual failure, unlinked FAT recovery, mixed live/service aliases and exactly once: PASS (host)");
#if CONF_WITH_PROCESS_FILES
    native_owner_shutdown();
#endif
    return 0;
}
