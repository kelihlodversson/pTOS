/*
 * Virtio-9p host directories through the native FreeMiNT XFS interface.
 * GPL version 2 or later. See doc/license.txt.
 */
#include "config.h"

#if CONF_WITH_VIRTIO_9P

#include "portab.h"
#include "xfs.h"
#include "rootfs.h"
#include "vfs_path.h"
#include "pathconf.h"
#include "xfs_time.h"
#include "fs.h"
#include "gemerror.h"
#include "kprint.h"
#include "string.h"
#include "virtio_9p.h"

#if CONF_VIRTIO_9P_DRIVE == ROOTFS_DRIVE
#error Configure CONF_VIRTIO_9P_DRIVE on another letter. U: is the system root.
#endif

#define V9P_MAX_NAME       255
#define V9P_O_CREAT        0100UL
#define V9P_O_TRUNC        01000UL
#define V9P_NO_FID         ((ULONG)~0UL)

/* Cookie state is private to its owned fid. A directory entry can survive
 * a host-side deletion during listing, in which case it has no fid. */
#define V9P_COOKIE_DIR     0x01
#define V9P_COOKIE_OPEN    0x02
#define V9P_COOKIE_INDEXED 0x08

static FILESYS v9p_filesys;

static void v9p_cookie(fcookie *out, UWORD drive, ULONG fid, UWORD flags)
{
    out->fs = &v9p_filesys;
    out->dev = drive;
    out->index = (long)fid;
    out->aux = flags;
}

/* ------------------------------------------------------------------ */
/* GEMDOS 8.3 long<->short name mapping                                */
/* ------------------------------------------------------------------ */

/* Case-insensitive equality - include/string.h has no plain strcasecmp(),
 * only strncasecmp() (which would need an arbitrarily large 'n' to behave
 * like strcasecmp()), so this is simplest as its own tiny helper. */
static BOOL v9p_streqi(const char *a, const char *b)
{
    while (*a && *b)
    {
        if (toupper((UBYTE)*a) != toupper((UBYTE)*b))
            return FALSE;
        a++;
        b++;
    }
    return (*a == *b) ? TRUE : FALSE;
}

static BOOL v9p_short_char(UBYTE c)
{
    return c > ' ' && c < 0x7f && !strchr("\"*+,/:;<=>?[\\]|", c);
}

/* Keep ParaTOS's hash tail for compatibility. Live lookup checks uniqueness. */
static void v9p_filename8_3(char *dest, int destlen, const char *source)
{
    BOOL needshash = FALSE;
    int slen;
    const char *dot = NULL;
    const char *s;
    char buf[13];
    char *d = buf;
    int i;

    for (slen = 0; source[slen]; slen++)
        ;

    if ((source[0] == '.') && ((slen == 1) || ((slen == 2) && (source[1] == '.'))))
    {
        strlcpy(dest, source, (size_t)destlen);
        return;
    }

    /* Scans backward for the last '.' without ever forming a pointer
     * before 'source' - checking (s >= source) after an unconditional
     * s-- would do exactly that on the final step, which is undefined
     * behavior even though every real target here has flat, unsegmented
     * memory where it would cause no actual fault. */
    if (slen > 0)
    {
        s = source + slen - 1;
        for (;;)
        {
            if (*s == '.')
            {
                dot = s;
                break;
            }
            if (s == source)
                break;
            s--;
        }
    }
    if (dot == source)
        dot = NULL;     /* a leading dot doesn't count as an extension separator */

    if ((dot && !dot[1]) || (slen > 12) ||
        (dot && (((dot - source) > 8) || ((slen - (int)(dot - source)) > 4))) ||
        (!dot && (slen > 8)))
    {
        needshash = TRUE;
    }

    for (s = source; *s; s++)
        if (s != dot && (*s == '.' || !v9p_short_char((UBYTE)*s)))
            needshash = TRUE;

    for (s = source; *s && s != dot && d - buf < 8; s++)
        *d++ = (*s != '.' && v9p_short_char((UBYTE)*s)) ? (char)toupper((UBYTE)*s) : '_';
    if (needshash)
        while (d - buf < 8)
            *d++ = '~';

    if (dot && dot[1])
    {
        *d++ = '.';
        for (i = 0, s = dot + 1; i < 3 && *s; i++, s++)
            *d++ = v9p_short_char((UBYTE)*s) ? (char)toupper((UBYTE)*s) : '_';
    }
    *d = 0;

    if (needshash)
    {
        static const char alphabet[32] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345";
        UWORD hash = 0xf00f;

        for (s = source; s[1]; s++)
            hash = (UWORD)((hash << 3) ^ (hash >> 5) ^ (UBYTE)*s ^ ((UWORD)(UBYTE)s[1] << 8));
        hash = (UWORD)((hash << 3) ^ (hash >> 5) ^ (UBYTE)*s);

        buf[4] = '~';
        buf[5] = alphabet[(hash >> 10) & 0x1f];
        buf[6] = alphabet[(hash >> 5) & 0x1f];
        buf[7] = alphabet[hash & 0x1f];
    }

    strlcpy(dest, buf, (size_t)destlen);
}

