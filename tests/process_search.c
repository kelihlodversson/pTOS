/* Actual PROCESS snapshot, trusted DTA cache and XFS iterator owners.
 * Only the disk provider and absent MMU/CPU are modeled. */
#define PROCESS_SEARCH_FIXTURE
#define USE_PRODUCTION_XFS_IO
#include "process_files_retirement.c"
#undef main
#include "../fs/xfs_namespace.c"
#include <stdarg.h>

/* The trusted DTA lookup logs and halts if the PROCESS record is missing. */
int kprintf(const char *format, ...)
{
    int result;
    va_list args;

    va_start(args,format);
    result = vfprintf(stderr,format,args);
    va_end(args);
    return result;
}

void halt(void) { abort(); }

LONG drvbits = 1L << 2; /* fixture disk C: */
static FILESYS search_driver;
static struct ptos_xfs_mount search_mount;
const struct ptos_xfs_mount *mint_fat_mount(void) { return &search_mount; }
static LONG media_status;
LONG mint_fat_check(const fcookie *cookie) { CHECK(cookie->fs); return media_status; }

static unsigned acquired, consumed, iterator_acquired, iterator_consumed;
static BOOL cookie_live[4096];
static struct { BOOL live;LONG offset; } positions[64];
static unsigned callback,clone_calls;
static KPROC_FILE_SNAPSHOT *attempt;
static KPROC *parent_owner,*child_owner;
static DTAINFO a,b;
static BOOL close_reentry,close_failure,shutdown_destroy;
static WORD eviction_retire,first_read_retire;
static LONG start(DTAINFO *);
static unsigned new_position(LONG offset)
{
    unsigned i;
    for(i=1;i<ARRAY_SIZE(positions);i++) if(!positions[i].live) {
        positions[i].live=TRUE;positions[i].offset=offset;iterator_acquired++;return i;
    }
    return 0;
}
static long _cdecl directory_root(int drive, fcookie *out)
{
    CHECK(++acquired < ARRAY_SIZE(cookie_live));
    *out = (fcookie){ &search_driver, drive, 0, acquired };
    cookie_live[acquired] = TRUE;
    return E_OK;
}

static long _cdecl directory_dup(fcookie *out, fcookie *source)
{
    if (source->aux) {
        *out = *source;
        return E_OK;
    }
    return directory_root(source->dev, out);
}

static long _cdecl directory_release(fcookie *cookie)
{
    if (cookie->aux)
        return E_OK; /* Entries have no reference; directories do. */
    CHECK(cookie->index > 0 && cookie_live[cookie->index]);
    cookie_live[cookie->index] = FALSE;
    consumed++;
    return E_OK;
}

static long _cdecl directory_lookup(fcookie *dir, const char *name, fcookie *out)
{
    (void)dir;
    (void)name;
    (void)out;
    return EFILNF;
}

static long _cdecl directory_stat(fcookie *cookie, XATTR *attr)
{
    (void)cookie;
    memset(attr, 0, sizeof(*attr));
    attr->mode = XFS_IFREG;
    return E_OK;
}

static DEVDRV * _cdecl directory_getdev(fcookie *cookie, long *special)
{
    (void)cookie;
    *special = EINVFN;
    return NULL;
}

static long _cdecl directory_open(DIR *dir, int flags)
{
    CHECK(flags == TOS_SEARCH && cookie_live[dir->fc.index]);
    dir->index = new_position(0);
    return dir->index ? E_OK : ENHNDL;
}

static BOOL directory_valid(const DIR *dir)
{
    return dir->fc.fs == &search_driver && cookie_live[dir->fc.index] &&
        dir->index > 0 && dir->index < ARRAY_SIZE(positions) && positions[dir->index].live;
}

