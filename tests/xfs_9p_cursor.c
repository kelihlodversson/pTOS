/* Exercise the real 9P codec and XFS index mapping with server-chosen values
 * which a native host directory cannot be relied upon to generate. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include "emutos.h"
#undef BYTE_ORDER
#undef LITTLE_ENDIAN
#undef BIG_ENDIAN
#include "../include/endian.h"
#undef CONF_WITH_HIGHER_HALF
#define CONF_WITH_HIGHER_HALF 1
#undef CONF_WITH_VIRTIO_9P
#define CONF_WITH_VIRTIO_9P 1
#define MACHINE_VIRT_M68K 1
#undef CONF_VIRTIO_9P_MAX_FIDS
#define CONF_VIRTIO_9P_MAX_FIDS 8
#undef CONF_VIRTIO_9P_MSIZE
#define CONF_VIRTIO_9P_MSIZE 1024
#undef CONF_VIRTIO_9P_DRIVE
#define CONF_VIRTIO_9P_DRIVE 16
#include "../bios/virtio_9p.c"
#define v9p_dev v9p_file_driver
#include "../fs/virtio_9p_xfs.c"
#undef v9p_dev

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "9p:%d: %s\n", __LINE__, #c); abort(); } } while (0)
volatile LONG hz_200;
static const UQUAD positions[] = {0, 0x100000005ULL, 0x200000005ULL};
static const UQUAD identities[] = {0x100001234ULL, 0x200001234ULL};
static const char *names[] = {"first", "second"};
static ULONG reply_size;
static const char *invalid_name;
static BOOL getattr_failed;
static UQUAD mtime_nsec = 7;
static UQUAD link_count = 65539;

/* File seeking is outside this directory-only transport fixture. */
LONG xfs_bounded_seek(LONG position, ULONG size, LONG offset, WORD whence)
{
    (void)position; (void)size; (void)offset; (void)whence;
    abort();
}

size_t strlcpy(char *out, const char *in, size_t capacity)
{
    size_t len = strlen(in);
    if (capacity) {
        size_t used = len < capacity ? len : capacity - 1;
        memcpy(out, in, used);
        out[used] = 0;
    }
    return len;
}

void *ptos_xfs_alloc(ulong bytes) { return calloc(1, bytes); }
ULONG virt_to_phys(const void *p) { return (ULONG)(uintptr_t)p; }

void virtio_desc_set(VIRTIO_DEV *dev, UWORD index, ULONG addr, ULONG len, UWORD flags, UWORD next)
{
    (void)dev; (void)index; (void)addr; (void)len; (void)flags; (void)next;
}

void virtio_submit(VIRTIO_DEV *dev, UWORD index) { CHECK(index == 0); dev->done = FALSE; }

void virtio_notify(VIRTIO_DEV *dev)
{
    UBYTE *p = v9p_rbuf + 7;
    UQUAD received;
    ULONG fid;
    unsigned entry;
    if (v9p_tbuf[4] == P9_TWALK ||
        (v9p_tbuf[4] == P9_TGETATTR && getattr_failed)) {
        v9p_rbuf[4] = P9_RLERROR;
        v9p_put16(v9p_rbuf + 5, V9P_TAG);
        v9p_put32(p, 2);  /* ENOENT: the listed name was removed before the walk. */
        reply_size = 11;
        v9p_put32(v9p_rbuf, reply_size);
        dev->done = TRUE;
        return;
    }
    if (v9p_tbuf[4] == P9_TGETATTR) {
        v9p_get32(v9p_tbuf + 7, &fid);
        CHECK(fid < 3);
        v9p_rbuf[4] = P9_RGETATTR;
        v9p_put16(v9p_rbuf + 5, V9P_TAG);
        memset(p, 0, 153);
        v9p_put64(p, P9_GETATTR_BASIC);
        v9p_put64(p + 13, identities[fid == 2]);
        v9p_put32(p + 21, XFS_IFREG | 0644);
        v9p_put32(p + 25, 65537);
        v9p_put32(p + 29, 65538);
        v9p_put64(p + 33, link_count);
        v9p_put64(p + 41, 0x100000123ULL);
        v9p_put64(p + 49, 8192);
        v9p_put64(p + 89, 42);
        v9p_put64(p + 97, mtime_nsec);
        reply_size = 160;
        v9p_put32(v9p_rbuf, reply_size);
        dev->done = TRUE;
        return;
    }
    CHECK(v9p_tbuf[4] == P9_TREADDIR);
    v9p_get64(v9p_tbuf + 11, &received);
    for (entry = 0; entry < ARRAY_SIZE(positions); entry++)
        if (received == positions[entry]) break;
    CHECK(entry < ARRAY_SIZE(positions));
    v9p_rbuf[4] = P9_RREADDIR;
    v9p_put16(v9p_rbuf + 5, V9P_TAG);
    if (entry == 2) {
        p = v9p_put32(p, 0);
    } else {
        const char *name = invalid_name ? invalid_name : names[entry];
        p = v9p_put32(p, 24 + strlen(name));
        p = v9p_put8(p, 0);
        p = v9p_put32(p, 1);
        p = v9p_put64(p, identities[entry]);
        p = v9p_put64(p, positions[entry+1]);
        p = v9p_put8(p, 0);
        p = v9p_putstr(p, name);
    }
    reply_size = p - v9p_rbuf;
    v9p_put32(v9p_rbuf, reply_size);
    dev->done = TRUE;
}

