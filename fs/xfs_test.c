/* Test-only XFS driver installed alongside FAT and virtio-9p.
 * GPL version 2 or later. See doc/license.txt. */
#include "emutos.h"
#include "xfs.h"
#include "fs.h"
#include "gemerror.h"
#include "fpoll_kernel.h"
#include "string.h"
#if CONF_WITH_XFS_BIO_TEST
#include "ptos_xfs_bio.h"
#include "xfs_bio_disk.h"
#include "xfs_namespace.h"
#include "kprint.h"
#include "../tests/xfs/bio_ext2.h"
#include "../tests/xfs/mint_fat_io.h"
#endif
#include "../tests/xfs/event.h"

#define UNUSED(x) (void)(x)
#define EBADARG ERANGE
long _cdecl null_open(FILEPTR *);
long _cdecl null_close(FILEPTR *, int);
long _cdecl null_read(FILEPTR *, char *, long);
long _cdecl null_write(FILEPTR *, const char *, long);
long _cdecl null_lseek(FILEPTR *, long, int);
#include "../tests/xfs/freemint-null.inc"
#undef EBADARG
#undef UNUSED

#define FIXTURE_TRUNC 0x0400

typedef struct {
    const char *name;
    unsigned mode;
} XFS_TEST_NODE;

static const XFS_TEST_NODE nodes[] = {
    { "", 0040755 }, { "FIXTURE", 0040755 },
    { "DATA.TXT", 0100666 }, { "NULL.TXT", 0100666 },
#if CONF_WITH_FPOLL_TIME64
    { "EVENT.BIN", 0100666 },
#endif
};
static unsigned node_refs[ARRAY_SIZE(nodes)];
static FILESYS test_driver;
static char data[64];
static long data_size;
static UWORD data_attr;
static unsigned open_files, open_dirs;
static LONG open_error, close_error;

#if CONF_WITH_FPOLL_TIME64
static FILEPTR *armed_event;
static ULONG event_input, event_payload;
static LONG unready_samples, event_closes;
static BOOL event_pending;
#endif

static const XFS_TEST_NODE *test_node(const fcookie *cookie)
{
    return (const XFS_TEST_NODE *)(intptr_t)cookie->index;
}

static void test_cookie(fcookie *out, unsigned short drive, const XFS_TEST_NODE *node)
{
    out->fs = &test_driver;
    out->dev = drive;
    out->aux = 0;
    out->index = (long)(intptr_t)node;
    node_refs[node - nodes]++;
}

static long _cdecl test_root(int drive, fcookie *out)
{
    test_cookie(out, drive, &nodes[0]);
    return E_OK;
}

static long _cdecl test_lookup(fcookie *dir, const char *name, fcookie *out)
{
    const XFS_TEST_NODE *node = test_node(dir), *target = NULL;
    unsigned i;

    if (!strcmp(name, "."))
        target = node;
    else if (!strcmp(name, ".."))
        target = &nodes[0];
    else if (node == &nodes[0] && !strcmp(name, nodes[1].name))
        target = &nodes[1];
    else if (node == &nodes[1])
        for (i = 2; i < sizeof(nodes) / sizeof(nodes[0]); i++)
            if (!strcmp(name, nodes[i].name))
                target = &nodes[i];
    if (!target)
        return EFILNF;
    test_cookie(out, dir->dev, target);
    return E_OK;
}

static long _cdecl test_dup(fcookie *out, fcookie *cookie)
{
    test_cookie(out, cookie->dev, test_node(cookie));
    return E_OK;
}

static long _cdecl test_release(fcookie *cookie)
{
    const XFS_TEST_NODE *node = test_node(cookie);

    if (!node || !node_refs[node - nodes])
        return EINTRN;
    node_refs[node - nodes]--;
    cookie->index = 0;
    return E_OK;
}