static long _cdecl directory_read(DIR *dir, char *name, int cap, fcookie *entry)
{
    LONG offset;

    CHECK(directory_valid(dir));
    offset = positions[dir->index].offset++;
    if(first_read_retire) {
        WORD mode=first_read_retire;first_read_retire=0;
        if(mode==1) process_files_retire(&parent_owner->files);
        else if(mode==2) kproc_destroy(&caller);
        else CHECK(kproc_begin_file_cleanup(&caller));
    }
    if(callback==5) { callback=0;kproc_destroy(&caller); }
    if(callback==8) { callback=0; xfs_invalidate_fat_drive(dir->fc.dev); }
    if(offset>=3) return ENMFIL;
    strlcpy(name, offset == 0 ? "A.TXT" : offset == 1 ? "B.TXT" : "C.TXT", cap);
    *entry = (fcookie){ &search_driver, dir->fc.dev, 1, 0 };
    return E_OK;
}
static long _cdecl directory_clone(DIR *out, const DIR *source)
{
    LONG offset;
    CHECK(directory_valid(source));clone_calls++;offset=positions[source->index].offset;
    if(callback==1) { callback=0;kproc_files_snapshot_end(&attempt); }
    if(callback==2) { callback=0;kproc_destroy(&caller); }
    if(callback==7) { callback=0;kproc_destroy(&child); }
    if(callback==3 && clone_calls%2==0) return ENSMEM;
    if(callback==4) { callback=0;errcode=E_CHNG;errdrv=2;rwerr=E_CHNG;longjmp(errbuf,1); }
    if(callback==9) { callback=0; xfs_invalidate_fat_drive(source->fc.dev); }
    out->index = new_position(offset);
    return out->index ? E_OK : ENHNDL;
}
static long _cdecl directory_close(DIR *dir)
{
    CHECK(directory_valid(dir));
    positions[dir->index].live = FALSE;
    iterator_consumed++;
    if(eviction_retire) {
        WORD mode=eviction_retire;eviction_retire=0;
        if(mode==1) process_files_retire(&parent_owner->files);
        else kproc_destroy(&caller);
    }
    if(shutdown_destroy) {
        WORD i;
        shutdown_destroy=FALSE;
        CHECK(kproc_find(&caller)==parent_owner && parent_owner->files.retiring);
        for(i=0;i<KPROC_DTAS;i++)
            CHECK(!parent_owner->dtas[i].va && !parent_owner->dtas[i].directory);
        kproc_destroy(&caller);
    }
    if(close_reentry) {
        PD *saved=run;close_reentry=FALSE;run=&child;
        CHECK(start(&a)==E_OK);run=saved;
    }
    return close_failure?EWRITF:E_OK;
}
static long _cdecl read_label(fcookie *dir, char *out, int size)
{
    CHECK(cookie_live[dir->index] && size>=12);
    strcpy(out,"TEST LABEL");
    return E_OK;
}
static FILESYS search_driver = {
    .root = directory_root,
    .lookup = directory_lookup,
    .getxattr = directory_stat,
    .dupcookie = directory_dup,
    .release = directory_release,
    .getdev = directory_getdev,
    .opendir = directory_open,
    .readdir = directory_read,
    .readlabel = read_label,
    .closedir = directory_close
};
static struct ptos_xfs_extensions search_extensions = {
    .version = PTOS_XFS_EXT_VERSION,
    .size = sizeof(search_extensions),
    .clone_dir = directory_clone
};