/* ------------------------------------------------------------------ */
/* A live scan is necessary to distinguish a unique compatibility alias
 * from a collision on a host directory that may change outside pTOS. */
static LONG v9p_resolve_name(ULONG dirfid, const char *name, char *realname,
                             BOOL alias_only)
{
    UQUAD offset = 0;
    char candidate[V9P_MAX_NAME + 1], alias[13];
    BOOL found = FALSE, ambiguous = FALSE;
    LONG rc;

    if (strlen(name) > V9P_MAX_NAME)
        return ERANGE;
    if (!strcmp(name, ".") || !strcmp(name, "..")) {
        strcpy(realname, name);
        return E_OK;
    }
    for (;;) {
        rc = v9p_readdir_one(dirfid, &offset, candidate, sizeof(candidate), NULL, NULL);
        if (rc == ENMFIL)
            break;
        if (rc < 0)
            return rc;
        if (!alias_only && !strcmp(candidate, name)) {
            strcpy(realname, name);
            return E_OK;
        }
        v9p_filename8_3(alias, sizeof(alias), candidate);
        if (v9p_streqi(name, alias)) {
            if (found)
                ambiguous = TRUE;
            else
                strcpy(realname, candidate);
            found = TRUE;
        }
    }
    if (ambiguous)
        return EACCDN;
    return found ? E_OK : EFILNF;
}

static LONG v9p_open_directory(fcookie *dir)
{
    LONG rc;

    if (!(dir->aux & V9P_COOKIE_DIR))
        return EPTHNF;
    if (dir->aux & V9P_COOKIE_OPEN)
        return E_OK;
    rc = v9p_lopen((ULONG)dir->index, 0);
    if (rc >= 0)
        dir->aux |= V9P_COOKIE_OPEN;
    return rc;
}

static LONG v9p_resolve_component(fcookie *dir, const char *name, char *realname)
{
    LONG rc = v9p_open_directory(dir);

    if (rc < 0)
        return rc;
    return v9p_resolve_name((ULONG)dir->index, name, realname, FALSE);
}

static long _cdecl v9p_xfs_release(fcookie *cookie)
{
    ULONG fid = (ULONG)cookie->index;

    cookie->fs = NULL;
    if (fid == V9P_NO_FID)
        return E_OK;
    return v9p_clunk(fid);
}

static long _cdecl v9p_xfs_root(int drive, fcookie *out)
{
    ULONG fid;
    LONG rc = v9p_walk(v9p_root_fid(), 0, NULL, &fid, NULL);

    if (rc < 0)
        return rc;
    v9p_cookie(out, (UWORD)drive, fid, V9P_COOKIE_DIR);
    rc = v9p_open_directory(out);
    if (rc < 0)
        v9p_xfs_release(out);
    return rc;
}

static long _cdecl v9p_xfs_dup(fcookie *out, fcookie *source)
{
    ULONG fid;
    LONG rc;

    if ((ULONG)source->index == V9P_NO_FID) {
        /* The name can still be delivered when its metadata disappeared. */
        *out = *source;
        return E_OK;
    }
    rc = v9p_walk((ULONG)source->index, 0, NULL, &fid, NULL);
    if (rc >= 0)
        v9p_cookie(out, source->dev, fid, source->aux & ~V9P_COOKIE_OPEN);
    return rc;
}