static long _cdecl test_stat(fcookie *cookie, XATTR *attr)
{
    const XFS_TEST_NODE *node = test_node(cookie);

    memset(attr, 0, sizeof(*attr));
    attr->mode = node->mode;
    attr->index = node - nodes;
    if (node < &nodes[2])
        attr->attr = FA_SUBDIR;
    else if (node == &nodes[2]) {
        attr->size = data_size;
        attr->attr = data_attr;
    }
    return E_OK;
}

static long _cdecl test_chattr(fcookie *cookie, int attr)
{
    if (test_node(cookie) != &nodes[2] || (attr & ~FA_NORM))
        return EACCDN;
    data_attr = (UWORD)attr;
    return E_OK;
}

static long _cdecl test_open(FILEPTR *file)
{
    if (open_error)
        return open_error;
    if (file->links != 1 || file->devinfo != file->fc.index)
        return EINTRN;
    if (file->flags & FIXTURE_TRUNC)
        data_size = 0;
    open_files++;
    return E_OK;
}

static long _cdecl test_close(FILEPTR *file, int pid)
{
    (void)pid;
    if (!open_files || file->links)
        return EINTRN;
    open_files--;
    return close_error;
}

static long _cdecl test_read(FILEPTR *file, char *buffer, long size)
{
    if (size > data_size - file->pos)
        size = data_size - file->pos;
    if (size <= 0)
        return 0;
    memcpy(buffer, data + file->pos, (size_t)size);
    file->pos += size;
    return size;
}

static long _cdecl test_write(FILEPTR *file, const char *buffer, long size)
{
    if (size > (long)sizeof(data) - file->pos)
        return ERANGE;
    memcpy(data + file->pos, buffer, (size_t)size);
    file->pos += size;
    if (file->pos > data_size)
        data_size = file->pos;
    return size;
}

static long _cdecl test_seek(FILEPTR *file, long offset, int whence)
{
    QUAD target = offset;

    if (whence == 1)
        target += file->pos;
    else if (whence == 2)
        target += data_size;
    if (target < 0 || target > data_size)
        return ERANGE;
    file->pos = (long)target;
    return file->pos;
}

static DEVDRV data_device = {
    .open = test_open, .read = test_read, .write = test_write,
    .lseek = test_seek, .close = test_close
};
static DEVDRV null_device = {
    .open = null_open, .read = null_read, .write = null_write,
    .lseek = null_lseek, .close = null_close
};

#if CONF_WITH_FPOLL_TIME64
static long _cdecl event_close(FILEPTR *file, int pid)
{
    if (file == armed_event) {
        armed_event = NULL;
        event_pending = FALSE;
        event_closes++;
    }
    return test_close(file, pid);
}

static long _cdecl event_read(FILEPTR *file, char *buffer, long size)
{
    if (file != armed_event || !event_pending)
        return EAGAIN;
    if (size != sizeof(event_payload))
        return ERANGE;
    memcpy(buffer, &event_payload, sizeof(event_payload));
    event_pending = FALSE;
    return sizeof(event_payload);
}

static long _cdecl event_write(FILEPTR *file, const char *buffer, long size)
{
    ULONG value;

    if (size != sizeof(value))
        return ERANGE;
    if (!armed_event || file == armed_event || unready_samples < 2 || event_pending)
        return EAGAIN;
    memcpy(&value, buffer, sizeof(value));
    event_payload = value ^ event_input;
    event_pending = TRUE;
    fpoll_notify();
    return sizeof(value);
}

static DEVDRV event_device = {
    .open = test_open, .read = event_read, .write = event_write, .close = event_close
};

static long _cdecl test_ready(const FILEPTR *file, UWORD events)
{
    if (file->dev != &event_device)
        return events & (FS_READY_READ | FS_READY_WRITE);
    if (file == armed_event && (events & FS_READY_READ)) {
        if (event_pending)
            return FS_READY_READ;
        unready_samples++;
    }
    return 0;
}