static LONG start(DTAINFO *dta)
{
    PROCESS_FILE_OPERATION operation=PROCESS_FILE_OPERATION_INIT;
    PD *process=run;
    LONG result;
    CHECK(process_files_search_begin(run,&operation)==E_OK);
    kproc_dta_forget(run,dta);
    result=xfs_do_sfirst_at("C:\\*.TXT",0,dta);
    if(result==E_OK) kproc_dta_save(run,dta);
    if(operation.table && (operation.table->retiring ||
        kproc_live_pd(operation.owner)!=process)) result=EACCDN;
    process_files_operation_end(&operation);return result;
}
static LONG advance(DTAINFO *dta)
{
    PROCESS_FILE_OPERATION operation=PROCESS_FILE_OPERATION_INIT;
    LONG result;
    CHECK(process_files_search_begin(run,&operation)==E_OK);
    if(!kproc_dta_restore(run,dta)) result=ENMFIL;
    else result=xfs_do_snext_at(dta);
    if(result==E_OK) kproc_dta_save(run,dta);
    else if(result==ENMFIL) kproc_dta_forget(run,dta);
    process_files_operation_end(&operation);return result;
}
static void setup(void)
{
    CHECK(!kproc_list && !retired_processes && !attempt && acquired==consumed && iterator_acquired==iterator_consumed);
    run=&caller;memset(&caller,0,sizeof(caller));memset(&child,0,sizeof(child));
    CHECK(kproc_create(&caller) && kproc_create(&child));
    parent_owner=kproc_find(&caller);child_owner=kproc_find(&child);
    parent_owner->aspace=child_owner->aspace=(ASPACE *)1;
    parent_owner->dta=&a;child_owner->dta=NULL;caller.p_curdrv=child.p_curdrv=2;
    CHECK(start(&a)==E_OK && !strcmp(a.dt_fname,"A.TXT"));
}
static void finish(void)
{
    kproc_files_snapshot_end(&attempt);callback=0;
    kproc_destroy(&caller);kproc_destroy(&child);
    CHECK(!kproc_list && !retired_processes && allocations==frees);
    CHECK(!xfs_searches && !search_capacity && !search_count);
    CHECK(acquired==consumed && iterator_acquired==iterator_consumed);
}
static LONG verify_name(void *expected, const char *name, WORD bytes, const XATTR *attr,
                        LONG status)
{
    CHECK(bytes == (WORD)strlen(expected) + 1 && !strcmp(name, expected));
    if (attr)
        CHECK(status == E_OK && attr->mode == XFS_IFREG);
    return E_OK;
}

static void test_legacy_filter(void)
{
    XFS_DTA_HEADER header;
    PROCESS_FILE_OPERATION op=PROCESS_FILE_OPERATION_INIT;
    LONG handle;
    DTAINFO copy;
    setup();
    memcpy(&header,&a,sizeof(header));
    memcpy(&handle,header.handle,sizeof(handle));
    CHECK(handle>0 && !header.attr && !memcmp(header.pattern,"????????TXT",11));
    CHECK(header.version==1 && !memcmp(header.reserved,"\0\0\0",4));
    CHECK(xfs_do_closedir(handle)==EIHNDL);
    CHECK(process_files_search_begin(run,&op)==E_OK);
    copy=a;
    CHECK(xfs_do_snext_at(&copy)==ENMFIL);
    kproc_dta_forget(run,&a);
    CHECK(xfs_do_sfirst_at("C:\\*.*",FA_VOL,&a)==E_OK);
    CHECK(a.dt_fattr==FA_VOL && !strcmp(a.dt_fname,"TEST LABEL") && !a.dt_fileln &&
          !a.dt_td.time && !a.dt_td.date && !search_count);
    CHECK(xfs_do_snext_at(&a)==ENMFIL);
    CHECK(xfs_do_sfirst_at("C:\\MISSING.*",FA_VOL,&a)==EFILNF);
    CHECK(xfs_do_sfirst_at("C:\\*.*",FA_VOL|FA_SUBDIR,&a)==E_OK &&
          a.dt_fattr==FA_VOL && !strcmp(a.dt_fname,"TEST LABEL"));
    kproc_dta_save(run,&a);
    process_files_operation_end(&op);
    CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
    CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==E_OK);
    CHECK(kproc_files_snapshot_seal(attempt)==E_OK);
    kproc_files_snapshot_commit(attempt,child_owner);
    kproc_files_snapshot_end(&attempt);
    CHECK(advance(&a)==E_OK && !strcmp(a.dt_fname,"A.TXT"));
    run=&child;
    CHECK(advance(&a)==E_OK && !strcmp(a.dt_fname,"A.TXT"));
    finish();
    puts("Legacy DTA opaque ID, FCB bytes, volume-only terminal and independent label-first searches: PASS");
}

