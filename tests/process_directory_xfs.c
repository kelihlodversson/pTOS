/* Production XFS resolver/table; driver cookies have real counted ownership. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#include "../fs/xfs_namespace.c"
#include "volume_label.h"
#include "xfs_time.h"
#define CHECK(c) do { if (!(c)) { fprintf(stderr,"xfs:%d: %s\n",__LINE__,#c); __builtin_abort(); } } while (0)
static PD parent, child, grandchild;
static UBYTE parent_drive, child_drive, grandchild_drive;
PD *run = &parent;
static FS_ERROR_STATE test_disk_error;
FS_ERROR_STATE *fs_error_current(void) { return &test_disk_error; }
LONG drvbits;
LONG drvrem;
BLKDEV blkdev[BLKDEVNUM];
static UBYTE parent_dirs[NUMCURDIR], child_dirs[NUMCURDIR], grandchild_dirs[NUMCURDIR];
static unsigned char live[4096];
static BOOL release_reentry, removing;
static unsigned acquired, released, heap_objects;
static LONG lookup_error;
static unsigned fault_kind, root_calls;
static LONG fault_code;
static unsigned unpublished_closes, unpublished_releases;
static BOOL reject_open;
static long last_start;
static WORD last_device;
FTAB sft[OPNFILES];
static FTAB file_owner;
static PROCESS_FILES descriptor_table = { .owner = (KPROC *)&parent };

/* The resolver owns the provider file until descriptor publication. */
FTAB *fs_owner_create(void)
{
    CHECK(!file_owner.f_dynamic);
    file_owner.f_dynamic = TRUE;
    file_owner.f_use = 1;
    return &file_owner;
}

void fs_owner_discard(FTAB *owner)
{
    CHECK(owner == &file_owner && owner->f_dynamic);
    memset(owner, 0, sizeof(*owner));
}

BOOL fs_sft_claim(int slot) { (void)slot; abort(); }
PROCESS_FILES *kproc_files(PD *pd)
{ return pd == &parent ? &descriptor_table : NULL; }
PD *kproc_live_pd(const KPROC *owner)
{ return owner == descriptor_table.owner ? &parent : NULL; }
BOOL process_files_managed(PD *pd) { return kproc_files(pd) != NULL; }

LONG process_files_open_begin(PD *pd, FTAB *owner, PROCESS_FD max_fd)
{
    CHECK(pd == &parent && owner == &file_owner && owner->f_dynamic);
    return reject_open || max_fd < NUMSTD ? ENHNDL : NUMSTD;
}

LONG process_files_open_end(PD *pd, PROCESS_FD fd, FTAB *owner, UBYTE flags)
{
    CHECK(pd == &parent && fd == NUMSTD && owner == &file_owner && !flags);
    return E_OK;
}

void panic(const char *format, ...) { fprintf(stderr, "panic: %s\n", format); abort(); }
static void disk_fault(void)
{
    errcode=fault_code; rwerr=0x4567; errdrv=2;
    longjmp(errbuf,1);
}
static PD *retiring;
BOOL kproc_file_references_allowed(PD *pd) { return pd != retiring; }
LONG process_files_change_admission(PD *pd)
{ return kproc_file_references_allowed(pd) ? E_OK : EACCDN; }

void ksched_cleanup_begin(KSCHED_CLEANUP_SCOPE *scope)
{
    CHECK(!scope->active);
    scope->active = TRUE;
}

void ksched_cleanup_end(KSCHED_CLEANUP_SCOPE *scope)
{
    CHECK(scope->active);
    scope->active = FALSE;
}
enum { TEST_ALIAS_DRIVE = 'T' - 'A' };
static FILESYS model_fs, second_fs;
static struct ptos_xfs_mount model_mount, second_mount;
static UWORD second_attr = FA_SUBDIR | FA_HIDDEN;
static const char *absolute_target = "/TARGET\\A";
const struct ptos_xfs_mount *mint_fat_mount(void) { return &model_mount; }
LONG mint_fat_check(const fcookie *cookie) { CHECK(cookie->fs); return E_OK; }

#if XFS_BIO_PARTITION_SLOTS
static BOOL private_media_present;

LONG xfs_bio_check_media(WORD drive)
{
    return drive == BLKDEVNUM && private_media_present ? E_OK : E_CHNG;
}

#if CONF_WITH_GPT_SUPPORT
static const UBYTE test_partition_guid[16] = { 1 };
BOOL xfs_bio_mounted_guid_matches(WORD drive, const UBYTE guid[16])
{
    return drive == BLKDEVNUM && private_media_present && !memcmp(guid,test_partition_guid,16);
}
#endif

LONG xfs_bio_volume(WORD drive, BOOL probe, XFS_BIO_VOLUME *volume)
{
    CHECK(!probe);
    if (drive != BLKDEVNUM || !private_media_present)
        return EDRIVE;
    volume->removable = TRUE;
    return E_OK;
}
#endif

void *kalloc(ULONG size)
{
    void *memory = malloc(size);

    if (memory)
        heap_objects++;
    return memory;
}

void kfree(void *memory)
{
    if (memory) {
        CHECK(heap_objects);
        heap_objects--;
        free(memory);
    }
}
WORD kproc_pid(PD *process) { CHECK(process == run); return 7; }
UBYTE *kproc_curdir(PD *process)
{
    CHECK(process == &parent || process == &child || process == &grandchild);
    return process == &parent ? parent_dirs : process == &child ? child_dirs : grandchild_dirs;
}
UBYTE *kproc_curdrive(PD *process)
{
    CHECK(process == &parent || process == &child || process == &grandchild);
    return process == &parent ? &parent_drive : process == &child ? &child_drive : &grandchild_drive;
}
size_t strlcpy(char *out, const char *in, size_t cap)
{
    size_t n = strlen(in);
    if (cap) { size_t copied = n < cap-1 ? n : cap-1; memcpy(out,in,copied); out[copied]=0; }
    return n;
}
static void model_cookie(FILESYS *fs, WORD device, fcookie *out)
{
    CHECK(acquired + 1 < sizeof(live));
    *out = (fcookie){ fs, device, 0, ++acquired };
    live[acquired] = 1;
}

static long _cdecl test_root(int drive, fcookie *out)
{
    CHECK(run == &parent);
    root_calls++;
    if (fault_kind == 11 && root_calls == 2) disk_fault();
    model_cookie(&model_fs, drive, out);
    return E_OK;
}

