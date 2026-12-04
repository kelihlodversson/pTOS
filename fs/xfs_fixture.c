/*
 * xfs_fixture.c - throwaway pluggable filesystem self-test driver
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 *
 * Exists only to exercise fs/xfs_namespace.c end-to-end (path dispatch, handle
 * table tagging, the directory-search side table) without needing a
 * real transport - gated behind CONF_WITH_XFS_TEST, development/
 * test scaffolding only, not a starting point for a real driver.
 *
 * One fixed drive letter and a few read-only fixtures in its root directory.
 */

#include "config.h"

#if CONF_WITH_XFS_TEST

#include "portab.h"
#include "xfs.h"
#include "fs.h"
#include "gemerror.h"
#include "string.h"
#if CONF_WITH_FPOLL_TIME64
#include "bdosstub.h"
#include "console.h"
#include "fpoll_kernel.h"
#include "process_files.h"
#endif

#ifndef CONF_XFS_TEST_DRIVE
#define CONF_XFS_TEST_DRIVE 15     /* P: */
#endif

static const char xfs_fixture_contents[] = "Hello from the pluggable filesystem layer!\r\n";

enum {
    XFS_TEST_ROOT, XFS_TEST_FILE,
#if CONF_WITH_FPOLL_TIME64
    XFS_TEST_POLL_CHECK, XFS_TEST_POLL_WAIT, XFS_TEST_POLL_CHURN,
#endif
    XFS_TEST_COUNT
};
static const char *const xfs_fixture_names[] = {
    "XFSTEST.TXT",
#if CONF_WITH_FPOLL_TIME64
    "POLLCHK.TXT", "POLLWAIT.TXT", "POLLCHRN.TXT",
#endif
};

#if CONF_WITH_FPOLL_TIME64
/* The producers and observers share mock device state across open files. */
static BOOL poll_check_ready, poll_wait_sampled, poll_wait_ready;
static UBYTE poll_churn_samples;

static long _cdecl fixture_ready(const FILEPTR *file, UWORD events)
{
    const fcookie *fc = &file->fc;

    if (fc->index == XFS_TEST_POLL_CHECK && !poll_check_ready) {
        /* Publish after observing the old level but before wait admission. */
        poll_check_ready = TRUE;
        fpoll_notify();
        return 0;
    }
    if (fc->index == XFS_TEST_POLL_WAIT) {
        poll_wait_sampled = TRUE;
        if (!poll_wait_ready)
            return 0;
        return (events & FS_READY_READ) | FS_READY_ERROR | FS_READY_HANGUP;
    }
    if (fc->index == XFS_TEST_POLL_CHURN) {
        /* Inject the binding changes a reentrant BIOS status vector can
         * cause. Bound the injection so a broken retry loop fails the test
         * rather than hanging the suite. */
        if (++poll_churn_samples <= 8)
            return process_files_bind_bios(run, 4, H_Console);
        return 0;
    }
    return events & FS_READY_READ;
}
#endif

static FILESYS fixture_fs;

static long _cdecl fixture_root(int drive, fcookie *out)
{
    *out = (fcookie){ &fixture_fs, drive, 0, XFS_TEST_ROOT };
    return E_OK;
}

static long _cdecl fixture_lookup(fcookie *dir, const char *name, fcookie *out)
{
    long index;

    if (dir->index != XFS_TEST_ROOT)
        return EPTHNF;
    if (!strcmp(name, ".") || !strcmp(name, "..")) {
        *out = *dir;
        return E_OK;
    }
    for (index = XFS_TEST_FILE; index < XFS_TEST_COUNT; index++)
        if (!strcmp(name, xfs_fixture_names[index - XFS_TEST_FILE])) {
            *out = *dir;
            out->index = index;
            return E_OK;
        }
    return EFILNF;
}

static long _cdecl fixture_stat(fcookie *fc, XATTR *attr)
{
    memset(attr, 0, sizeof(*attr));
    attr->mode = fc->index == XFS_TEST_ROOT ? XFS_IFDIR | 0555 : XFS_IFREG | 0444;
    attr->attr = fc->index == XFS_TEST_ROOT ? FA_SUBDIR : FA_RO;
    attr->size = fc->index == XFS_TEST_ROOT ? 0 : sizeof(xfs_fixture_contents) - 1;
    return E_OK;
}

static long _cdecl fixture_open(FILEPTR *file)
{
    if (file->flags & MODE_FAC)
        return EACCDN;
#if CONF_WITH_FPOLL_TIME64
    if (file->fc.index == XFS_TEST_POLL_CHECK)
        poll_check_ready = FALSE;
    if (file->fc.index == XFS_TEST_POLL_CHURN)
        poll_churn_samples = 0;
#endif
    return E_OK;
}