static void test_directory_handle_fork(void)
{
    LONG handle;
    unsigned order;

    for (order = 0; order < 2; order++) {
        setup();
        handle = xfs_do_opendir("C:/", TOS_SEARCH);
        CHECK(handle > 0);
        CHECK(xfs_do_readdir(handle, 2, verify_name, "A.TXT", FALSE) == ERANGE);
        run = &child;
        CHECK(xfs_do_closedir(handle) == EIHNDL);
        run = &caller;
        CHECK(kproc_files_snapshot_begin(parent_owner, &attempt) == E_OK);
        CHECK(kproc_files_snapshot_prepare(attempt, child_owner, PROCESS_FILES_ALL) == E_OK);
        CHECK(kproc_files_snapshot_seal(attempt) == E_OK);
        kproc_files_snapshot_commit(attempt, child_owner);
        kproc_files_snapshot_end(&attempt);
        run = order ? &child : &caller;
        CHECK(xfs_do_readdir(handle, 14, verify_name, "A.TXT", TRUE) == E_OK);
        CHECK(xfs_do_readdir(handle, 14, verify_name, "B.TXT", FALSE) == E_OK);
        kproc_destroy(run);
        run = order ? &caller : &child;
        CHECK(xfs_do_readdir(handle, 14, verify_name, "A.TXT", FALSE) == E_OK);
        CHECK(xfs_do_readdir(handle, 14, verify_name, "B.TXT", TRUE) == E_OK);
        close_failure = TRUE;
        CHECK(xfs_do_closedir(handle) == EWRITF);
        close_failure = FALSE;
        CHECK(xfs_do_closedir(handle) == EIHNDL);
        finish();
    }
    puts("PROCESS fork with a pending directory entry, independent continuation and consuming close: PASS");
}

static void test_directory_media_change(void)
{
    LONG handle;
    unsigned scenario;

    for (scenario=0; scenario<3; scenario++) {
        setup();
        handle=xfs_do_opendir("C:/",TOS_SEARCH);
        CHECK(handle>0);
        if (scenario==0) {
            /* The callback returns an entry from the removed disk. */
            callback=8;
            CHECK(xfs_do_readdir(handle,14,verify_name,"undeliverable",TRUE)==EIHNDL);
            CHECK(!callback && !kproc_dta_restore(&caller,&a));
        } else if (scenario==1) {
            CHECK(xfs_do_readdir(handle,2,verify_name,"A.TXT",FALSE)==ERANGE);
            media_status=E_CHNG;
            CHECK(xfs_do_readdir(handle,14,verify_name,"undeliverable",FALSE)==EIHNDL);
            media_status=E_OK;
        } else {
            kproc_dta_forget(&caller,&a);
            callback=9;
            CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
            CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==EACCDN);
            CHECK(!callback);
            kproc_files_snapshot_end(&attempt);
        }
        CHECK(xfs_do_readdir(handle,14,verify_name,"undeliverable",FALSE)==EIHNDL);
        CHECK(xfs_do_rewinddir(handle)==EIHNDL);
        CHECK(xfs_do_closedir(handle)==E_OK);
        CHECK(xfs_do_closedir(handle)==EIHNDL);
        finish();
    }
    puts("Removal during directory read, pending delivery and fork preserves a single consuming close: PASS");
}

static void test_directory_handle_growth(void)
{
    LONG handles[24];
    unsigned i;
    setup();
    for (i = 0; i < ARRAY_SIZE(handles); i++) {
        handles[i] = xfs_do_opendir("C:/", TOS_SEARCH);
#if CONF_XFS_MAX_SEARCHES
        if (i + 1 == CONF_XFS_MAX_SEARCHES) {
            CHECK(handles[i] == ENHNDL);
            break;
        }
#endif
        CHECK(handles[i] > 0);
    }
    while (i) {
        i--;
        CHECK(xfs_do_readdir(handles[i], 14, verify_name, "A.TXT", FALSE) == E_OK);
        CHECK(xfs_do_closedir(handles[i]) == E_OK);
        CHECK(xfs_do_closedir(handles[i]) == EIHNDL);
    }
    finish();
}

