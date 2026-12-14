/* The production bridge with modeled mount admission and heap accounting. */
#include <stdio.h>
#include <stdlib.h>
#include "../fs/xfs_test.c"

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "xfs:%d: %s\n", __LINE__, #condition); abort(); \
} } while (0)

static const struct ptos_xfs_mount *registered;
static PD owner;
PD *run = &owner;
static unsigned allocations;
static BOOL fail_alloc;
static unsigned created_mode;
static long large_file_size;
static ulong wide_mtime_ns = 999999999UL;
void fpoll_notify(void) { abort(); } /* This fixture opens regular files only. */
static FS_ERROR_STATE test_disk_error;
FS_ERROR_STATE *fs_error_current(void) { return &test_disk_error; }

void *kalloc(ULONG size)
{
    void *address = fail_alloc ? NULL : malloc(size);

    if (address)
        allocations++;
    return address;
}

void kfree(void *address)
{
    if (address) {
        CHECK(allocations);
        allocations--;
        free(address);
    }
}

WORD kproc_pid(PD *process)
{
    CHECK(process == run);
    return 7;
}

size_t strlcpy(char *out, const char *in, size_t capacity)
{
    size_t size = strlen(in);

    if (capacity) {
        size_t copied = size < capacity - 1 ? size : capacity - 1;

        memcpy(out, in, copied);
        out[copied] = 0;
    }
    return size;
}

LONG xfs_register_drive(WORD drive, const struct ptos_xfs_mount *mount)
{
    XFS_DIRREF root;
    LONG rc;

    if (registered)
        return EACCDN;
    rc = xfs_root(mount, drive, &root);
    if (rc < 0)
        return rc;
    xfs_release_directory(&root);
    registered = mount;
    return E_OK;
}

static long _cdecl wide_fixture(fcookie *cookie, STAT *out)
{
    (void)cookie;
    out->ino = 19;
    out->mode = XFS_IFREG | 0644;
    out->uid = 65537;
    out->rdev = 0x100000123LL;
    out->size = 0x100000000LL;
    out->blocks = 8;
    out->mtime.nanoseconds = wide_mtime_ns;
    return E_OK;
}

static void test_mount_admission(void)
{
    struct ptos_xfs_mount mount = {0};
    struct ptos_xfs_extensions unsupported = test_extensions;

    fail_alloc = TRUE;
    CHECK(ptos_xfs_mount_drive(17, &mount, &test_driver, &test_extensions) == ENSMEM);
    CHECK(!mount.driver && !registered && !allocations);
    fail_alloc = FALSE;
    unsupported.version++;
    CHECK(ptos_xfs_mount_drive(17, &mount, &test_driver, &unsupported) == EINVFN);
    unsupported = test_extensions;
    unsupported.size = offsetof(struct ptos_xfs_extensions, flags) - 1;
    CHECK(ptos_xfs_mount_drive(17, &mount, &test_driver, &unsupported) == EINVFN);
    test_driver.fsflags = FS_NO_C_CACHE;
    CHECK(ptos_xfs_mount_drive(17, &mount, &test_driver, NULL) == EINVFN);
    test_driver.fsflags = FS_EXT_3;
    CHECK(ptos_xfs_prepare_mount(&mount, &test_driver, NULL) == EINVFN);
    test_driver.stat64 = wide_fixture;
    CHECK(ptos_xfs_prepare_mount(&mount, &test_driver, NULL) == E_OK);
    test_driver.fsflags = 0;
    test_driver.stat64 = NULL;
    CHECK(xfs_test_init() == E_OK && registered && !allocations);
    CHECK(xfs_test_init() == EACCDN && !allocations);
}

static long _cdecl cluster_fixture(fcookie *cookie, XATTR *out)
{
    (void)cookie;
    out->mode = XFS_IFIFO | 0600;
    out->blksize = 4096;
    out->nblocks = 3;
    return E_OK;
}

static long _cdecl oversized_inode(fcookie *cookie, XATTR *out)
{
    (void)cookie;
    out->index = (long)0x100000000ULL;
    return E_OK;
}