static long _cdecl second_root(int drive, fcookie *out)
{
    model_cookie(&second_fs, drive, out);
    out->aux = 5; /* Also reached through C:/MOUNT. */
    return E_OK;
}
static long _cdecl lookup(fcookie *dir, const char *path, fcookie *out)
{
    CHECK(run == &parent && path && dir->index > 0 && live[dir->index]);
    last_start = dir->index;
    last_device = dir->dev;
    if (fault_kind == 1 || fault_kind == 13 || (fault_kind == 2 && !strcmp(path,"SECOND"))) disk_fault();
    if ((fault_kind == 3 || fault_kind == 4 || fault_kind == 12) && !strcmp(path, "A"))
        disk_fault();
    if (removing) CHECK(strcmp(path,"EMPTY")); /* remove via parent/name, not target cookie */
    if (lookup_error) return lookup_error;
    model_cookie(dir->fs, dir->dev, out);
    return E_OK;
}
static long _cdecl remove_directory(fcookie *dir, const char *name)
{
    CHECK(dir->fs == &model_fs && live[dir->index]);
    if (!name[0]) return EACCDN; /* drive root */
    CHECK(!strcmp(name,"EMPTY"));
    return E_OK;
}
static long _cdecl release(fcookie *cookie)
{
    CHECK(cookie->index > 0 && released < acquired && live[cookie->index]);
    live[cookie->index]=0; cookie->index=0; released++;
    if (release_reentry) {
        WORD i;
        CHECK(retiring == &child);
        for(i=0;i<NUMCURDIR;i++) CHECK(!child_dirs[i]);
        CHECK(xfs_set_process_directory("C:\\REENTER",&child) == EACCDN);
        CHECK(xfs_cwd_inherit(&child,&parent) == EACCDN);
        xfs_proc_exit(&child); /* duplicate retirement cannot consume again */
    }
    if (reject_open && cookie->aux == 1)
        unpublished_releases++;
    return E_OK;
}

static long _cdecl duplicate(fcookie *out, fcookie *source)
{
    model_cookie(source->fs, source->dev, out);
    out->aux = source->aux;
    return E_OK;
}

static long _cdecl model_stat(fcookie *fc, XATTR *attr)
{
    memset(attr, 0, sizeof(*attr));
    attr->mode = fc->aux == 1 ? XFS_IFREG : fc->aux >= 2 && fc->aux <= 4 ? XFS_IFLNK : XFS_IFDIR;
    if (fc->fs == &second_fs && fc->aux != 1)
        attr->attr = second_attr;
    return E_OK;
}

static long _cdecl second_chattr(fcookie *fc, int attr)
{
    CHECK(fc->fs == &second_fs && fc->dev == 3 && fc->aux == 5 && live[fc->index]);
    if (fault_kind == 15)
        disk_fault();
    second_attr = attr;
    return E_OK;
}

static long _cdecl model_lookup(fcookie *dir, const char *name, fcookie *out)
{
    long rc;

    if (!strcmp(name, "MOUNT")) {
        model_cookie(&second_fs, 3, out);
        out->aux = 5;
        return E_OK;
    }
    if (!strcmp(name, "FOREIGN") || !strcmp(name, "FOREIGNLINK")) {
        model_cookie(&second_fs, 3, out);
        out->aux = !strcmp(name, "FOREIGN") ? 1 : 3;
        return E_OK;
    }
    if (dir->aux == 5 && !strcmp(name, ".."))
        return test_root(2, out);
    if (!strcmp(name, "REBIND"))
        CHECK(xfs_rebind_drive(TEST_ALIAS_DRIVE, &second_mount, 3) == E_OK);

    rc = lookup(dir, name, out);
    if (rc < 0)
        return rc;
    if (!strcmp(name, "A"))
        out->aux = 1;
    else if (!strcmp(name, "LINK"))
        out->aux = 2;
    else if (!strcmp(name, "ABS"))
        out->aux = 3;
    else if (!strcmp(name, "LOOP"))
        out->aux = 4;
    return rc;
}

static long _cdecl model_readlink(fcookie *link, char *out, int size)
{
    const char *target = link->aux == 2 ? "../TARGET" :
                         link->aux == 3 ? absolute_target : "LOOP";

    return strlcpy(out, target, size) >= (size_t)size ? ERANGE : E_OK;
}

static long _cdecl fault_directory(fcookie *dir, const char *name)
{ CHECK(dir->fs == &model_fs && name); disk_fault(); return EINTRN; }
static long _cdecl fault_mkdir(fcookie *dir, const char *name, unsigned mode)
{ (void)mode; return fault_directory(dir, name); }
static long _cdecl fault_chattr(fcookie *dir, const char *name, BOOL set, UWORD *attr)
{ (void)set; (void)attr; return fault_directory(dir,name); }
static long _cdecl fault_rename(fcookie *dir, char *name, fcookie *other, const char *newname)
{ CHECK(other->fs == &model_fs && newname); return fault_directory(dir,name); }

static long _cdecl model_opendir(DIR *dir, int flags)
{
    (void)flags;
    if (fault_kind == 10) return fault_directory(&dir->fc, "open");
    return E_OK;
}
static long _cdecl model_closedir(DIR *dir)
{ (void)dir; return E_OK; }
static long _cdecl fault_readdir(DIR *dir, char *name, int cap, fcookie *entry)
{
    if (fault_kind)
        return fault_directory(&dir->fc, name);
    strlcpy(name, "A.TXT", cap);
    return test_root(dir->fc.dev, entry);
}

static long _cdecl unpublished_open(FILEPTR *file)
{
    CHECK(live[file->fc.index] && (file->flags & MODE_FAC) == RW_MODE);
    return E_OK;
}
static long _cdecl unpublished_close(FILEPTR *file, int pid)
{
    CHECK(live[file->fc.index] && !file->links && pid == 7);
    if (reject_open) {
        unpublished_closes++;
        return EWRITF;
    }
    return E_OK;
}
static long _cdecl model_read(FILEPTR *file, char *buf, long len)
{
    CHECK(live[file->fc.index] && len == 1);
    *buf = file->fc.dev;
    return 1;
}
static BOOL secondary_dirty, fail_secondary_sync;

static long _cdecl model_write(FILEPTR *file, const char *buf, long len)
{
    CHECK(file->fc.fs == &second_fs && live[file->fc.index] && buf && len == 1);
    secondary_dirty = TRUE;
    return len;
}
static DEVDRV unpublished_device = {
    .open = unpublished_open,
    .close = unpublished_close,
    .read = model_read,
    .write = model_write
};
static DEVDRV * _cdecl model_getdev(fcookie *fc, long *special)
{
    (void)fc; (void)special;
    return &unpublished_device;
}

static const struct ptos_xfs_extensions model_extensions = {
    .version = PTOS_XFS_EXT_VERSION,
    .size = sizeof(model_extensions),
    .attrib_by_name = fault_chattr
};

static struct ptos_xfs_extensions second_extensions = {
    .version = PTOS_XFS_EXT_VERSION,
    .size = sizeof(second_extensions)
};

static void check_mounted_open(const char *path, BOOL create, WORD device)
{
    UBYTE value;
    LONG fd = create ? xfs_do_create(path, 0, INT16_MAX) : xfs_do_open(path, RW_MODE);

    CHECK(fd == NUMSTD && file_owner.f_xfs);
    CHECK(xfs_read(file_owner.f_xfs, 1, &value) == 1 && value == device);
    CHECK(file_owner.f_xfs->extensions == (device == 3 ? &second_extensions : &model_extensions));
    CHECK(xfs_close_file(file_owner.f_xfs) == E_OK);
    memset(&file_owner, 0, sizeof(file_owner));
}