BOOL virtio_pop_used(VIRTIO_DEV *dev, ULONG *index, ULONG *bytes)
{
    CHECK(dev->done);
    *index = 0;
    *bytes = reply_size;
    return TRUE;
}

static void check_backing_keys(void)
{
    FILEPTR one = {0}, two = {0};
    const void *identity, *other;
    UQUAD generation, version;

    two.fc.index = 1;
    v9p_backing_key(&one, &identity, &generation);
    v9p_backing_key(&two, &other, &version);
    CHECK(identity && identity == other && generation == version);
    two.fc.index = 2;
    v9p_backing_key(&two, &other, &version);
    CHECK(other && other != identity);
    mtime_nsec++;
    v9p_backing_key(&one, &other, &version);
    CHECK(other == identity && version != generation);
    getattr_failed = TRUE;
    v9p_backing_key(&one, &other, &version);
    CHECK(!other);
}

static void check_wide_stat(const ULONG indexes[2])
{
    fcookie cookie = {0};
    STAT first = {0}, alias = {0}, second = {0};

    CHECK(v9p_xfs_stat64(&cookie, &first) == E_OK && first.ino == indexes[0]);
    cookie.index = 1;
    CHECK(v9p_xfs_stat64(&cookie, &alias) == E_OK && alias.ino == first.ino);
    cookie.index = 2;
    CHECK(v9p_xfs_stat64(&cookie, &second) == E_OK && second.ino == indexes[1]);
    CHECK(first.ino != second.ino && first.uid == 65537 && first.gid == 65538);
    CHECK(first.nlink == 65539 && first.rdev == 0x100000123LL);
    link_count = 0x100000000ULL;
    CHECK(v9p_xfs_stat64(&cookie, &second) == EOVERFLOW);
    link_count = 65539;
    mtime_nsec = 999999999ULL;
    CHECK(v9p_xfs_stat64(&cookie, &second) == E_OK && second.mtime.nanoseconds == mtime_nsec);
    mtime_nsec = 1000000000ULL;
    CHECK(v9p_xfs_stat64(&cookie, &second) == EINTRN);
    mtime_nsec = 0x100000007ULL;
    CHECK(v9p_xfs_stat64(&cookie, &second) == EINTRN);
    mtime_nsec = 7;
}

int main(void)
{
    static const char *const invalid[] = {"\200", "\303", "\300\257", "\355\240\200", "\364\220\200\200"};
    UQUAD position = 0;
    ULONG indexes[2], repeat;
    QID9P qid = {0};
    char name[16] = "untouched";
    unsigned i;
    UBYTE clunk[11] = {7, 0, 0, 0, 121, 0, 0, 0, 0, 0, 0};

    CHECK(v9p_clunk_terminal(clunk, 7, 0));
    CHECK(!v9p_clunk_terminal(clunk, EWRITF, 0));
    CHECK(!v9p_clunk_terminal(clunk, 6, 0));
    clunk[5] = 1;
    CHECK(!v9p_clunk_terminal(clunk, 7, 0));
    clunk[5] = 0;
    clunk[4] = 7;
    CHECK(!v9p_clunk_terminal(clunk, 7, 0));
    clunk[0] = 11;
    CHECK(v9p_clunk_terminal(clunk, 11, 0));
    clunk[4] = 120;
    CHECK(!v9p_clunk_terminal(clunk, 11, 0));

    v9p_msize = sizeof(v9p_rbuf);
    for (i = 0; i < ARRAY_SIZE(invalid); i++) {
        invalid_name = invalid[i];
        CHECK(v9p_readdir_one(0, &position, name, sizeof(name), &qid, NULL) == EINTRN);
        CHECK(!position && !qid.path && !strcmp(name, "untouched"));
    }
    invalid_name = NULL;
    for (i = 0; i < 2; i++) {
        CHECK(v9p_readdir_one(0, &position, name, 2, &qid, NULL) == ERANGE);
        CHECK(position == positions[i]);
        CHECK(!v9p_readdir_one(0, &position, name, sizeof(name), &qid, NULL));
        CHECK(position == positions[i+1] && qid.path == identities[i]);
        CHECK(!strcmp(name, names[i]) && !v9p_file_index(qid.path, &indexes[i]));
    }
    CHECK(v9p_readdir_one(0, &position, name, sizeof(name), &qid, NULL) == ENMFIL);
    CHECK(position == positions[2] && indexes[0] != indexes[1]);
    CHECK(!v9p_file_index(identities[0], &repeat) && repeat == indexes[0]);
    for (i = 0; i < 2; i++) {
        DIR dir = {0};
        fcookie fc, dup;
        XATTR attr;
        char record[32];
        dir.flags = i ? TOS_SEARCH : 0;
        CHECK(!v9p_xfs_readdir(&dir, record, sizeof(record), &fc));
        CHECK(!strcmp(record + (i ? 0 : 4), i ? "FIRST" : "first"));
        CHECK(!v9p_xfs_dup(&dup, &fc));
        CHECK(v9p_xfs_getxattr(&fc, &attr) == EFILNF);
        CHECK(v9p_xfs_getxattr(&dup, &attr) == EFILNF);
        CHECK(!v9p_xfs_release(&fc) && !v9p_xfs_release(&dup));
        CHECK(!v9p_fid_pool[0].used);
    }
    check_wide_stat(indexes);
    check_backing_keys();
    puts("9p full-width directory offsets, colliding QIDs and UTF-8 records: PASS");
    puts("9p backing keys: independent opens, full QIDs, same-second mutation and failed getattr: PASS");
    return 0;
}
