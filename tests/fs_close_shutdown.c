/* Exercise production shutdown and filesystem sync with native file owners. */
#include "emutos.h"
#include "biosext.h" /* panic attributes must precede the reused definition. */
#define FS_SYNC_FIXTURE
#include "fs_close.c"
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
    CHECK(closes == 2 && releases == 2 && !shutdown_errors);
    puts("Native owner shutdown reclaims ordinary references and preserves staged ownership: PASS (host)");
}

int main(void)
{
    FTAB *live = fs_owner_create();

    CHECK(live);
    attach_xfs_file(live, 0);
    buffer.b_bufdrv = 0;
    buffer.b_dm = &media;
    buffer.b_dirty = TRUE;
    bufl[0] = &buffer;
    sync_disk_error = EWRITF;
    provider_error = EGENRL;
    CHECK(fs_sync() == EWRITF && buffer.b_dirty && buffer.b_bufdrv == 0);
    CHECK(live->f_use == 1 && live->f_xfs == &descriptions[0] && !closes);
    CHECK(provider_syncs == 1 && bio_syncs == 1);
    sync_disk_error = E_OK;
    CHECK(fs_sync() == EGENRL && !buffer.b_dirty && live->f_use == 1);
    provider_error = E_OK;
    CHECK(fs_sync() == E_OK && provider_syncs == 3 && bio_syncs == 3);
    buffer.b_dirty = TRUE;
    sync_disk_error = E_CHNG;
    CHECK(fs_sync() == E_CHNG && media_changes == 1 && buffer.b_bufdrv == -1);
    CHECK(fs_sync() == E_OK && media_changes == 1);
    {
        FS_CLOSE_REPORT report;
        CHECK(fs_owner_close_bounded(live, &report) == E_OK && closes == 1);
    }
    puts("Global sync preserves live ownership and retries dirty data after failure: PASS");
    closes = releases = 0;
    native_owner_shutdown();
    return 0;
}