int main(void)
{
    unsigned mode;
    CHECK(ptos_xfs_prepare_mount(&search_mount, &search_driver, &search_extensions) == E_OK);
    test_legacy_filter();
    test_directory_handle_fork();
    test_directory_media_change();
    test_directory_handle_growth();
    for(mode=0;mode<2;mode++) {
        UBYTE expected[offsetof(DTAINFO,dt_fattr)];
        setup();CHECK(start(&b)==E_OK);
        CHECK(kproc_dta_restore(&caller,&a));memcpy(expected,&a,sizeof(expected));
        CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
        CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==E_OK);
        CHECK(child_owner->dta==NULL && !child_owner->dtas[0].va);
        CHECK(kproc_files_snapshot_seal(attempt)==E_OK);
        kproc_files_snapshot_commit(attempt,child_owner);kproc_files_snapshot_end(&attempt);
        CHECK(child_owner->dta==&a);
        memset(&a,0xa5,offsetof(DTAINFO,dt_fattr));
        CHECK(kproc_dta_restore(&child,&a));
        CHECK(!memcmp(expected,&a,sizeof(expected)));
        if(mode) kproc_destroy(&caller);
        else { CHECK(advance(&a)==E_OK && !strcmp(a.dt_fname,"B.TXT")); }
        run=&child;CHECK(advance(&a)==E_OK && !strcmp(a.dt_fname,"B.TXT"));
        CHECK(advance(&b)==E_OK && !strcmp(b.dt_fname,"B.TXT"));
        CHECK(advance(&a)==E_OK && !strcmp(a.dt_fname,"C.TXT"));
        CHECK(advance(&a)==ENMFIL);
        kproc_destroy(&child);
        if(!mode) { run=&caller;CHECK(advance(&a)==E_OK && !strcmp(a.dt_fname,"C.TXT")); }
        finish();
    }
    puts("Production PROCESS/DTA/XFS snapshot: independent cursors, two DTAs, parent-first/child-first cleanup and exact refs: PASS");
    for(mode=0;mode<5;mode++) {
        LONG error;
        setup();CHECK(start(&b)==E_OK);
        if(mode==0) search_extensions.clone_dir=NULL;
        if(mode==3) clone_calls=0;
        CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
        callback=mode;
        error=kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL);
        CHECK(error<0 && !child_owner->dtas[0].va && !child_owner->dta);
        callback=0;search_extensions.clone_dir=directory_clone;
        finish();
    }
    puts("Unsupported iterator, reentrant abort, source retirement, partial provider failure and disk-error rollback preserve exact baselines: PASS");
    setup();
    CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);fail_allocate=TRUE;
    CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==ENSMEM);
    fail_allocate=FALSE;kproc_files_snapshot_end(&attempt);
    CHECK(acquired-consumed==1 && iterator_acquired-iterator_consumed==1);
    CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
    CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==E_OK);
    kproc_files_snapshot_end(&attempt);finish();
    puts("Trusted search metadata allocation failure releases admission and permits an exact retry: PASS");
    setup();
    {
        static DTAINFO searches[KPROC_DTAS+1];
        static PD unrelated;
        WORD i;
        XFS_SEARCH *block;
        for(i=0;i<KPROC_DTAS+1;i++) CHECK(start(&searches[i])==E_OK);
        CHECK(advance(&a)==ENMFIL && advance(&searches[0])==ENMFIL);
        CHECK(acquired-consumed==KPROC_DTAS && iterator_acquired-iterator_consumed==KPROC_DTAS);
        CHECK(xfs_search_alloc(&block) == E_OK);
        block->owner=(DTA *)&unrelated;block->proc=&unrelated;
        {
            XFS_DOS_ATTR attr;
            char name[LEN_ZFNAME];

            CHECK(xfs_root(&search_mount, 2, &block->iterator.directory) == E_OK);
            CHECK(xfs_readdir(&block->iterator.directory, name, sizeof(name), &attr) == E_OK);
            block->iterator.owned = TRUE;
        }
        CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
#if CONF_XFS_MAX_SEARCHES
        CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==ENHNDL);
#else
        CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==E_OK);