static void test_link_path_capacity(void)
{
    const char *previous_target = absolute_target;
    GEMDOS_STAT64 stat;
    char target[VFS_PATH_MAX];
    char path[LEN_ZPATH];

    memset(target, '/', sizeof(target));
    target[VFS_PATH_MAX - 2] = 'B';
    target[VFS_PATH_MAX - 1] = 0;
    absolute_target = target;
    CHECK(xfs_do_stat64("C:/ABS", TRUE, &stat) == E_OK &&
          (stat.mode & XFS_IFMT) == XFS_IFLNK);
    CHECK(xfs_do_stat64("C:/ABS", FALSE, &stat) == E_OK &&
          (stat.mode & XFS_IFMT) == XFS_IFDIR);
    CHECK(xfs_do_chdir("C:/ABS") == E_OK);
    CHECK(xfs_do_chdir("C:/ABS/X") == ERANGE);
    CHECK(xfs_do_getdir(path, 3) == E_OK && !strcmp(path, "\\B"));

    target[VFS_PATH_MAX - 4] = 'B';
    target[VFS_PATH_MAX - 3] = 0;
    CHECK(xfs_do_chdir("C:/ABS/X") == E_OK);
    CHECK(xfs_do_getdir(path, 3) == E_OK && !strcmp(path, "\\B\\X"));

    absolute_target = previous_target;
    xfs_proc_exit(&parent);
    CHECK(acquired == released && !heap_objects);
}

static unsigned primary_syncs, secondary_syncs;
static BOOL fail_primary_sync;

static long _cdecl primary_sync(void)
{
    primary_syncs++;
    if (fail_primary_sync)
        disk_fault();
    return E_OK;
}

static long _cdecl secondary_sync(void)
{
    secondary_syncs++;
    if (fail_secondary_sync)
        return EWRITF;
    secondary_dirty = FALSE;
    return E_OK;
}

static void test_drive_removability(void)
{
    unsigned before;

    blkdev[2].flags = blkdev[3].flags = DEVICE_VALID;
    drvrem = 1UL << 3;
    before = root_calls;
    CHECK(xfs_drive_removable(2) == 0);
    CHECK(xfs_drive_removable(3) == 1);
    CHECK(xfs_drive_removable(4) == EDRIVE);
    CHECK(xfs_drive_removable(ROOTFS_DRIVE) == EDRIVE);
    CHECK(root_calls == before);

    CHECK(xfs_bind_system_root(2,FALSE,NULL) == E_OK && xfs_alias_drive(22, 3) == E_OK);
    CHECK(xfs_rebind_drive(23, &second_mount, 3) == E_OK);
    before = root_calls;
    CHECK(xfs_drive_removable(ROOTFS_DRIVE) == 0);
    CHECK(xfs_drive_removable(22) == 1);
    CHECK(xfs_drive_removable(23) == EINVFN);
    CHECK(root_calls == before);
    CHECK(xfs_unbind_drive(ROOTFS_DRIVE) == E_OK && xfs_unbind_drive(22) == E_OK &&
          xfs_unbind_drive(23) == E_OK);
#if XFS_BIO_PARTITION_SLOTS
    private_media_present = TRUE;
#if CONF_WITH_GPT_SUPPORT
    {
        static const UBYTE wrong_guid[16] = { 2 };

        CHECK(xfs_bind_system_root(BLKDEVNUM,TRUE,wrong_guid) == E_CHNG);
        CHECK(!xfs_system_root_present());
        CHECK(xfs_bind_system_root(BLKDEVNUM,TRUE,test_partition_guid) == E_OK);
        CHECK(xfs_bind_system_root(BLKDEVNUM,TRUE,wrong_guid) == E_CHNG);
    }
#else
    CHECK(xfs_bind_system_root(BLKDEVNUM,TRUE,NULL) == E_OK);
#endif
    CHECK(xfs_drive_removable(ROOTFS_DRIVE) == 1);
    private_media_present = FALSE;
    xfs_invalidate_fat_drive(BLKDEVNUM);
    CHECK(xfs_drive_removable(ROOTFS_DRIVE) == EDRIVE);
    CHECK(xfs_unbind_drive(ROOTFS_DRIVE) == E_OK);
#endif
    CHECK(acquired == released && !heap_objects);
    blkdev[2].flags = blkdev[3].flags = 0;
    drvrem = 0;
}