static long _cdecl v9p_xfs_lookup(fcookie *dir, const char *name, fcookie *out)
{
    char realname[V9P_MAX_NAME + 1];
    const char *component = realname;
    QID9P qid;
    ULONG fid;
    LONG rc;

    if (!strcmp(name, "."))
        return v9p_xfs_dup(out, dir);
    rc = v9p_resolve_component(dir, name, realname);
    if (rc < 0)
        return rc;
    rc = v9p_walk((ULONG)dir->index, 1, &component, &fid, &qid);
    if (rc >= 0)
        v9p_cookie(out, dir->dev, fid, qid.type & V9P_QTDIR ? V9P_COOKIE_DIR : 0);
    return rc;
}

static long _cdecl v9p_component_names(fcookie *parent, fcookie *child, const char *input,
                                       char *canonical, char *alias)
{
    const char *name = canonical;
    char resolved[V9P_MAX_NAME + 1];
    QID9P looked_up;
    P9GETATTR held;
    ULONG fid;
    LONG rc = v9p_resolve_component(parent, input, canonical);
    if (rc < 0)
        return rc;
    v9p_filename8_3(alias, 13, canonical);
    rc = v9p_resolve_name((ULONG)parent->index, alias, resolved, TRUE);
    if (rc == EACCDN || rc == EFILNF || (rc == E_OK && strcmp(resolved, canonical)))
        *alias = 0;
    else if (rc < 0)
        return rc;
    rc = v9p_walk((ULONG)parent->index, 1, &name, &fid, &looked_up);
    if (rc < 0)
        return rc;
    v9p_clunk(fid);
    rc = v9p_getattr((ULONG)child->index, &held);
    return rc < 0 ? rc : looked_up.path == held.qid.path ? E_OK : E_CHNG;
}

static long _cdecl v9p_xfs_readlink(fcookie *link, char *out, int size)
{
    return v9p_readlink((ULONG)link->index, out, size);
}

/* ------------------------------------------------------------------ */
/* Unix-epoch -> GEMDOS packed date/time                                */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* attributes                                                           */
/* ------------------------------------------------------------------ */

static ULONG v9p_dos_count(UQUAD value)
{
    return value > UINT32_MAX ? UINT32_MAX : (ULONG)value;
}

/* The single 9p mount lasts from boot to shutdown. Intern the full qid.path
 * for backing identity and allocate a four-byte public index on demand. */
typedef struct v9p_inode {
    struct v9p_inode *next;
    UQUAD path;
    UQUAD generation, mtime_sec, ctime_sec;
    ULONG version, size, mtime_nsec, ctime_nsec;
    ULONG number;
} V9P_INODE;

static V9P_INODE *v9p_inodes[32];
static ULONG v9p_last_index;

static V9P_INODE *v9p_inode_for_path(UQUAD path)
{
    V9P_INODE **bucket = &v9p_inodes[(ULONG)(path ^ (path >> 32)) % ARRAY_SIZE(v9p_inodes)];
    V9P_INODE *inode;

    for (inode = *bucket; inode; inode = inode->next)
        if (inode->path == path)
            return inode;
    inode = ptos_xfs_alloc(sizeof(*inode));
    if (!inode)
        return NULL;
    memset(inode, 0, sizeof(*inode));
    inode->path = path;
    inode->next = *bucket;
    *bucket = inode;
    return inode;
}

static LONG v9p_file_index(UQUAD path, ULONG *out)
{
    V9P_INODE *inode = v9p_inode_for_path(path);

    if (!inode)
        return ENSMEM;
    if (!inode->number) {
        if (v9p_last_index == UINT32_MAX)
            return ERANGE;
        inode->number = ++v9p_last_index;
    }
    *out = inode->number;
    return E_OK;
}