static void test_stat64(void)
{
    static const struct ptos_xfs_extensions socket_ext = {
        .size = sizeof(socket_ext), .device_mode = XFS_IFSOCK | 0600
    };
    GEMDOS_STAT64 out = {0};
    FILESYS provider = test_driver;
    fcookie cookie = {0};
    XFS_FILE device = {0};

    cookie.fs = &provider;
    provider.getxattr = cluster_fixture;
    CHECK(xfs_stat64(&cookie, NULL, &out) == E_OK);
    CHECK(out.mode == (XFS_IFIFO | 0600) && out.block_size == 4096 && out.blocks == 24);
    if (sizeof(long) > sizeof(ULONG)) {
        provider.getxattr = oversized_inode;
        CHECK(xfs_stat64(&cookie, NULL, &out) == EOVERFLOW);
    }
    provider.fsflags = FS_EXT_3;
    provider.stat64 = wide_fixture;
    CHECK(xfs_stat64(&cookie, NULL, &out) == E_OK);
    CHECK(out.inode == 19 && out.uid == 65537 && out.special_device == 0x100000123LL);
    CHECK(out.size == 0x100000000LL && out.blocks == 8);
    CHECK(out.modification.nanoseconds == 999999999UL);
    wide_mtime_ns = 1000000000UL;
    CHECK(xfs_stat64(&cookie, NULL, &out) == EINVAL);
    CHECK(out.modification.nanoseconds == 999999999UL);

    memset(&out, 0, sizeof(out));
    device.extensions = &socket_ext;
    CHECK(xfs_file_stat64(&device, &out) == E_OK);
    CHECK(out.mode == (XFS_IFSOCK | 0600) && out.links == 1);
}

static long _cdecl create_regular(fcookie *dir, const char *name, unsigned mode,
                                   int attr, fcookie *out)
{
    CHECK(test_node(dir) == &nodes[1] && !strcmp(name, "NEW.TXT") && !attr);
    created_mode = mode;
    test_cookie(out, dir->dev, &nodes[3]);
    return E_OK;
}

static long _cdecl stat_created(fcookie *cookie, XATTR *attr)
{
    CHECK(test_node(cookie) == &nodes[3]);
    memset(attr, 0, sizeof(*attr));
    attr->mode = created_mode;
    return E_OK;
}

static long _cdecl fault_lookup(fcookie *dir, const char *name, fcookie *out)
{
    if (strcmp(name, "FAULT"))
        return test_lookup(dir, name, out);
    errcode = E_CHNG;
    rwerr = EREADF;
    errdrv = 17;
    longjmp(errbuf, 1);
    return EINTRN;
}

static void test_lookup_unwind(XFS_DIRREF *root)
{
    unsigned before = allocations;

    test_driver.lookup = fault_lookup;
    if (setjmp(errbuf)) {
        CHECK(errcode == E_CHNG && rwerr == EREADF && errdrv == 17);
        CHECK(node_refs[0] == 1 && !node_refs[1] && allocations == before);
    } else {
        XFS_DIRREF out;
        UWORD type;

        xfs_lookup_node(root, "FAULT", &out, &type);
        CHECK(0);
    }
    test_driver.lookup = test_lookup;
}

static LONG open_entry(XFS_DIRREF *dir, const char *name, UWORD mode, UWORD attr,
                       BOOL create, XFS_FILE **out)
{
    XFS_DIRREF leaf = {0};
    UWORD type;
    LONG rc = xfs_lookup_node(dir, name, &leaf, &type);

    if (rc < 0 && rc != EFILNF)
        return rc;
    rc = xfs_open(dir, name, &leaf, mode, attr, create, out);
    if (leaf.directory)
        xfs_release_directory(&leaf);
    return rc;
}