static void test_alias_paths(void)
{
    static const char *const roots[] = { "C:/BASE", "C:\\BASE", "/BASE", "\\BASE" };
    long previous;
    long fd;
    char name[LEN_ZPATH], too_long[VFS_PATH_MAX + 1];
    UBYTE value;
    unsigned i;

    CHECK(parent_drive == 2);
    parent.p_curdrv = TEST_ALIAS_DRIVE; /* Writing the basepage never changes path resolution. */
    CHECK(xfs_alias_drive(TEST_ALIAS_DRIVE, 2) == E_OK && (drvbits & (1UL << TEST_ALIAS_DRIVE)));
    CHECK(xfs_rebind_drive(3, &second_mount, 3) == E_OK);
    fault_code = EWRITF;
    fail_primary_sync = TRUE;
    CHECK(xfs_sync_providers() == EWRITF && primary_syncs == 1 && secondary_syncs == 1);
    fail_primary_sync = FALSE;
    CHECK(xfs_sync_providers() == E_OK && primary_syncs == 2 && secondary_syncs == 2);
    for (i = 0; i < ARRAY_SIZE(roots); i++) {
        CHECK(xfs_do_chdir(roots[i]) == E_OK);
        CHECK(xfs_do_getdir(name, 0) == E_OK && !strcmp(name, "\\BASE"));
    }
    CHECK(xfs_do_chdir("C:SUB/./\\DEEP") == E_OK &&
          xfs_do_getdir(name, 3) == E_OK && !strcmp(name, "\\BASE\\SUB\\DEEP"));
    CHECK(xfs_do_chdir("t:/OTHER\\MORE/..") == E_OK && parent_drive == 2 &&
          xfs_do_getdir(name, TEST_ALIAS_DRIVE + 1) == E_OK && !strcmp(name, "\\OTHER"));
    previous = ptos_xfs_dir_cookie(&xfs_dirtbl[parent_dirs[TEST_ALIAS_DRIVE]].cwd)->index;
    CHECK(xfs_do_chdir("T:NEXT") == E_OK && last_device == 2 &&
          last_start == previous);
    CHECK(xfs_do_chdir("../NEW") == E_OK &&
          xfs_do_getdir(name, 0) == E_OK && !strcmp(name, "\\BASE\\SUB\\NEW"));
    CHECK(xfs_do_chdir("C:/ABOVE/../../..") == E_OK &&
          xfs_do_getdir(name, 0) == E_OK && !*name);

    CHECK(xfs_do_chdir("C:/MOUNT\\SUB") == E_OK && last_device == 3);
    CHECK(xfs_do_getdir(name, 3) == E_OK && !strcmp(name, "\\MOUNT\\SUB"));
    CHECK(xfs_do_chdir("C:/MOUNT/..") == E_OK &&
          xfs_do_getdir(name, 3) == E_OK && !*name);
    {
        unsigned before = acquired;
        char label[12] = "TEST";
        lookup_error = EFILNF;
        CHECK(directory_volume_label("C:/MISSING",label,12,TRUE,TRUE,7) == EACCDN);
        CHECK(acquired == before);
        CHECK(directory_volume_label("C:/MISSING",label,12,TRUE,TRUE,0) == EFILNF);
        CHECK(directory_volume_label("C:/MISSING",label,12,TRUE,FALSE,7) == EFILNF);
        CHECK(directory_volume_label("C:/MISSING",label,12,FALSE,TRUE,7) == EFILNF);
        lookup_error = 0;
    }
    CHECK(xfs_do_pathconf("C:/A",DP_CASE)==DP_CASEINSENS);
    second_fs.fsflags |= FS_CASESENSITIVE;
    CHECK(xfs_do_pathconf("C:/FOREIGNLINK",DP_CASE)==DP_CASESENS);
    CHECK(xfs_do_pathconf("C:/FOREIGN",77)==EINVFN);
    second_fs.fsflags &= ~FS_CASESENSITIVE;
    model_fs.readlink = NULL;
    check_mounted_open("C:/FOREIGN", FALSE, 3);
    check_mounted_open("C:/FOREIGN", TRUE, 3);
    check_mounted_open("C:/FOREIGNLINK", FALSE, 2);
    check_mounted_open("C:/FOREIGNLINK", TRUE, 2);
    CHECK(xfs_do_chmod("D:/..", 0, 0) == (FA_SUBDIR | FA_HIDDEN));
    CHECK(xfs_do_chmod("D:/.", 0, 0) == xfs_do_chmod("D:/", 0, 0));
    CHECK(xfs_do_chmod("C:/MOUNT/..", 0, 0) == 0);
    absolute_target = "..";
    CHECK(xfs_do_chmod("D:/ABS", 1, FA_SUBDIR) == FA_SUBDIR);
    CHECK(xfs_do_chmod("D:/..", 0, 0) == FA_SUBDIR);
    CHECK(xfs_do_open("D:/..", RW_MODE) == EFILNF);
    CHECK(xfs_do_chmod("C:/MOUNT", 1, FA_SUBDIR | FA_HIDDEN) == (FA_SUBDIR | FA_HIDDEN));
    absolute_target = "/TARGET\\A";
    CHECK(xfs_do_chmod("C:/MOUNT", 0, 0) == (FA_SUBDIR | FA_HIDDEN));
    CHECK(xfs_do_chmod("C:/MOUNT", 1, FA_SUBDIR) == FA_SUBDIR);
    CHECK(xfs_do_chmod("C:/MOUNT", 0, 0) == FA_SUBDIR);
    second_extensions.flags = PTOS_XFS_NO_DOS_ATTRIB;
    CHECK(xfs_do_chmod("C:/MOUNT", 0, 0) == EINVFN);
    CHECK(xfs_do_chmod("C:/MOUNT", 1, 0) == EACCDN && second_attr == FA_SUBDIR);
    second_extensions.flags = 0;
    model_fs.readlink = model_readlink;
    CHECK(xfs_do_chdir("C:/BASE/LINK\\CHILD") == E_OK &&
          xfs_do_getdir(name, 3) == E_OK && !strcmp(name, "\\TARGET\\CHILD"));
    CHECK(xfs_do_chdir("C:/A/NO") == EPTHNF);
    CHECK(xfs_do_chdir("C:/LOOP") == ELOOP);
    memset(too_long, 'X', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = 0;
    CHECK(xfs_do_open(too_long, RO_MODE) == ERANGE);
    too_long[VFS_NAME_MAX] = 0;
    CHECK(xfs_do_chdir(too_long) == ERANGE);
    CHECK(xfs_do_getdir(name, 3) == E_OK && !strcmp(name, "\\TARGET\\CHILD"));

    {
        char canonical[200];
        char long_component[145];
        memset(long_component, 'n', sizeof(long_component)-1);
        long_component[sizeof(long_component)-1] = 0;
        CHECK(xfs_do_chdir(long_component) == E_OK);
        CHECK(xfs_getcwd(canonical, 3, sizeof(canonical), FALSE) == E_OK &&
              !strcmp(canonical + strlen(canonical) - strlen(long_component), long_component));
        strcpy(name, "sentinel");
        CHECK(xfs_do_getdir(name, 3) == EACCDN && !strcmp(name, "sentinel"));
        CHECK(xfs_getcwd(name, 3, 5, FALSE) == ERANGE && !strcmp(name, "sentinel"));
        CHECK(xfs_do_chdir("..") == E_OK && xfs_do_getdir(name, 3) == E_OK &&
              !strcmp(name, "\\TARGET\\CHILD"));
    }
    CHECK(xfs_cwd_inherit(&child, &parent) == E_OK && child_drive == parent_drive);
    CHECK(parent_dirs[TEST_ALIAS_DRIVE] && parent_dirs[TEST_ALIAS_DRIVE] == child_dirs[TEST_ALIAS_DRIVE]);
    CHECK(xfs_set_process_directory("T:/CHILD", &child) == E_OK &&
          parent_dirs[TEST_ALIAS_DRIVE] != child_dirs[TEST_ALIAS_DRIVE] && child_drive == TEST_ALIAS_DRIVE && parent_drive == 2);
    fd = xfs_do_open("T:/ABS", RW_MODE);
    CHECK(fd == NUMSTD && file_owner.f_xfs);
    CHECK(xfs_do_chdir("T:REBIND") == E_CHNG);
    CHECK(xfs_do_getdir(name, TEST_ALIAS_DRIVE + 1) == E_OK && !*name &&
          xfs_do_getdir(name, 3) == E_OK && !strcmp(name, "\\TARGET\\CHILD"));
    CHECK(xfs_read(file_owner.f_xfs, 1, &value) == 1 && value == 2);
    CHECK(xfs_unbind_drive(TEST_ALIAS_DRIVE) == E_OK && !(drvbits & (1UL << TEST_ALIAS_DRIVE)));
    CHECK(xfs_close_file(file_owner.f_xfs) == E_OK);
    memset(&file_owner, 0, sizeof(file_owner));
    CHECK(xfs_alias_drive(TEST_ALIAS_DRIVE, 2) == E_OK && xfs_do_chdir("T:/MEDIA") == E_OK);
    xfs_invalidate_fat_drive(2);
    CHECK(xfs_do_getdir(name, 3) == E_OK && !*name &&
          xfs_do_getdir(name, TEST_ALIAS_DRIVE + 1) == E_OK && !*name);
    CHECK(xfs_unbind_drive(TEST_ALIAS_DRIVE) == E_OK);
    fd = xfs_do_open("D:/A", RW_MODE);
    CHECK(fd == NUMSTD && file_owner.f_xfs);
    CHECK(xfs_unbind_drive(3) == E_OK);
    CHECK(xfs_write(file_owner.f_xfs, 1, &value) == 1 && secondary_dirty);
    fail_secondary_sync = TRUE;
    CHECK(xfs_sync_providers() == EWRITF && secondary_dirty && secondary_syncs == 3);
    CHECK(xfs_close_file(file_owner.f_xfs) == E_OK);
    memset(&file_owner, 0, sizeof(file_owner));
    fail_secondary_sync = FALSE;
    CHECK(xfs_sync_providers() == E_OK && !secondary_dirty && secondary_syncs == 4);
    xfs_proc_exit(&child);
    xfs_proc_exit(&parent);
    CHECK(acquired == released && !heap_objects);
}

static void test_system_root_binding(void)
{
    CHECK(xfs_alias_drive(ROOTFS_DRIVE,2) == EACCDN);
    CHECK(xfs_alias_drive(3,2) == E_OK);
    lookup_error = EFILNF;
    CHECK(xfs_open_boot_config(3,FALSE) == EFILNF && last_device == 2);
    CHECK(xfs_open_boot_config(3,TRUE) == EFILNF && last_device == 3);
    lookup_error = 0;
    CHECK(xfs_bind_system_root(3,TRUE,NULL) == E_OK);
    CHECK(xfs_rebind_drive(ROOTFS_DRIVE,&second_mount,3) == EACCDN);
    CHECK(xfs_do_chdir("U:/SUB") == E_OK && last_device == 3);
    xfs_invalidate_fat_drive(3);
    CHECK(xfs_do_chdir("U:/REPLACEMENT") == EDRIVE);
    CHECK(xfs_bind_root_alias(3,FALSE) == E_OK);
    CHECK(xfs_do_chdir("U:/SUB") == E_OK && last_device == 2);
    CHECK(xfs_unbind_drive(ROOTFS_DRIVE) == E_OK);
    CHECK(xfs_unbind_drive(3) == E_OK);
    CHECK(acquired == released && !heap_objects);
}

#if CONF_WITH_VOLUMEFS
static long _cdecl volume_test_label(fcookie *cookie, char *out, int size)
{
    const char *label = cookie->dev == 4 ? "Shared Disk~D" : "Shared Disk";

    if (cookie->dev == 6) label = "Cache";
#if XFS_BIO_PARTITION_SLOTS
    if (cookie->dev == BLKDEVNUM + 2) return EFILNF;
#endif
    return strlcpy(out,label,size) < (size_t)size ? E_OK : ERANGE;
}

static void test_volume_paths(void)
{
    static VOLUMEFS_REGISTRATION shared, cache;
    VOLUMEFS_REGISTRATION duplicate = {0};
    XFS_DIRREF dir = {0}, clone = {0};
    fcookie entry;
    XATTR attr;
    XFS_FILE *file;
    char name[80], other[80];
    UBYTE value;
    WORD drive = VOLUMEFS_DRIVE + 1;

    model_fs.readlabel = second_fs.readlabel = volume_test_label;
    CHECK(volumefs_register_mount(&shared,&second_mount,5) == E_OK);
    CHECK(volumefs_register_mount(&cache,&second_mount,6) == E_OK);
    CHECK(volumefs_register_mount(&duplicate,&second_mount,7) == EEXIST);
    CHECK(xfs_rebind_drive(VOLUMEFS_DRIVE,&second_mount,3) == EACCDN &&
          !(drvbits & (1UL << VOLUMEFS_DRIVE)));
    volumefs_init();
    CHECK((drvbits & (1UL << VOLUMEFS_DRIVE)) &&
          xfs_rebind_drive(3,&second_mount,3) == E_OK);
    CHECK(xfs_alias_drive(VOLUMEFS_DRIVE,3) == EACCDN);
    CHECK(open_iterator("V:/",0,&dir) == E_OK);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) > 0 && !strcmp(name + 4,"Shared Disk~C"));
    CHECK(xfs_entry_attributes(&entry,&attr) == E_OK && (attr.mode & XFS_IFMT) == XFS_IFDIR);
    xfs_drop_entry(&entry);
    CHECK(xfs_clone_directory(&dir,&clone) == E_OK);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) > 0 && !strcmp(name + 4,"Shared Disk~D"));
    xfs_drop_entry(&entry);
    CHECK(xfs_next_entry(&clone,other,sizeof(other),&entry) > 0 && !strcmp(other + 4,name + 4));
    xfs_drop_entry(&entry);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) > 0 && !strcmp(name + 4,"Shared Disk_D"));
    xfs_drop_entry(&entry);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) > 0 && !strcmp(name + 4,"Shared Disk"));
    xfs_drop_entry(&entry);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) > 0 && !strcmp(name + 4,"Cache"));
    xfs_drop_entry(&entry);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) == ENMFIL);
    CHECK(xfs_close_directory(&clone) == E_OK && xfs_close_directory(&dir) == E_OK);

    CHECK(open_iterator("V:/",TOS_SEARCH,&dir) == E_OK);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) > 0 && !strcmp(name,"C"));
    xfs_drop_entry(&entry);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) > 0 && !strcmp(name,"D"));
    xfs_drop_entry(&entry);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) > 0 && !strcmp(name,"E"));
    xfs_drop_entry(&entry);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) > 0 && !strcmp(name,"Cache"));
    xfs_drop_entry(&entry);
    CHECK(xfs_next_entry(&dir,name,sizeof(name),&entry) == ENMFIL);
    CHECK(xfs_close_directory(&dir) == E_OK);

    CHECK(xfs_do_chdir("V:/shared disk~d/SUB") == E_OK && last_device == 3);
    CHECK(xfs_getcwd(name,drive,sizeof(name),FALSE) == E_OK && !strcmp(name,"\\Shared Disk~D\\SUB"));
    CHECK(xfs_do_getdir(name,drive) == E_OK && !strcmp(name,"\\D\\SUB"));
    CHECK(xfs_do_chdir("V:/shared disk/SUB") == E_OK && last_device == 5);
    CHECK(xfs_getcwd(name,drive,sizeof(name),FALSE) == E_OK && !strcmp(name,"\\Shared Disk\\SUB"));
    CHECK(xfs_do_getdir(name,drive) == EACCDN);
    CHECK(xfs_do_chdir("V:/cache/SUB") == E_OK && last_device == 6);
    CHECK(xfs_do_getdir(name,drive) == E_OK && !strcmp(name,"\\Cache\\SUB"));
    CHECK(xfs_do_chdir("V:../..") == E_OK && xfs_do_getdir(name,drive) == E_OK && !*name);
    CHECK(xfs_open_description("V:/Shared Disk~C/ABS",RW_MODE,0,FALSE,&file) == E_OK);
    CHECK(xfs_read(file,1,&value) == 1 && value == 2 && xfs_close_file(file) == E_OK);
    CHECK(xfs_do_chdir("V:/D/SUB") == E_OK && xfs_unbind_drive(3) == E_OK);
    CHECK(xfs_do_getdir(name,drive) == E_OK && !*name);
