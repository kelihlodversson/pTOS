/* Actual PROCESS descriptors and directory-fd fork snapshots.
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
static unsigned acquired, retired_cookies;
LONG fs_media_changed(WORD drive)
{
    retired_cookies = acquired;
    xfs_invalidate_fat_drive(drive);
    return E_CHNG;
}
LONG mint_fat_check(const fcookie *cookie) { CHECK(cookie->fs); return cookie->index <= retired_cookies ? E_CHNG : E_OK; }

static unsigned consumed, iterator_acquired, iterator_consumed;
static BOOL cookie_live[4096];
static struct { BOOL live;LONG offset; } positions[64];
static unsigned callback,clone_calls;
static KPROC_FILE_SNAPSHOT *attempt;
static KPROC *parent_owner,*child_owner;
static BOOL close_failure;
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
    if(callback==8) { callback=0; fs_media_changed(dir->fc.dev); }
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
    if(callback==9) { callback=0; fs_media_changed(source->fc.dev); }
    out->index = new_position(offset);
    return out->index ? E_OK : ENHNDL;
}
static long _cdecl directory_close(DIR *dir)
{
    CHECK(directory_valid(dir));
    positions[dir->index].live = FALSE;
    iterator_consumed++;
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

static void setup(void)
{
    CHECK(!kproc_list && !retired_processes && !attempt && acquired==consumed && iterator_acquired==iterator_consumed);
    run=&caller;memset(&caller,0,sizeof(caller));memset(&child,0,sizeof(child));
    CHECK(kproc_create(&caller) && kproc_create(&child));
    parent_owner=kproc_find(&caller);child_owner=kproc_find(&child);
    parent_owner->aspace=child_owner->aspace=(ASPACE *)1;
    caller.p_curdrv=child.p_curdrv=2;
}
static void finish(void)
{
    unsigned i;
    kproc_files_snapshot_end(&attempt);callback=0;
    kproc_destroy(&caller);kproc_destroy(&child);
    CHECK(!kproc_list && !retired_processes && allocations==frees);
    for (i = 0; i < OPNFILES; i++)
        CHECK(!sft[i].f_own);
    CHECK(acquired==consumed && iterator_acquired==iterator_consumed);
}
static LONG verify_name(void *expected, const UBYTE *record, LONG bytes)
{
    struct ptos_dirent h;
    struct ptos_dirstat st;
    memcpy(&h, record, sizeof(h));
    CHECK(h.reclen == (ULONG)bytes && h.namelen == strlen(expected));
    CHECK(!strcmp((const char *)record + sizeof(h), expected));
    if (h.stat_offset) {
        memcpy(&st, record + h.stat_offset, sizeof(st));
        CHECK(st.status == E_OK && st.mode == XFS_IFREG);
    }
    return E_OK;
}

static void test_directory_handle_fork(void)
{
    LONG handle;
    unsigned order;

    for (order = 0; order < 2; order++) {
        setup();
        handle = xfs_do_open("C:/", FO_DIRECTORY | FO_SHORTNAME);
        CHECK(handle > 0);
        CHECK(xfs_read_kernel_entry(handle, 2, verify_name, "A.TXT") == ERANGE);
        run = &child;
        CHECK(xclose(handle) == EIHNDL);
        run = &caller;
        CHECK(kproc_files_snapshot_begin(parent_owner, &attempt) == E_OK);
        CHECK(kproc_files_snapshot_prepare(attempt, child_owner, PROCESS_FILES_ALL) == E_OK);
        CHECK(kproc_files_snapshot_seal(attempt) == E_OK);
        kproc_files_snapshot_commit(attempt, child_owner);
        kproc_files_snapshot_end(&attempt);
        run = order ? &child : &caller;
        CHECK(xfs_read_kernel_entry(handle, 14, verify_name, "A.TXT") == E_OK);
        CHECK(xfs_read_kernel_entry(handle, 14, verify_name, "B.TXT") == E_OK);
        kproc_destroy(run);
        run = order ? &caller : &child;
        CHECK(xfs_read_kernel_entry(handle, 14, verify_name, "A.TXT") == E_OK);
        CHECK(xfs_read_kernel_entry(handle, 14, verify_name, "B.TXT") == E_OK);
        close_failure = TRUE;
        CHECK(xclose(handle) == EWRITF);
        close_failure = FALSE;
        CHECK(xclose(handle) == EIHNDL);
        finish();
    }
    puts("PROCESS fork with a pending directory entry, independent continuation and consuming close: PASS");
}

static void test_directory_media_change(void)
{
    LONG handle;
    unsigned scenario;
    FS_HANDLE file;

    for (scenario=0; scenario<3; scenario++) {
        setup();
        handle=xfs_do_open("C:/", FO_DIRECTORY | FO_SHORTNAME);
        CHECK(handle>0);
        if (scenario==0) {
            /* The callback returns an entry from the removed disk. */
            callback=8;
            CHECK(xfs_read_kernel_entry(handle, 14, verify_name, "undeliverable")==E_CHNG);
            CHECK(!callback);
        } else if (scenario==1) {
            CHECK(xfs_read_kernel_entry(handle, 2, verify_name, "A.TXT")==ERANGE);
            fs_media_changed(2);
            CHECK(xfs_read_kernel_entry(handle, 14, verify_name, "undeliverable")==E_CHNG);
        } else {
            callback=9;
            CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
            CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==E_CHNG);
            CHECK(!callback);
            kproc_files_snapshot_end(&attempt);
        }
        CHECK(xfs_read_kernel_entry(handle, 14, verify_name, "undeliverable")==E_CHNG);
        CHECK(fs_handle_lookup(handle, &file) == E_OK && xfs_handle_seek(&file, 0, 0) == E_CHNG);
        CHECK(xclose(handle)==E_OK);
        CHECK(xclose(handle)==EIHNDL);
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
        handles[i] = xfs_do_open("C:/", FO_DIRECTORY | FO_SHORTNAME);
        CHECK(handles[i] > 0);
    }
    while (i) {
        i--;
        CHECK(xfs_read_kernel_entry(handles[i], 14, verify_name, "A.TXT") == E_OK);
        CHECK(xclose(handles[i]) == E_OK);
        CHECK(xclose(handles[i]) == EIHNDL);
    }
    finish();
}