static void test_recreate_attributes(XFS_DIRREF *dir)
{
    const char *name = "DATA.TXT";
    XFS_FILE *file;
    XFS_DOS_ATTR attrs;
    unsigned before = allocations;
    UWORD dos_attr = 0;

    data_size = 3;
    test_driver.chattr = NULL;
    CHECK(open_entry(dir, name, RW_MODE, 0, TRUE, &file) == E_OK);
    CHECK(xfs_close_file(file) == E_OK);
    data_size = 3;
    CHECK(open_entry(dir, name, RW_MODE, FA_HIDDEN, TRUE, &file) == EACCDN);
    CHECK(data_size == 3 && !data_attr && !open_files && !node_refs[2] && allocations == before);
    test_driver.chattr = test_chattr;

    open_error = EWRITF;
    CHECK(open_entry(dir, name, RW_MODE, FA_HIDDEN, TRUE, &file) == EWRITF);
    CHECK(data_size == 3 && !data_attr && !open_files && !node_refs[2] && allocations == before);
    open_error = 0;
    CHECK(open_entry(dir, name, RW_MODE, FA_HIDDEN | FA_RO, TRUE, &file) == E_OK);
    CHECK(xfs_fstat(file, &attrs) == E_OK &&
          !attrs.size && attrs.dos_attr == (FA_HIDDEN | FA_RO));
    CHECK(xfs_write(file, 1, (const UBYTE *)"x") == 1);
    CHECK(xfs_close_file(file) == E_OK);
    CHECK(open_entry(dir, name, RW_MODE, 0, TRUE, &file) == EACCDN && data_size == 1);
    CHECK(xfs_chattr(dir, name, NULL, TRUE, &dos_attr) == E_OK);

    file = NULL;
    CHECK(open_entry(dir, name, RW_MODE, FA_VOL, TRUE, &file) == EACCDN);
    CHECK(!file && !data_size && !data_attr && !open_files &&
          !node_refs[2] && allocations == before);
}

static long _cdecl stat_large_file(fcookie *cookie, XATTR *attr)
{
    long rc = test_stat(cookie, attr);

    if (rc == E_OK)
        attr->size = large_file_size;
    return rc;
}

static long _cdecl read_last_byte(FILEPTR *file, char *buffer, long size)
{
    if (!size)
        return 0;
    CHECK(file->pos == INT32_MAX - 1 && size == 1);
    *buffer = 'z';
    file->pos++;
    return 1;
}

static void test_read_at_position_limit(XFS_DIRREF *dir)
{
    XFS_FILE *file;
    UBYTE buffer[] = {0, 'x'};

    CHECK(open_entry(dir, "DATA.TXT", RO_MODE, 0, FALSE, &file) == E_OK);
    test_driver.getxattr = stat_large_file;
    data_device.read = read_last_byte;
    large_file_size = INT32_MAX;
    file->fp.pos = INT32_MAX - 1;
    CHECK(xfs_read(file, 2, buffer) == 1);
    CHECK(buffer[0] == 'z' && buffer[1] == 'x');
    CHECK(file->fp.pos == INT32_MAX && xfs_read(file, 1, buffer) == 0);
    large_file_size = (long)INT32_MAX + 1;
    CHECK(xfs_read(file, 0, buffer) == 0 && xfs_read(file, 1, buffer) == ERANGE);
    CHECK(file->fp.pos == INT32_MAX);
    CHECK(xfs_close_file(file) == E_OK);
    data_device.read = test_read;
    test_driver.getxattr = test_stat;
}