#if XFS_BIO_PARTITION_SLOTS
    {
        extern ULONG xfs_host_partition_generations[3];
        UWORD volume;
        ULONG generation;
        LONG map = drvbits;

        xfs_host_partition_generations[0] = 1;
        xfs_host_partition_generations[1] = 1;
        xfs_host_partition_generations[2] = 1;
        CHECK(volumefs_find("Shared Disk~001",name,&volume,&generation) == E_OK &&
              volume == BLKDEVNUM + 1 && generation == 1 && !strcmp(name,"Shared Disk~001"));
        CHECK(xfs_do_chdir("V:/PART001/SUB") == E_OK && last_device == BLKDEVNUM);
        CHECK(xfs_do_getdir(name,drive) == E_OK && !strcmp(name,"\\PART001\\SUB"));
        CHECK(xfs_do_chdir("V:/shared disk~002/SUB") == E_OK && last_device == BLKDEVNUM + 1);
        CHECK(xfs_do_chdir("V:/PART003/SUB") == E_OK && last_device == BLKDEVNUM + 2);
        CHECK(xfs_open_description("V:/PART001/ABS",RW_MODE,0,FALSE,&file) == E_OK);
        CHECK(xfs_read(file,1,&value) == 1 && value == BLKDEVNUM && xfs_close_file(file) == E_OK);
        CHECK(drvbits == map);
        xfs_host_partition_generations[0]++;
        CHECK(!volumefs_mount_live(volume,generation) &&
              volumefs_open_mount(volume,generation,&dir) == E_CHNG);
        memset(xfs_host_partition_generations,0,sizeof(xfs_host_partition_generations));
        CHECK(volumefs_find("PART001",NULL,&volume,&generation) == EFILNF);
    }