static long _cdecl v9p_entry_stat(fcookie *cookie, XATTR *out, STAT *wide)
{
    ULONG fid = (ULONG)cookie->index;
    P9GETATTR attr;
    const unsigned fields = V9P_ATTR_MODE | V9P_ATTR_ATIME | V9P_ATTR_MTIME |
                            V9P_ATTR_CTIME | V9P_ATTR_INO | V9P_ATTR_SIZE;
    LONG rc;

    if (fid == V9P_NO_FID)
        return (WORD)cookie->aux;
    rc = v9p_getattr(fid, &attr);
    if (rc < 0)
        return rc;
    if ((attr.valid & fields) != fields)
        return EINVFN;
    memset(out, 0, sizeof(*out));
    out->dev = cookie->dev;
    out->attr = (cookie->aux & V9P_COOKIE_DIR) ? FA_SUBDIR : 0;
    if (wide || (cookie->aux & V9P_COOKIE_INDEXED)) {
        ULONG number;
        rc = v9p_file_index(attr.qid.path, &number);
        if (rc < 0)
            return rc;
        out->index = (long)number;
    }
    out->mode = (UWORD)attr.mode;
    if (!(attr.mode & 0200))
        out->attr |= FA_RO;
    out->size = (long)v9p_dos_count(attr.size);
    if (wide) {
        if (attr.size > INT64_MAX || attr.blksize > UINT32_MAX ||
            ((attr.valid & V9P_ATTR_BLOCKS) && attr.blocks > INT64_MAX) ||
            ((attr.valid & V9P_ATTR_NLINK) && attr.nlink > UINT32_MAX))
            return EOVERFLOW;
        wide->dev = cookie->dev;
        wide->ino = (ULONG)out->index;
        wide->mode = xfs_mint_mode(out->mode);
        wide->uid = (attr.valid & V9P_ATTR_UID) ? attr.uid : 0;
        wide->gid = (attr.valid & V9P_ATTR_GID) ? attr.gid : 0;
        wide->nlink = (attr.valid & V9P_ATTR_NLINK) ? attr.nlink : 0;
        wide->rdev = (attr.valid & V9P_ATTR_RDEV) ? (QUAD)attr.rdev : 0;
        wide->size = attr.size;
        wide->blocks = (attr.valid & V9P_ATTR_BLOCKS) ? attr.blocks : 0;
        wide->blksize = attr.blksize;
        if ((attr.valid & V9P_ATTR_UID) && attr.uid <= UINT16_MAX)
            out->uid = attr.uid;
        if ((attr.valid & V9P_ATTR_GID) && attr.gid <= UINT16_MAX)
            out->gid = attr.gid;
        if ((attr.valid & V9P_ATTR_NLINK) && attr.nlink <= UINT16_MAX)
            out->nlink = attr.nlink;
        if ((attr.valid & V9P_ATTR_RDEV) && attr.rdev <= UINT16_MAX)
            out->rdev = attr.rdev;
        wide->atime.time64 = attr.atime_sec;
        wide->mtime.time64 = attr.mtime_sec;
        wide->ctime.time64 = attr.ctime_sec;
        wide->atime.nanoseconds = attr.atime_nsec;
        wide->mtime.nanoseconds = attr.mtime_nsec;
        wide->ctime.nanoseconds = attr.ctime_nsec;
    }
    xfs_dos_time((QUAD)attr.mtime_sec, 0, &out->mdate, &out->mtime);
    xfs_dos_time((QUAD)attr.atime_sec, 0, &out->adate, &out->atime);
    xfs_dos_time((QUAD)attr.ctime_sec, 0, &out->cdate, &out->ctime);
    return E_OK;
}

static long _cdecl v9p_xfs_getxattr(fcookie *cookie, XATTR *out)
{
    return v9p_entry_stat(cookie, out, NULL);
}

static long _cdecl v9p_xfs_stat64(fcookie *cookie, STAT *out)
{
    XATTR attr;

    return v9p_entry_stat(cookie, &attr, out);
}