int main(void)
{
    XFS_DIRREF root, dir, child;
    XFS_FILE *file;
    XFS_DOS_ATTR attrs;
    char name[13];
    UBYTE buffer[3] = {0};
    unsigned i;
    UWORD type;

    test_mount_admission();
    test_stat64();
    CHECK(xfs_root(registered, 17, &root) == E_OK);
    test_lookup_unwind(&root);
    CHECK(xfs_lookup_node(&root, "FIXTURE", &dir, &type) == E_OK && type == XFS_IFDIR);
    CHECK(node_refs[0] == 1 && node_refs[1] == 1);
    CHECK(xfs_lookup_node(&dir, "DATA.TXT", &child, &type) == E_OK && type == XFS_IFREG);
    xfs_release_directory(&child);
    CHECK(!node_refs[2]);
    xfs_release_directory(&root);

    /* Model filesystems that store the mode verbatim on a fresh inode. */
    test_driver.creat = create_regular;
    test_driver.getxattr = stat_created;
    CHECK(open_entry(&dir, "NEW.TXT", RW_MODE, 0, TRUE, &file) == E_OK);
    CHECK(created_mode == 0100666 && node_refs[3] == 1);
    CHECK(xfs_close_file(file) == E_OK && !node_refs[3]);
    test_driver.getxattr = test_stat;
    test_driver.creat = NULL;

    test_recreate_attributes(&dir);
    test_read_at_position_limit(&dir);

    open_error = EWRITF;
    CHECK(open_entry(&dir, "DATA.TXT", RO_MODE, 0, FALSE, &file) == EWRITF);
    CHECK(!node_refs[2] && !open_files);
    open_error = 0;
    CHECK(open_entry(&dir, "DATA.TXT", 0x10, 0, FALSE, &file) == EINVFN);
    CHECK(open_entry(&dir, "DATA.TXT", RO_MODE, 0, FALSE, &file) == E_OK);
    CHECK(xfs_write(file, 1, (const UBYTE *)"x") == EACCDN);
    CHECK(xfs_close_file(file) == E_OK);
    CHECK(open_entry(&dir, "DATA.TXT", RW_MODE, 0, TRUE, &file) == E_OK);
    CHECK(open_files == 1 && node_refs[2] == 1);
    CHECK(xfs_write(file, 2, (const UBYTE *)"xy") == 2);
    CHECK(file->fp.pos == 2);
    CHECK(xfs_seek(file, -1, 2) == 1);
    CHECK(xfs_fstat(file, &attrs) == E_OK && attrs.size == 2);
    CHECK(xfs_read(file, 1, buffer) == 1 && buffer[0] == 'y');
    CHECK(xfs_ioctl(file, 0, NULL, 0) == EINVFN);
    CHECK(xfs_ready(file, FS_READY_READ | FS_READY_WRITE) ==
          (FS_READY_READ | FS_READY_WRITE));
    close_error = EWRITF;
    CHECK(xfs_close_file(file) == EWRITF);
    CHECK(!open_files && !node_refs[2]);

    {
        char record[32];
        ULONG number;
        fcookie entry = {0};
        XATTR metadata;

        CHECK(xfs_duplicate_directory(&dir, &child) == E_OK);
        CHECK(xfs_opendir(&child, 2) == ERANGE && !open_dirs);
        CHECK(xfs_opendir(&child, 0) == E_OK);
        CHECK(xfs_next_entry(&child, record + 1, 4, &entry) == ERANGE);
        CHECK(xfs_next_entry(&child, record + 1, 31, &entry) == 13);
        memcpy(&number, record + 1, sizeof(number));
        CHECK(xfs_entry_attributes(&entry, &metadata) == E_OK);
        xfs_drop_entry(&entry);
        CHECK(number == 2 && number == (ULONG)metadata.index);
        CHECK(!strcmp(record + 5, "DATA.TXT"));
        CHECK(xfs_next_entry(&child, record, 32, &entry) == 13);
        xfs_drop_entry(&entry);
        CHECK(xfs_next_entry(&child, record, 32, &entry) == 14);
        CHECK(!strcmp(record + 4, "EVENT.BIN"));
        xfs_drop_entry(&entry);
        CHECK(xfs_next_entry(&child, record, 32, &entry) == ENMFIL && !entry.fs);
        CHECK(xfs_rewinddir(&child) == E_OK);
        CHECK(xfs_next_entry(&child, record, 32, &entry) == 13);
        xfs_drop_entry(&entry);
        CHECK(!strcmp(record + 4, "DATA.TXT"));
        CHECK(xfs_close_directory(&child) == E_OK && !open_dirs);
    }
    CHECK(xfs_readdir(&dir, name, sizeof(name), &attrs) == E_OK);
    CHECK(!strcmp(name, "DATA.TXT"));
    CHECK(xfs_clone_directory(&dir, &child) == E_OK);
    CHECK(open_dirs == 2 && node_refs[1] == 2);
    CHECK(xfs_readdir(&child, name, sizeof(name), &attrs) == E_OK);
    CHECK(!strcmp(name, "NULL.TXT"));
    CHECK(xfs_close_directory(&child) == E_OK);
    CHECK(open_dirs == 1 && xfs_directory_opened(&dir));
    CHECK(xfs_readdir(&dir, name, sizeof(name), &attrs) == E_OK);
    CHECK(!strcmp(name, "NULL.TXT"));
    CHECK(xfs_readdir(&dir, name, sizeof(name), &attrs) == E_OK);
    CHECK(!strcmp(name, "EVENT.BIN"));
    CHECK(xfs_readdir(&dir, name, sizeof(name), &attrs) == ENMFIL);
    CHECK(xfs_close_directory(&dir) == E_OK);

    for (i = 0; i < sizeof(nodes) / sizeof(nodes[0]); i++)
        CHECK(!node_refs[i]);
    CHECK(!allocations && !open_dirs);
    puts("XFS source ABI, full-width cookies, rollback and independent DIR ownership: PASS");
    return 0;
}