#endif
    xfs_proc_exit(&parent);
    CHECK(xfs_unbind_drive(VOLUMEFS_DRIVE) == E_OK);
    model_fs.readlabel = second_fs.readlabel = NULL;
    CHECK(acquired == released && !heap_objects);
}
#endif

static FS_HANDLE directory_handle;

static LONG unexpected_entry(void *data, const UBYTE *record, LONG bytes)
{
    (void)data; (void)record; (void)bytes;
    CHECK(FALSE);
    return EINTRN;
}

static void check_disk_cleanup(unsigned kind, LONG code)
{
    const unsigned baseline=acquired-released;
    const unsigned heap_baseline = heap_objects;
    UBYTE directories[NUMCURDIR];
    FS_ERROR_SCOPE enclosing;
    const LONG handle = kind == 14 ? xfs_do_open("C:\\", FO_DIRECTORY) : 0;
    if (kind == 14) {
        CHECK(handle == NUMSTD);
        directory_handle.slot = &file_owner;
    }
    fs_error_scope_save(enclosing);
    memcpy(directories,parent_dirs,sizeof(directories));
    fault_kind=kind; fault_code=code; root_calls=0;
    if (!setjmp(errbuf)) {
        switch(kind) {
        case 1: (void)xfs_do_chdir("C:\\FAULT"); break;
        case 2: case 11: (void)xfs_do_rename("C:\\FIRST\\A","C:\\SECOND\\B"); break;
        case 3: (void)xfs_do_open("C:\\A",0); break;
        case 4: (void)xfs_do_create("C:\\A", 0, INT16_MAX); break;
        case 5: (void)xfs_do_mkdir("C:\\A"); break;
        case 6: (void)xfs_do_rmdir("C:\\A\\"); break;
        case 7: (void)xfs_do_unlink("C:\\A"); break;
        case 8: (void)xfs_do_chmod("C:\\A",1,0); break;
        case 9: (void)xfs_do_rename("C:\\FIRST\\A","C:\\SECOND\\B"); break;
        case 10: (void)xfs_do_open("C:\\", FO_DIRECTORY); break;
        case 14:
            CHECK(xfs_read_kernel_entry(handle, 64, unexpected_entry, NULL) == code);
            break;
        case 12: (void)xfs_do_open("A",0); break; /* retained PROCESS CWD */
        case 13: (void)xfs_do_chdir("FAULT"); break;
        case 15: (void)xfs_do_chmod("C:/MOUNT", 1, 0); break;
        default: CHECK(FALSE);
        }
        CHECK(kind == 14); /* Dreadents returns the disk error after unpinning. */
    }
    if (kind != 14) CHECK(errcode == code && rwerr == 0x4567 && errdrv == 2);
    fault_kind=0;
    if (kind == 14) {
        CHECK(xfs_close_file(directory_handle.slot->f_xfs) == E_OK);
        memset(directory_handle.slot, 0, sizeof(*directory_handle.slot));
        directory_handle.slot = NULL;
    }
    CHECK(acquired-released == baseline &&
          !memcmp(directories,parent_dirs,sizeof(directories)));
    CHECK(heap_objects == heap_baseline);
    fault_kind=0;
    fs_error_scope_restore(enclosing);
}
/* Drive the production batch loop with controllable provider and copy errors. */
static UBYTE output[256];
static ULONG bad_copy;
static LONG entry_error, attr_error;

static unsigned pins, media_changes;
static BOOL reenter_reader, change_media;

LONG fs_handle_lookup(int fd, FS_HANDLE *out)
{
    if (fd != NUMSTD || !directory_handle.slot) return EIHNDL;
    *out = directory_handle;
    return E_OK;
}
LONG fs_reference_pin(const FS_HANDLE *handle, FS_FILE_REFERENCE *out)
{
    CHECK(handle->slot == directory_handle.slot && !pins && !out->owned);
    out->owned = TRUE;
    pins++;
    return E_OK;
}
LONG fs_reference_unpin(FS_FILE_REFERENCE *pin)
{
    CHECK(pin->owned && pins == 1 && !directory_handle.slot->f_io_busy);
    pin->owned = FALSE;
    pins--;
    return E_OK;
}
LONG fs_media_changed(WORD drive)
{
    CHECK(drive == 2 && !pins && !directory_handle.slot->f_io_busy);
    media_changes++;
    return E_OK;
}
LONG kproc_copy_to_user_checked(VADDR address, const void *src, ULONG size)
{
    CHECK(address < sizeof(output) && size <= sizeof(output) - address);
    if (address == bad_copy) return EIMBA;
    memcpy(output + address, src, size);
    return E_OK;
}
static long _cdecl batch_entries(DIR *dir, char *buf, int cap, fcookie *owned)
{
    ULONG index = dir->index;
    CHECK(cap >= 12);
    if (reenter_reader) {
        reenter_reader = FALSE;
        CHECK(xfs_dreadents(NUMSTD, 8, 160, 0) == EACCDN);
        CHECK(xfs_handle_seek(&directory_handle, 0, 0) == EACCDN);
    }
    if (index == 1 && change_media) {
        change_media = FALSE;
        fault_code = E_CHNG;
        disk_fault();
    }
    if (index == 1 && entry_error) {
        LONG rc = entry_error;
        entry_error = 0;
        return rc;
    }
    if (index >= 2) return ENMFIL;
    memcpy(buf, &index, sizeof(index));
    strcpy(buf + sizeof(index), index ? "two" : "one");
    model_cookie(dir->fc.fs, dir->fc.dev, owned);
    ++dir->index;
    return E_OK;
}
static long _cdecl batch_rewind(DIR *dir)
{
    dir->index = 0;
    return E_OK;
}
static long _cdecl batch_attr(fcookie *fc, XATTR *attr)
{
    if (attr_error) return attr_error;
    return model_stat(fc, attr);
}
static void check_batch_failures(void)
{
    DENT_STREAM stream = {0};
    XFS_FILE description = {0};
    struct ptos_dirent h;
    struct ptos_dirstat st;
    unsigned baseline = acquired - released;
    second_fs.opendir = model_opendir;
    second_fs.closedir = model_closedir;
    second_fs.readdir = batch_entries;
    second_fs.rewinddir = batch_rewind;
    second_fs.getxattr = batch_attr;
    CHECK(xfs_root(&second_mount, 3, &stream.dir) == E_OK);
    CHECK(xfs_opendir(&stream.dir, 0) == E_OK);
    description.fp.dev = (DEVDRV *)&dirfd_device;
    description.fp.devinfo = (long)&stream;
    directory_handle.slot = &file_owner;
    file_owner.f_xfs = &description;
    reenter_reader = TRUE;
    entry_error = EREADF;
    CHECK(xfs_dreadents(NUMSTD, 8, 160, 0) == 32);
    CHECK(xfs_dreadents(NUMSTD, 8, 160, 0) == EREADF);
    bad_copy = 8;
    CHECK(xfs_dreadents(NUMSTD, 8, 160, 0) == EIMBA);
    bad_copy = 0;
    attr_error = EFILNF;
    CHECK(xfs_dreadents(NUMSTD, 8, 8, DENT_STAT) == ERANGE);
    CHECK(xfs_dreadents(NUMSTD, 8, 160, DENT_STAT) == (LONG)(32 + sizeof(st)));
    memcpy(&h, output + 8, sizeof(h));
    CHECK(!(h.flags & (DENT_STAT | DENT_INO)) && h.type == DENT_T_UNKNOWN &&
          !strcmp((char *)output + 8 + sizeof(h), "two"));
    memcpy(&st, output + 8 + h.stat_offset, sizeof(st));
    CHECK(st.status == EFILNF && !st.size && !st.index);
    CHECK(xfs_dreadents(NUMSTD, 8, 160, 0) == 0);
    attr_error = 0;
    CHECK(!reenter_reader && !pins);
    CHECK(xfs_handle_seek(&directory_handle, 0, 0) == E_OK);
    change_media = TRUE;
    CHECK(xfs_dreadents(NUMSTD, 8, 160, 0) == 32 && media_changes == 1);
    CHECK(xfs_dreadents(NUMSTD, 8, 160, 0) == E_CHNG);
    file_owner.f_xfs = NULL;
    directory_handle.slot = NULL;
    xfs_buffer_free(stream.pending);
    CHECK(xfs_close_directory(&stream.dir) == E_OK && acquired - released == baseline);
    second_fs.getxattr = model_stat;
}