static long _cdecl test_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec)
{
    switch (command) {
    case XFS_TEST_ARM:
        if (file->dev != &event_device)
            break;
        *spec = (XFS_IOCTL_SPEC){ XFS_IOCTL_INOUT, sizeof(ULONG) };
        return E_OK;
    case XFS_TEST_SAMPLE_COUNT:
    case XFS_TEST_CLOSE_COUNT:
    case XFS_TEST_OPEN_FLAGS:
        if (file->dev != &data_device)
            break;
        *spec = (XFS_IOCTL_SPEC){ XFS_IOCTL_NONE, 0 };
        return E_OK;
    case XFS_TEST_SCALAR:
        if (file->dev != &event_device)
            break;
        *spec = (XFS_IOCTL_SPEC){ XFS_IOCTL_SCALAR, 0 };
        return E_OK;
    }
    return EINVFN;
}

static long _cdecl test_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG size)
{
    XFS_IOCTL_SPEC spec;
    ULONG *arg = buffer;

    if (test_ioctl_spec(file, command, &spec) != E_OK)
        return EINVFN;
    if (spec.kind == XFS_IOCTL_NONE) {
        if (buffer || size)
            return EINVAL;
        if (command == XFS_TEST_OPEN_FLAGS)
            return file->flags;
        return command == XFS_TEST_CLOSE_COUNT ? event_closes : unready_samples;
    }
    if (!arg || size != sizeof(*arg))
        return EINVAL;
    if (command == XFS_TEST_SCALAR)
        return *arg == XFS_TEST_INPUT ? E_OK : EINVAL;
    if (armed_event)
        return EACCDN;
    if (*arg != XFS_TEST_INPUT)
        return EINVAL;
    armed_event = file;
    event_input = *arg;
    event_pending = FALSE;
    unready_samples = 0;
    *arg = XFS_TEST_REPLY;
    return E_OK;
}
#endif

static DEVDRV * _cdecl test_getdev(fcookie *cookie, long *special)
{
    *special = cookie->index;
#if CONF_WITH_FPOLL_TIME64
    if (test_node(cookie) == &nodes[4])
        return &event_device;
#endif
    return test_node(cookie) == &nodes[2] ? &data_device : &null_device;
}

static long _cdecl test_opendir(DIR *dir, int flags)
{
    if (flags != 0 && flags != TOS_SEARCH)
        return EINVAL;
    dir->fsstuff[0] = 1;
    open_dirs++;
    return E_OK;
}

static long _cdecl test_readdir(DIR *dir, char *name, int size, fcookie *out)
{
    unsigned index = dir->index;
    const XFS_TEST_NODE *node;

    if (!dir->fsstuff[0])
        return EIHNDL;
    if (test_node(&dir->fc) == &nodes[0]) {
        if (index != 0)
            return ENMFIL;
        node = &nodes[1];
    } else {
        if (index >= sizeof(nodes) / sizeof(nodes[0]) - 2)
            return ENMFIL;
        node = &nodes[2 + index];
    }
    if (dir->flags == 0) {
        ULONG number = node - nodes;
        if (size <= (int)sizeof(number))
            return ERANGE;
        memcpy(name, &number, sizeof(number));
        name += sizeof(number);
        size -= sizeof(number);
    }
    if (strlcpy(name, node->name, size) >= (size_t)size)
        return ERANGE;
    test_cookie(out, dir->fc.dev, node);
    dir->index++;
    return E_OK;
}

static long _cdecl test_rewinddir(DIR *dir)
{
    dir->index = 0;
    return E_OK;
}

static long _cdecl test_closedir(DIR *dir)
{
    if (!dir->fsstuff[0] || !open_dirs)
        return EIHNDL;
    dir->fsstuff[0] = 0;
    open_dirs--;
    return E_OK;
}