static long _cdecl v9p_xfs_creat(fcookie *dir, const char *name, unsigned mode,
                                int attr, fcookie *out)
{
    ULONG fid;
    LONG rc;

    (void)mode;
    (void)attr; /* Keep the existing 0644 host default. */
    /* Tlcreate replaces the directory fid with an opened file fid. */
    rc = v9p_walk((ULONG)dir->index, 0, NULL, &fid, NULL);
    if (rc < 0)
        return rc;
    rc = v9p_lcreate(fid, name, RW_MODE | V9P_O_CREAT | V9P_O_TRUNC, 0644, NULL);
    if (rc < 0) {
        v9p_clunk(fid);
        return rc;
    }
    v9p_cookie(out, dir->dev, fid, V9P_COOKIE_OPEN);
    return E_OK;
}

static long _cdecl v9p_dev_open(FILEPTR *file)
{
    ULONG flags = file->flags & MODE_FAC;
    LONG rc;

    if (file->fc.aux & V9P_COOKIE_OPEN)
        return E_OK; /* Tlcreate has already opened a new file. */
    if (file->flags & XFS_TRUNC)
        flags |= V9P_O_TRUNC;
    rc = v9p_lopen((ULONG)file->fc.index, flags);
    if (rc >= 0)
        file->fc.aux |= V9P_COOKIE_OPEN;
    return rc;
}

static long _cdecl v9p_dev_close(FILEPTR *file, int pid)
{
    /* FILESYS.release owns the consuming Tclunk for this cookie. */
    (void)file;
    (void)pid;
    return E_OK;
}

static long _cdecl v9p_backing_size(const FILEPTR *file, ULONG *size)
{
    P9GETATTR attr;
    LONG rc = v9p_getattr((ULONG)file->fc.index, &attr);

    if (rc < 0)
        return rc;
    if ((attr.mode & XFS_IFMT) != XFS_IFREG)
        return EOPNOTSUPP;
    if (attr.size > INT32_MAX)
        return ERANGE;
    *size = (ULONG)attr.size;
    return E_OK;
}

static void _cdecl v9p_backing_key(const FILEPTR *file, const void **identity, UQUAD *generation)
{
    const unsigned fields = V9P_ATTR_MODE | V9P_ATTR_SIZE | V9P_ATTR_MTIME | V9P_ATTR_CTIME;
    P9GETATTR attr;
    V9P_INODE *inode;

    *identity = NULL;
    *generation = 0;
    if (v9p_getattr((ULONG)file->fc.index, &attr) < 0 ||
        (attr.valid & fields) != fields || (attr.mode & XFS_IFMT) != XFS_IFREG ||
        attr.size > INT32_MAX || attr.mtime_nsec >= 1000000000UL ||
        attr.ctime_nsec >= 1000000000UL)
        return;
    inode = v9p_inode_for_path(attr.qid.path);
    if (!inode || inode->generation == ~(UQUAD)0)
        return;
    /* QEMU's qid.version can stay unchanged on same-second writes.
     * Compare the full-precision times and size as well as the version. */
    if (!inode->generation || inode->version != attr.qid.version || inode->size != attr.size ||
        inode->mtime_sec != attr.mtime_sec || inode->mtime_nsec != attr.mtime_nsec ||
        inode->ctime_sec != attr.ctime_sec || inode->ctime_nsec != attr.ctime_nsec) {
        inode->generation++;
        inode->version = attr.qid.version;
        inode->size = (ULONG)attr.size;
        inode->mtime_sec = attr.mtime_sec;
        inode->mtime_nsec = (ULONG)attr.mtime_nsec;
        inode->ctime_sec = attr.ctime_sec;
        inode->ctime_nsec = (ULONG)attr.ctime_nsec;
    }
    *identity = inode;
    *generation = inode->generation;
}

static long _cdecl v9p_read_at(const FILEPTR *file, ULONG offset, void *buffer, LONG len)
{
    ULONG fid = (ULONG)file->fc.index;
    UQUAD pos = offset;
    LONG total = 0;

    while (len > 0) {
        LONG rc = v9p_read(fid, pos + total, (ULONG)len, (UBYTE *)buffer + total);

        if (rc < 0)
            return rc;
        if (!rc)
            break;
        total += rc;
        len -= rc;
    }
    return total;
}

static long _cdecl v9p_dev_read(FILEPTR *file, char *buffer, long len)
{
    LONG rc = v9p_read_at(file, (ULONG)file->pos, buffer, len);

    if (rc > 0)
        file->pos += rc;
    return rc;
}