static void check_directory_allocation_units(void)
{
    XATTR attr = {0};
    STAT wide = {0};
    struct ptos_dirent h;
    struct ptos_dirstat st;
    LONG bytes;

    attr.blksize = 4096;
    attr.nblocks = 1;
    bytes = dent_record(output, "one", "", 0, FALSE, FALSE, &attr, TRUE, E_OK, NULL);
    CHECK(bytes > 0);
    memcpy(&h, output, sizeof(h));
    memcpy(&st, output + h.stat_offset, sizeof(st));
    CHECK(st.blocks == 8 && st.blksize == 4096);

    wide.blksize = 4096;
    wide.blocks = 8;
    CHECK(dent_record(output, "one", "", 0, FALSE, FALSE, &attr, TRUE, E_OK, &wide) == bytes);
    memcpy(&st, output + h.stat_offset, sizeof(st));
    CHECK(st.blocks == 8 && st.blksize == 4096);
}

static void check_dos_timestamps(void)
{
    /* UTC at the start of March, in a zone one hour west of Greenwich. */
    UWORD date, time;
    xfs_dos_time(951868802, 3600, &date, &time);
    CHECK(date == 0x285d && time == 0xb801); /* Feb 29, 23:00:02 */
    xfs_dos_time(951872400, 3600, &date, &time);
    CHECK(date == 0x2861 && time == 0);      /* Mar 1, 00:00:00 */
    xfs_dos_time(951868798, 3600, &date, &time);
    CHECK(date == 0x285d && time == 0xb77d); /* Feb 29, 22:59:58 */
    xfs_dos_time(4354819198LL, 0, &date, &time);
    CHECK(date == 0xff9f && time == 0xbf7d); /* Dec 31, 2107 */
}