static long _cdecl fixture_close(FILEPTR *file, int pid)
{
    (void)file;
    (void)pid;
    return E_OK;
}

static long _cdecl fixture_read(FILEPTR *file, char *buf, long len)
{
    const fcookie *fc = &file->fc;
    long pos = file->pos;
    LONG total = (LONG)sizeof(xfs_fixture_contents) - 1;

    if (fc->index < XFS_TEST_FILE || fc->index >= XFS_TEST_COUNT)
        return EIHNDL;

#if CONF_WITH_FPOLL_TIME64
    if (fc->index == XFS_TEST_POLL_CHURN && len == 1) {
        *buf = poll_churn_samples;
        poll_churn_samples = 0;
        return 1;
    }
    if (fc->index == XFS_TEST_POLL_WAIT) {
        /* A two-byte read resets the test device. A one-byte read in the
         * producer acknowledges a sampled wait and publishes readiness. */
        if (len == 2) {
            poll_wait_sampled = poll_wait_ready = FALSE;
        } else if (len == 1) {
            if (!poll_wait_sampled)
                return 0;
            poll_wait_ready = TRUE;
            fpoll_notify();
        }
    }
#endif

    if (pos >= total)
        return 0;
    if (pos + len > total)
        len = total - pos;

    memcpy(buf, xfs_fixture_contents + pos, (size_t)len);

    return len;
}

static long _cdecl fixture_seek(FILEPTR *file, long offset, int whence)
{
    return xfs_bounded_seek(file->pos, sizeof(xfs_fixture_contents) - 1, offset, whence);
}

static DEVDRV fixture_device = {
    .open = fixture_open,
    .read = fixture_read,
    .lseek = fixture_seek,
    .close = fixture_close
};

static DEVDRV * _cdecl fixture_getdev(fcookie *fc, long *special)
{
    *special = fc->index == XFS_TEST_ROOT ? EACCDN : 0;
    return *special ? NULL : &fixture_device;
}

static long _cdecl fixture_opendir(DIR *dir, int flags)
{
    (void)flags;
    dir->index = 0;
    return dir->fc.index == XFS_TEST_ROOT ? E_OK : EPTHNF;
}

static long _cdecl fixture_readdir(DIR *dir, char *name, int capacity, fcookie *out)
{
    if (dir->index >= XFS_TEST_COUNT - XFS_TEST_FILE)
        return ENMFIL;
    if (dir->flags != TOS_SEARCH) {
        ULONG index = XFS_TEST_FILE + dir->index;
        if (capacity <= (int)sizeof(index)) return ERANGE;
        memcpy(name, &index, sizeof(index));
        name += sizeof(index);
        capacity -= sizeof(index);
    }
    if (strlcpy(name, xfs_fixture_names[dir->index], capacity) >= (size_t)capacity)
        return ERANGE;
    *out = dir->fc;
    out->index = XFS_TEST_FILE + dir->index++;
    return E_OK;
}

static long _cdecl fixture_rewinddir(DIR *dir)
{
    dir->index = 0;
    return E_OK;
}

static long _cdecl fixture_closedir(DIR *dir)
{
    (void)dir;
    return E_OK;
}

static long _cdecl fixture_dfree(fcookie *fc, long out[4])
{
    (void)fc;
    out[0] = 0;
    out[1] = 1;
    out[2] = 512;
    out[3] = 1;
    return E_OK;
}

static FILESYS fixture_fs = {
    .root = fixture_root,
    .lookup = fixture_lookup,
    .getxattr = fixture_stat,
    .getdev = fixture_getdev,
    .opendir = fixture_opendir,
    .readdir = fixture_readdir,
    .rewinddir = fixture_rewinddir,
    .closedir = fixture_closedir,
    .dfree = fixture_dfree
};

static const struct ptos_xfs_extensions fixture_extensions = {
    .version = PTOS_XFS_EXT_VERSION,
    .size = sizeof(fixture_extensions),
    .flags = PTOS_XFS_LEGACY_OPEN | PTOS_XFS_NO_DOS_ATTRIB,
#if CONF_WITH_FPOLL_TIME64
    .ready = fixture_ready,
#endif
};

void xfs_fixture_init(void);
LONG xfs_test_init(void);

void xfs_fixture_init(void)
{
    static struct ptos_xfs_mount fixture_mount;

    ptos_xfs_mount_drive(CONF_XFS_TEST_DRIVE, &fixture_mount, &fixture_fs, &fixture_extensions);
    xfs_test_init();
}

#endif /* CONF_WITH_XFS_TEST */