static long _cdecl v9p_dev_write(FILEPTR *file, const char *buffer, long len)
{
    ULONG fid = (ULONG)file->fc.index;
    UQUAD pos = (UQUAD)file->pos;
    LONG total = 0;

    while (len > 0) {
        LONG rc = v9p_write(fid, pos + total, (ULONG)len, (const UBYTE *)buffer + total);

        if (rc < 0)
            return rc;
        if (!rc)
            break;
        total += rc;
        len -= rc;
    }
    file->pos += total;
    return total;
}

static long _cdecl v9p_dev_seek(FILEPTR *file, long offset, int whence)
{
    P9GETATTR attr;
    LONG rc = v9p_getattr((ULONG)file->fc.index, &attr);

    if (rc < 0)
        return rc;
    rc = xfs_bounded_seek((LONG)file->pos, v9p_dos_count(attr.size), (LONG)offset, (WORD)whence);
    if (rc >= 0)
        file->pos = rc;
    return rc;
}

static DEVDRV v9p_dev = {
    .open = v9p_dev_open,
    .read = v9p_dev_read,
    .write = v9p_dev_write,
    .lseek = v9p_dev_seek,
    .close = v9p_dev_close
};

static DEVDRV * _cdecl v9p_xfs_getdev(fcookie *file, long *special)
{
    (void)file;
    *special = 0;
    return &v9p_dev;
}

/* DIR owns the wire offset. fsstuff is byte storage with no alignment
 * promise. The adapter duplicates fc before calling clone_dir. */
static long _cdecl v9p_xfs_rewinddir(DIR *dir)
{
    memset(dir->fsstuff, 0, sizeof(UQUAD));
    dir->index = 0;
    return E_OK;
}

static long _cdecl v9p_xfs_opendir(DIR *dir, int flags)
{
    LONG rc;

    if (flags != 0 && flags != TOS_SEARCH)
        return ERANGE;
    rc = v9p_open_directory(&dir->fc);
    if (rc < 0)
        return rc;
    dir->flags = (UWORD)flags;
    return v9p_xfs_rewinddir(dir);
}

static long _cdecl v9p_xfs_readdir(DIR *dir, char *name, int size, fcookie *out)
{
    char realname[V9P_MAX_NAME + 1];
    char alias[13];
    QID9P listed, walked;
    const char *component = realname;
    ULONG dirfid = (ULONG)dir->fc.index, fid;
    UQUAD offset;
    BOOL directory;
    LONG rc;

    if (size <= 0)
        return ERANGE;
    memcpy(&offset, dir->fsstuff, sizeof(offset));
    do {
        rc = v9p_readdir_one(dirfid, &offset, realname, sizeof(realname), &listed, &directory);
        if (rc < 0)
            return rc;
    } while (!strcmp(realname, ".") || !strcmp(realname, ".."));

    if (dir->flags == TOS_SEARCH) {
        char resolved[V9P_MAX_NAME + 1];

        v9p_filename8_3(alias, sizeof(alias), realname);
        if (strlen(alias) >= (size_t)size)
            return ERANGE;
        rc = v9p_resolve_name(dirfid, alias, resolved, TRUE);
        if (rc < 0 || strcmp(resolved, realname))
            return rc < 0 ? rc : EACCDN;
        strcpy(name, alias);
    } else {
        ULONG index;
        size_t bytes = strlen(realname) + 1;

        if (bytes + sizeof(index) > (size_t)size)
            return ERANGE;
        rc = v9p_file_index(listed.path, &index);
        if (rc < 0)
            return rc;
        memcpy(name, &index, sizeof(index));
        memcpy(name + sizeof(index), realname, bytes);
    }

    /* A replacement at the same name must not supply this entry's XATTR. */
    rc = v9p_walk(dirfid, 1, &component, &fid, &walked);
    if (rc >= 0 && walked.path != listed.path) {
        v9p_clunk(fid);
        rc = EFILNF;
    }
    if (rc < 0)
        v9p_cookie(out, dir->fc.dev, V9P_NO_FID, (UWORD)rc);
    else
        v9p_cookie(out, dir->fc.dev, fid, V9P_COOKIE_INDEXED | (directory ? V9P_COOKIE_DIR : 0));
    memcpy(dir->fsstuff, &offset, sizeof(offset));
    dir->index++;
    return E_OK;
}