#endif
        CHECK(!child_owner->dtas[0].va);kproc_files_snapshot_end(&attempt);
        CHECK(acquired-consumed==KPROC_DTAS+1 && iterator_acquired-iterator_consumed==KPROC_DTAS+1);
        xfs_search_free(block);
        CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
        CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==E_OK);
        kproc_files_snapshot_end(&attempt);
    }
    finish();
    puts("Trusted DTA eviction, configured directory budget and independent snapshot holds: PASS");
    for(mode=1;mode<=2;mode++) {
        static DTAINFO searches[KPROC_DTAS];
        WORD i;
        setup();
        for(i=0;i<KPROC_DTAS-1;i++) CHECK(start(&searches[i])==E_OK);
        CHECK(acquired-consumed==KPROC_DTAS);
        eviction_retire=(WORD)mode;
        CHECK(start(&searches[KPROC_DTAS-1])==EACCDN && !eviction_retire);
        CHECK(acquired==consumed && iterator_acquired==iterator_consumed);
        CHECK(!xfs_searches && !search_capacity && !search_count);
        finish();
    }
    puts("Full-cache eviction retirement/destruction closes the pending uncached search before releasing its PROCESS identity: PASS");
    for(mode=1;mode<=2;mode++) {
        setup();first_read_retire=(WORD)mode;
        CHECK(start(&b)==EACCDN && !first_read_retire);
        CHECK(acquired==consumed && iterator_acquired==iterator_consumed);
        CHECK(!xfs_searches && !search_capacity && !search_count);
        finish();
    }
    puts("Retirement during the first provider read closes its uncached iterator for both live and destroyed PROCESSes: PASS");
    setup();first_read_retire=3;
    CHECK(start(&b)==EACCDN && !first_read_retire);
    CHECK(acquired-consumed==1 && iterator_acquired-iterator_consumed==1);
    finish();
    puts("Closed cleanup admission during the first provider read rejects and consumes the uncached iterator: PASS");
    setup();
    {
        XFS_SEARCH *search=NULL;
        ULONG i;
        for(i=0;i<search_capacity;i++) if(xfs_searches[i] && xfs_searches[i]->process==parent_owner) search=xfs_searches[i];
        CHECK(search);search->process=NULL;
        CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
        CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==EACCDN);
        kproc_files_snapshot_end(&attempt);search->process=parent_owner;
    }
    finish();
    puts("Stale raw-PD iterator association fails canonical PROCESS admission before publication: PASS");
    setup();CHECK(start(&b)==E_OK);
    CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
    CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==E_OK);
    xfs_invalidate_fat_drive(2);
    CHECK(!kproc_files_snapshot_validate(attempt));kproc_files_snapshot_end(&attempt);
    CHECK(acquired==consumed && iterator_acquired==iterator_consumed);
    CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
    CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==E_OK);
    kproc_files_snapshot_end(&attempt);finish();
    puts("Authoritative FAT media invalidation closes published and staged owners, removes stale DTA witnesses and admits a fresh snapshot: PASS");
    setup();callback=5;close_reentry=TRUE;CHECK(advance(&a)==EACCDN);
    run=&child;CHECK(advance(&a)==E_OK && !strcmp(a.dt_fname,"B.TXT"));finish();
    setup();close_failure=TRUE;
    kproc_dta_forget(&caller,&a);kproc_dta_forget(&caller,&a);
    CHECK(acquired==consumed && iterator_acquired==iterator_consumed);close_failure=FALSE;finish();
    setup();callback=7;
    CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
    CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==EACCDN);finish();
    puts("In-flight source retirement and target retirement during provider clone release each exact owner once: PASS");
    setup();CHECK(start(&b)==E_OK);shutdown_destroy=TRUE;
    kproc_files_shutdown();
    CHECK(!shutdown_destroy && !kproc_find(&caller));
    CHECK(acquired==consumed && iterator_acquired==iterator_consumed);
    CHECK(!xfs_searches && !search_capacity && !search_count);
    finish();
    puts("Shutdown detaches every DTA before a close callback destroys its registered PROCESS; exact iterator and metadata baseline: PASS");
    setup();CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
    CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_STANDARD)==E_OK);
    CHECK(kproc_files_snapshot_seal(attempt)==E_OK);kproc_files_snapshot_commit(attempt,child_owner);
    CHECK(!child_owner->dta && !child_owner->dtas[0].va);finish();
    puts("Ordinary Pexec standard-descriptor handoff leaves searches fresh: PASS");
    return 0;
}