int main(void)
{
    WORD old, i;
    XFS_DIRREF cookie;
    char path[LEN_ZPATH];
    unsigned baseline;
    model_fs.root = test_root;
    model_fs.lookup = model_lookup;
    model_fs.dupcookie = duplicate;
    model_fs.release = release;
    model_fs.getxattr = model_stat;
    model_fs.getdev = model_getdev;
    model_fs.rmdir = remove_directory;
    model_fs.readlink = model_readlink;
    model_fs.fsflags |= FS_DO_SYNC;
    check_dos_timestamps();
    check_directory_allocation_units();
    CHECK(ptos_xfs_prepare_mount(&model_mount, &model_fs, &model_extensions) == EINVFN);
    model_fs.sync = primary_sync;
    CHECK(ptos_xfs_prepare_mount(&model_mount, &model_fs, &model_extensions) == E_OK);
    second_fs = model_fs;
    second_fs.sync = secondary_sync;
    second_fs.root = second_root;
    second_fs.chattr = second_chattr;
    CHECK(ptos_xfs_prepare_mount(&second_mount, &second_fs, &second_extensions) == E_OK);
    check_batch_failures();
    drvbits = (1L << 2) | (1L << 3) | (1L << 4);
    CHECK(xfs_do_open("A:/MISSING.TOS", RO_MODE) == EDRIVE);
    parent_drive = child_drive = 2;
    test_drive_removability();
    test_link_path_capacity();
    test_alias_paths();
    test_system_root_binding();
#if CONF_WITH_VOLUMEFS
    test_volume_paths();
#endif
    model_fs.readlink = NULL; /* The remaining faults model native FAT. */
    removing=TRUE;
    CHECK(xfs_do_rmdir("C:\\EMPTY\\") == E_OK && acquired == released);
    CHECK(xfs_do_rmdir("C:\\EMPTY\\\\") == E_OK && acquired == released);
    CHECK(xfs_do_rmdir("C:\\") == EACCDN && acquired == released);
    removing=FALSE;
    CHECK(xfs_do_chdir("C:\\PARENT") == E_OK);
    old=parent_dirs[2]; CHECK(xfs_do_getdir(path,3) == E_OK && !strcmp(path,"\\PARENT"));
    CHECK(xfs_cwd_inherit(&child,&parent) == E_OK);
    xfs_dirtbl[old].use=0x7fff;
    CHECK(xfs_cwd_inherit(&grandchild,&parent) == ENSMEM && !grandchild_dirs[2]);
    xfs_dirtbl[old].use=2;
    parent_dirs[4]=old; /* valid earlier drive must not partially increment */
    CHECK(xfs_cwd_inherit(&grandchild,&parent) == EIMBA &&
          !grandchild_dirs[2] && xfs_dirtbl[old].use == 2);
    parent_dirs[4]=0;
    CHECK(xfs_set_process_directory("D:\\CHILD",&child) == E_OK);
    CHECK(child_drive == 3 && parent_drive == 2 && !parent_dirs[3]);
    CHECK(parent_dirs[2] == old && xfs_dirtbl[old].use == 2);
    CHECK(!strcmp(xfs_dirtbl[child_dirs[3]].path->names,"CHILD"));
    lookup_error=EPTHNF; baseline=acquired-released;
    CHECK(xfs_set_process_directory("E:\\BAD",&child) == EPTHNF);
    CHECK(child_drive == 3 && !child_dirs[4] && acquired-released == baseline);
    lookup_error=0;
    CHECK(xfs_set_process_directory("E:\\*",&child) == EPTHNF);
    CHECK(xfs_set_process_directory("!:BAD",&child) == EDRIVE);
    CHECK(xfs_set_process_directory("",&child) == E_OK);
    CHECK(acquired-released == baseline); /* borrowed CWD is never freed/re-adopted */
    /* Exhaust the real table with independent driver references. */
    for (i=1; i<XFS_MAX_CWD; i++) if (!xfs_dirtbl[i].use) {
        CHECK(xfs_root(&model_mount,2,&cookie) == E_OK);
        xfs_dirtbl[i].use=1; xfs_dirtbl[i].cwd=cookie;
    }
    baseline=acquired-released;
    CHECK(xfs_set_process_directory("C:\\REPLACE",&child) == ENSMEM);
    CHECK(child_dirs[2] == old && xfs_dirtbl[old].use == 2 && acquired-released == baseline);
    CHECK(child_drive == 3 && parent_dirs[2] == old);
    /* Its unique old D: slot may be replaced without a spare; root needs none. */
    CHECK(xfs_set_process_directory("D:\\REPLACE",&child) == E_OK);
    CHECK(acquired-released == baseline);
    CHECK(xfs_set_process_directory("D:\\",&child) == E_OK && !child_dirs[3]);
    CHECK(acquired-released == baseline-1);
    for (i=1; i<XFS_MAX_CWD; i++) while (xfs_dirtbl[i].use) xfs_dirtbl_release(i);
    memset(parent_dirs,0,sizeof(parent_dirs)); memset(child_dirs,0,sizeof(child_dirs));
    CHECK(acquired == released && run == &parent);
    /* A stale empty small index must not consume its freshly reused slot. */
    parent_dirs[2]=1;
    CHECK(xfs_do_chdir("C:\\STALE") == E_OK && parent_dirs[2] == 1 &&
          xfs_dirtbl[1].use == 1 && acquired == released+1);
    xfs_proc_exit(&parent); CHECK(acquired == released);
    /* Parent-first release and nested inheritance never release a foreign slot. */
    CHECK(xfs_do_chdir("C:\\PARENT") == E_OK);
    CHECK(xfs_cwd_inherit(&child,&parent) == E_OK);
    CHECK(xfs_cwd_inherit(&grandchild,&child) == E_OK);
    old=child_dirs[2]; CHECK(xfs_dirtbl[old].use == 3);
    xfs_proc_exit(&parent); CHECK(xfs_dirtbl[old].use == 2 && !parent_dirs[2]);
    CHECK(xfs_set_process_directory("C:\\CHILD",&child) == E_OK);
    CHECK(xfs_dirtbl[old].use == 1 && grandchild_dirs[2] == old);
    retiring=&child; release_reentry=TRUE;
    xfs_proc_exit(&child);
    release_reentry=FALSE; retiring=NULL;
    CHECK(!child_dirs[2] && grandchild_dirs[2] == old);
    xfs_proc_exit(&grandchild); CHECK(acquired == released);
    /* Media change retains tombstones until all old owners settle. A reused
     * PD and a newly installed directory cannot steal an old owner's slot. */
    CHECK(xfs_do_chdir("C:\\OLDMEDIA") == E_OK);
    CHECK(xfs_cwd_inherit(&child,&parent) == E_OK);
    old=parent_dirs[2]; baseline=released;
    xfs_invalidate_fat_drive(2);
    CHECK(released == baseline+1 && xfs_dirtbl[old].use == 2 && !xfs_dirtbl[old].cwd.mount);
    CHECK(xfs_cwd_inherit(&grandchild,&parent) == E_OK && !grandchild_dirs[2]);
    CHECK(xfs_do_chdir("C:\\NEWMEDIA") == E_OK && parent_dirs[2] != old);
    CHECK(xfs_dirtbl[old].use == 1);
    xfs_proc_exit(&child); CHECK(!xfs_dirtbl[old].use);
    CHECK(xfs_cwd_inherit(&child,&parent) == E_OK);
    xfs_proc_exit(&parent); xfs_proc_exit(&child); xfs_proc_exit(&grandchild);
    CHECK(acquired == released);
    /* Real filesystem longjmp, correct hosted jmp_buf ABI, and production
     * guards: unwind every temporary hold before the original outer handler. */
    model_fs.mkdir = fault_mkdir;
    model_fs.rmdir = fault_directory;
    model_fs.remove = fault_directory;
    model_fs.rename = fault_rename;
    model_fs.opendir = model_opendir;
    model_fs.readdir = fault_readdir;
    model_fs.closedir = model_closedir;
    for (i=1;i<=11;i++) check_disk_cleanup(i,i==11 ? E_CHNG : EWRITF);
    CHECK(xfs_do_chdir("C:\\RETAINED") == E_OK);
    old=parent_dirs[2]; baseline=acquired-released;
    check_disk_cleanup(12,EWRITF);
    check_disk_cleanup(13,EWRITF);
    check_disk_cleanup(14,EWRITF);
    CHECK(xfs_rebind_drive(3, &second_mount, 3) == E_OK);
    check_disk_cleanup(15,EWRITF);
    CHECK(xfs_unbind_drive(3) == E_OK);
    CHECK(parent_dirs[2] == old && xfs_dirtbl[old].use == 1 && acquired-released == baseline);
    xfs_proc_exit(&parent); CHECK(acquired == released);
    reject_open = TRUE;
    fault_code = EWRITF;
    CHECK(xfs_do_open("C:\\A", RW_MODE) == ENHNDL && acquired == released);
    CHECK(xfs_do_create("C:\\A", 0, INT16_MAX) == ENHNDL && acquired == released);
    CHECK(unpublished_closes == 2 && unpublished_releases == 2 && !file_owner.f_dynamic);
    {
        XFS_FILE *image;
        UBYTE value;
        CHECK(xfs_open_description("C:\\A", RW_MODE, 0, FALSE, &image) == E_OK);
        image->fp.links = INT16_MAX;
        CHECK(xfs_hold_file(image) && image->fp.links == INT16_MAX + 1L);
        image->fp.links = INT32_MAX;
        CHECK(!xfs_hold_file(image) && image->fp.links == INT32_MAX);
        image->fp.links = 1;
        CHECK(!file_owner.f_dynamic && xfs_hold_file(image));
        CHECK(xfs_close_file(image) == E_OK && unpublished_closes == 2);
        CHECK(xfs_read(image, 1, &value) == 1 && value == 2);
        CHECK(xfs_close_file(image) == EWRITF && unpublished_closes == 3);
        CHECK(acquired == released && unpublished_releases == 3);
    }
    CHECK(!heap_objects);
    __builtin_printf("Failed XFS file publication releases its driver cookie after consuming close returns an error: PASS\n");
    __builtin_printf("Production XFS child CWD: isolation, shared ownership, full-table rollback cookie reclamation and disk-error unwind: PASS\n");
    return 0;
}