static long _cdecl v9p_xfs_closedir(DIR *dir)
{
    (void)dir; /* The directory fid remains owned by fc until release. */
    return E_OK;
}

static long _cdecl v9p_xfs_clone_dir(DIR *out, const DIR *source)
{
    LONG rc = v9p_xfs_opendir(out, source->flags);

    if (rc < 0)
        return rc;
    memcpy(out->fsstuff, source->fsstuff, sizeof(UQUAD));
    out->index = source->index;
    return E_OK;
}

/* ------------------------------------------------------------------ */
/* mkdir/rmdir/remove/rename                                            */
/* ------------------------------------------------------------------ */

/* Unlike Tlcreate, Tmkdir never repurposes 'dfid' - no throwaway dup
 * needed. The new subdirectory's real name is 'name' verbatim (GEMDOS's
 * own 8.3 form, uppercase) - no long-name synthesis on write, matching
 * v9p_xfs_creat()'s own scope for v1. */
static long _cdecl v9p_xfs_mkdir(fcookie *dir, const char *name, unsigned mode)
{
    char realname[V9P_MAX_NAME + 1];
    LONG rc;

    (void)mode; /* Preserve the existing host default permissions. */

    /* GEMDOS Dcreate() must fail (EACCDN, matching xrename()'s own
     * "destination already exists" convention in bdos/fsdir.c) if 'name'
     * already exists under its 8.3 mapping - a literal Tmkdir alone
     * would not catch an existing entry that only matches after
     * short<->long resolution (e.g. a case difference on a
     * case-sensitive host). */
    rc = v9p_resolve_component(dir, name, realname);
    if (rc >= 0)
        return EACCDN;
    if (rc != EFILNF)
        return rc;

    rc = v9p_mkdir((ULONG)dir->index, name, 0755, NULL);


    return rc;
}

static long _cdecl v9p_xfs_rmdir(fcookie *dir, const char *name)
{
    char realname[V9P_MAX_NAME + 1];
    LONG rc;

    rc = v9p_resolve_component(dir, name, realname);
    if (rc < 0)
        return rc;

    rc = v9p_unlinkat((ULONG)dir->index, realname, V9P_AT_REMOVEDIR);

    return rc;
}

static long _cdecl v9p_xfs_remove(fcookie *dir, const char *name)
{
    char realname[V9P_MAX_NAME + 1];
    LONG rc;

    rc = v9p_resolve_component(dir, name, realname);
    if (rc < 0)
        return rc;

    rc = v9p_unlinkat((ULONG)dir->index, realname, 0);

    return rc;
}

static long _cdecl v9p_xfs_rename(fcookie *olddir, char *oldname,
                            fcookie *newdir, const char *newname)
{
    char realoldname[V9P_MAX_NAME + 1];
    char realnewname[V9P_MAX_NAME + 1];
    LONG rc;

    rc = v9p_resolve_component(olddir, oldname, realoldname);
    if (rc < 0)
        return rc;

    /* GEMDOS Frename() must fail (EACCDN, see xrename()'s own
     * ixsfirst()-based check in bdos/fsdir.c) if 'newname' already
     * exists - unlike Trenameat, which follows POSIX rename(2) semantics
     * and would otherwise silently replace an existing target (or, via
     * an 8.3 mapping that only matches after resolution, create a
     * case/long-name-variant duplicate instead of detecting the
     * collision at all). 'newname' itself is passed through as GEMDOS
     * gave it (an 8.3 name) once confirmed free, same "no long-name
     * synthesis on write" scope as create()/mkdir(). */
    rc = v9p_resolve_component(newdir, newname, realnewname);
    if (rc >= 0)
        return EACCDN;
    if (rc != EFILNF)
        return rc;

    rc = v9p_renameat((ULONG)olddir->index, realoldname, (ULONG)newdir->index, newname);

    return rc;
}