int main(void)
{
    unsigned mode;
    CHECK(ptos_xfs_prepare_mount(&search_mount, &search_driver, &search_extensions) == E_OK);
    test_directory_handle_fork();
    test_directory_media_change();
    test_directory_handle_growth();
    for(mode=0;mode<5;mode++) {
        LONG error;
        setup();
        CHECK(xfs_do_open("C:/", FO_DIRECTORY | FO_SHORTNAME)>0);
        CHECK(xfs_do_open("C:/", FO_DIRECTORY | FO_SHORTNAME)>0);
        if(mode==0) search_extensions.clone_dir=NULL;
        if(mode==3) clone_calls=0;
        CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
        callback=mode;
        error=kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL);
        CHECK(error<0);
        callback=0;search_extensions.clone_dir=directory_clone;
        finish();
    }
    puts("Unsupported iterator, reentrant abort, source retirement, partial provider failure and disk-error rollback preserve exact baselines: PASS");
    setup();
    CHECK(xfs_do_open("C:/", FO_DIRECTORY | FO_SHORTNAME)>0);
    CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
    fail_allocate=TRUE;
    CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==ENSMEM);
    fail_allocate=FALSE;
    kproc_files_snapshot_end(&attempt);
    CHECK(kproc_files_snapshot_begin(parent_owner,&attempt)==E_OK);
    CHECK(kproc_files_snapshot_prepare(attempt,child_owner,PROCESS_FILES_ALL)==E_OK);
    kproc_files_snapshot_end(&attempt);
    finish();
    puts("Directory snapshot allocation rollback, retry and exact ownership: PASS");
    return 0;
}