static long _cdecl test_clone_dir(DIR *out, const DIR *source)
{
    if (!source->fsstuff[0])
        return EIHNDL;
    out->index = source->index;
    return test_opendir(out, source->flags);
}

static FILESYS test_driver = {
    .root = test_root, .lookup = test_lookup, .getxattr = test_stat,
    .chattr = test_chattr,
    .getdev = test_getdev, .release = test_release, .dupcookie = test_dup,
    .opendir = test_opendir, .readdir = test_readdir, .rewinddir = test_rewinddir, .closedir = test_closedir
};
static const struct ptos_xfs_extensions test_extensions = {
    .version = PTOS_XFS_EXT_VERSION, .size = sizeof(test_extensions),
    .clone_dir = test_clone_dir,
#if CONF_WITH_FPOLL_TIME64
    .ready = test_ready, .ioctl = test_ioctl, .ioctl_spec = test_ioctl_spec
#endif
};

static FILESYS * _cdecl test_init(struct kerinfo *kernel)
{
    void *probe = kernel->kmalloc(1024);  /* Larger than a GEMDOS OSM block. */

    if (!probe)
        return NULL;
    kernel->kfree(probe);
#if CONF_WITH_XFS_BIO_TEST
    kprintf("XFS BIO native ext2: %s\n", bio_ext2_probe(kernel->bio, 3) ? "PASS" : "FAIL");
    {
        /* Only the disposable volume prepared by the test runner can
         * enter the writable fixture. The boot volume remains untouched. */
        BIO *bio = kernel->bio;
        DI *di = bio ? bio->get_di(4) : NULL;
        BOOL fixture = FALSE;
        if (di) {
            UNIT *u = bio->read(di, 0, 512);
            if (u) {
                /* BPB_FATSz16 selects the extended boot record layout. */
                unsigned id = u->data[22] || u->data[23] ? 39 : 67;
                fixture = !memcmp(u->data + id, "SOTPPTOSXFSTEST", 15);
            }
            bio->free_di(di);
        }
        if (fixture) {
            LONG rc = mint_fat_io_probe(4);
            kprintf("XFS FreeMiNT native VFAT: %s (%ld)\n", rc == E_OK ? "PASS" : "FAIL", (long)rc);
        }
    }
#endif
    return &test_driver;
}

LONG xfs_test_init(void);
LONG xfs_test_init(void)
{
    static struct ptos_xfs_mount mount;

    return ptos_xfs_mount_drive('R' - 'A', &mount,
                               ptos_xfs_init_driver(test_init), &test_extensions);
}

#if CONF_WITH_XFS_BIO_TEST && XFS_BIO_PARTITION_SLOTS
void xfs_volume_test_init(void);
void xfs_volume_test_init(void)
{
    static const char message[] = "unlettered FAT partition";
    XFS_FILE *file;
    char content[sizeof(message)];
    LONG rc;

    if (!xfs_bio_partition_generation(BLKDEVNUM)) return;
    rc = xfs_open_description("V:/EXTRAFAT/VOLUME.TXT",RO_MODE,0,FALSE,&file);
    if (rc == E_OK) {
        rc = xfs_read(file,sizeof(content),(UBYTE *)content);
        if (xfs_close_file(file) != E_OK || rc != (LONG)sizeof(content) - 1 ||
            memcmp(content,message,sizeof(message) - 1))
            rc = EREADF;
        else
            rc = xfs_open_description("V:/PART001/RESULT.TXT",RW_MODE,0,TRUE,&file);
        if (rc == E_OK) {
            rc = xfs_write(file,sizeof(message) - 1,(const UBYTE *)message);
            if (xfs_close_file(file) != E_OK || rc != (LONG)sizeof(message) - 1)
                rc = EWRITF;
            else
                rc = xfs_sync_providers();
        }
    }
    kprintf("Volumefs unlettered FAT: %s (%ld)\n",rc == E_OK ? "PASS" : "FAIL",(long)rc);
}
#endif