static long _cdecl v9p_xfs_pathconf(fcookie *cookie, int which)
{
    P9STATFS stat;
    LONG rc;

    switch (which) {
    case DP_INQUIRE:    return DP_VOLNAMEMAX;
    case DP_IOPEN:      return DP_UNLIMITED;
    case DP_MAXLINKS:   return 1;
    case DP_PATHMAX:    return VFS_PATH_MAX - 1;
    case DP_NAMEMAX:
        rc = v9p_statfs((ULONG)cookie->index, &stat);
        return rc < 0 ? rc : (LONG)(stat.namelen < V9P_MAX_NAME ? stat.namelen : V9P_MAX_NAME);
    case DP_ATOMIC:     return 1;
    case DP_TRUNC:      return DP_NOTRUNC;
    case DP_CASE:       return DP_CASESENS;
    case DP_MODEATTR:   return FA_RO | FA_SUBDIR | DP_FT_DIR | DP_FT_REG | DP_FT_LNK;
    case DP_XATTRFIELDS: return DP_DEV | DP_SIZE | DP_MTIME | DP_ATIME | DP_CTIME;
    case DP_VOLNAMEMAX: return 0;
    default:            return EINVFN;
    }
}

static long _cdecl v9p_xfs_dfree(fcookie *dir, long *out)
{
    P9STATFS stat;
    LONG rc = v9p_statfs((ULONG)dir->index, &stat);

    if (rc < 0)
        return rc;
    out[0] = (long)v9p_dos_count(stat.bfree);
    out[1] = (long)v9p_dos_count(stat.blocks);
    out[2] = (long)stat.bsize;
    out[3] = 1;
    return E_OK;
}

static long _cdecl v9p_xfs_ready(const FILEPTR *file, UWORD events)
{
    (void)file;
    (void)events;
    return EINVFN; /* The existing 9p provider has no readiness contract. */
}

static FILESYS v9p_filesys = {
    .root = v9p_xfs_root,
    .lookup = v9p_xfs_lookup,
    .creat = v9p_xfs_creat,
    .getdev = v9p_xfs_getdev,
    .getxattr = v9p_xfs_getxattr,
    .readlink = v9p_xfs_readlink,
    .mkdir = v9p_xfs_mkdir,
    .rmdir = v9p_xfs_rmdir,
    .remove = v9p_xfs_remove,
    .rename = v9p_xfs_rename,
    .opendir = v9p_xfs_opendir,
    .readdir = v9p_xfs_readdir,
    .rewinddir = v9p_xfs_rewinddir,
    .closedir = v9p_xfs_closedir,
    .dfree = v9p_xfs_dfree,
    .pathconf = v9p_xfs_pathconf,
    .fsflags = FS_CASESENSITIVE | FS_EXT_3,
    .stat64 = v9p_xfs_stat64,
    .release = v9p_xfs_release,
    .dupcookie = v9p_xfs_dup
};

void v9p_xfs_init(void)
{
    static struct ptos_xfs_mount mount;
    static const struct ptos_xfs_extensions extensions = {
        .version = PTOS_XFS_EXT_VERSION,
        .size = sizeof(extensions),
        .clone_dir = v9p_xfs_clone_dir,
        .component_names = v9p_component_names,
        .entry_stat = v9p_entry_stat,
        .backing_size = v9p_backing_size,
        .backing_key = v9p_backing_key,
        .read_at = v9p_read_at,
        .ready = v9p_xfs_ready,
        .flags = PTOS_XFS_LEGACY_OPEN | PTOS_XFS_UNSIGNED_DOS_FIELDS | PTOS_XFS_NO_DOS_ATTRIB |
                 PTOS_XFS_DIR_INDEX | PTOS_XFS_POSIX_XATTR_MODE
    };
    LONG rc;

    if (!virtio_9p_present())
        return;
    rc = ptos_xfs_mount_drive(CONF_VIRTIO_9P_DRIVE, &mount, &v9p_filesys, &extensions);
    if (rc < 0)
        KDEBUG(("v9p_xfs_init: cannot mount host drive, rc=%ld\n", rc));
}

#endif /* CONF_WITH_VIRTIO_9P */
