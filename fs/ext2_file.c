/*
 * Filename:     ext2dev.c
 * Project:      ext2 file system driver for MiNT
 *
 * Note:         Please send suggestions, patches or bug reports to
 *               the MiNT mailing list <freemint-discuss@lists.sourceforge.net>
 *
 * Copying:      Copyright 1999 Frank Naumann (fnaumann@freemint.de)
 *               Copyright 1998, 1999 Axel Kaiser (DKaiser@AM-Gruppe.de)
 *
 * Portions copyright 1992, 1993, 1994, 1995 Remy Card (card@masi.ibp.fr)
 * and 1991, 1992 Linus Torvalds (torvalds@klaava.helsinki.fi)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#include "ext2_file.h"
#include "ram_xfs.h"
#include "ext2_xfs.h"
#include "ext2_inode.h"
#include "ext2_super.h"
#include "ext2_truncate.h"
#include "xfs_share.h"
static long _cdecl e_open       (FILEPTR *f);
static long _cdecl e_close      (FILEPTR *f, int pid);
static long _cdecl e_write      (FILEPTR *f, const char *buf, long len);
static long _cdecl e_read       (FILEPTR *f, char *buf, long len);
static long _cdecl e_lseek      (FILEPTR *f, long offset, int flag);
static long _cdecl e_datime     (FILEPTR *f, ushort *timeptr, int flag);
static long _cdecl e_select     (FILEPTR *f, long proc, int mode);
static void _cdecl e_unselect   (FILEPTR *f, long proc, int mode);


DEVDRV ext2_dev =
{
    .open =       e_open,
    .write =      e_write,
    .read =       e_read,
    .lseek =      e_lseek,
    .datime =     e_datime,
    .close =      e_close,
    .select =     e_select,
    .unselect =   e_unselect,
    .writeb =     NULL,
    .readb =      NULL
};


static long _cdecl
e_open (FILEPTR *f)
{
    COOKIE *c = (COOKIE *) f->fc.index;
    int access = f->flags & O_RWMODE;
    BOOL writable = access == O_WRONLY || access == O_RDWR;
    LONG rc;

    DEBUG (("Ext2-FS: e_open: enter #%li", c->inode));

    if (!EXT2_ISREG (le2cpu16 (c->in.i_mode)))
    {
        if (!(EXT2_ISDIR (le2cpu16 (c->in.i_mode)) &&
             access == O_RDONLY)) {
            DEBUG (("Ext2-FS [%c]: e_open: not a regular file or read-only directory (#%ld)", DriveToLetter(f->fc.dev), c->inode));
            return EACCES;
        }
    }

    if (writable)
    {
        if (c->s->s_flags & MS_RDONLY)
            return EROFS;

        if (IS_IMMUTABLE (c))
            return EACCES;
    }

    if (c->in.i_size_high || le2cpu32(c->in.i_size) > INT32_MAX)
    {
        DEBUG (("Ext2-FS [%c]: e_open: attempt to open a 64bit file(#%ld)", DriveToLetter(f->fc.dev), c->inode));
        return EFBIG;
    }

    if (xfs_deny_share(c->open,f))
        return EACCES;

    if ((f->flags & O_TRUNC) && IS_APPEND(c))
        return EACCES;

    if (writable || (f->flags & O_TRUNC)) {
        rc = ext2_begin_write(c->s);
        if (rc < 0)
            return rc;
    }

    if (f->flags & O_TRUNC)
    {
        DEBUG (("e_open: truncate file to 0 bytes"));

        rc = ext2_truncate(c,0);
        if (rc < 0)
            return rc;

    }


    DEBUG (("Ext2-FS: e_open size: %lu", (unsigned long)le2cpu32(c->in.i_size)));

    f->pos = 0;
    f->next = c->open;
    c->open = f;
    c->links++;

    return E_OK;
}

static long _cdecl
e_close (FILEPTR *f, int pid)
{
    COOKIE *c = (COOKIE *) f->fc.index;

    DEBUG (("Ext2-FS: e_close: enter #%li", c->inode));

    UNUSED(pid);

    if (f->links <= 0)
    {
        register FILEPTR **temp;
        register long flag = 1;

        /* remove the FILEPTR from the linked list */
        temp = &c->open;
        while (*temp)
        {
            if (*temp == f)
            {
                *temp = f->next;
                f->next = NULL;
                flag = 0;
                break;
            }
            temp = &(*temp)->next;
        }

        if (flag)
        {
            ALERT (("Ext2-FS: remove open FILEPTR fail in: e_close (%li)", c->inode));
        }

        rel_cookie (c);
    }


    DEBUG (("Ext2-FS: e_close: leave #%li", c->inode));
    return E_OK;
}

static long ext2_read_at_cookie(const fcookie *file, ULONG offset, char *buf, LONG bytes)
{
    COOKIE *c = (COOKIE *)file->index;
    SI *s = c->s;
    ULONG file_size = le2cpu32(c->in.i_size);
    ULONG blocksize = EXT2_BLOCK_SIZE(s);
    LONG done = 0;

    if (ext2_media_status(file) < 0)
        return E_CHNG;
    if (offset >= file_size || bytes <= 0)
        return 0;
    bytes = MIN((ULONG)bytes,file_size - offset);
    while (done < bytes) {
        ULONG within = offset & (blocksize - 1);
        ULONG count = MIN((ULONG)(bytes - done),blocksize - within);
        long rc = E_OK;
        UNIT *u = ext2_read(c,offset >> EXT2_BLOCK_SIZE_BITS(s),&rc);
        if (rc < 0)
            return done ? done : rc;
        if (u)
            memcpy(buf + done,u->data + within,count);
        else
            memset(buf + done,0,count);
        done += count;
        offset += count;
    }
    return done;
}

/* An imported file may have arbitrary padding after EOF in its last
 * allocated block. Preserve holes and clear any padding we make visible. */
static LONG ext2_zero_gap(COOKIE *c, ULONG end)
{
    SI *s = c->s;
    ULONG size = le2cpu32(c->in.i_size);
    ULONG offset = size & EXT2_BLOCK_SIZE_MASK(s);
    long rc;
    UNIT *u;

    if (!offset || end <= size)
        return E_OK;
    u = ext2_read(c,size >> EXT2_BLOCK_SIZE_BITS(s),&rc);
    if (rc < 0)
        return rc;
    if (u) {
        memset(u->data + offset,0,MIN(end - size,EXT2_BLOCK_SIZE(s) - offset));
        bio_MARK_MODIFIED(&bio,u);
    }
    return E_OK;
}

static long _cdecl e_write(FILEPTR *f, const char *buf, long bytes)
{
    COOKIE *c = (COOKIE *)f->fc.index;
    SI *s = c->s;
    ULONG blocksize = EXT2_BLOCK_SIZE(s);
    ULONG pos = (f->flags & O_APPEND) ? le2cpu32(c->in.i_size) : (ULONG)f->pos;
    long done = 0, rc = E_OK;

    if (ext2_media_status(&f->fc) < 0)
        return E_CHNG;
    if (s->s_flags & MS_RDONLY)
        return EROFS;
    if (IS_IMMUTABLE(c) || (IS_APPEND(c) && !(f->flags & O_APPEND)))
        return EACCES;
    if (bytes < 0 || pos > INT32_MAX || (ULONG)bytes > (ULONG)INT32_MAX - pos)
        return EFBIG;
    if (bytes && (rc = ext2_zero_gap(c,pos)) < 0)
        return rc;
    while (done < bytes) {
        ULONG within = pos & (blocksize - 1);
        ULONG count = MIN((ULONG)(bytes - done),blocksize - within);
        UNIT *u = ext2_bread(c,pos >> EXT2_BLOCK_SIZE_BITS(s),&rc);
        if (!u) {
            if (rc >= 0)
                rc = EWRITE;
            break;
        }
        memcpy(u->data + within,buf + done,count);
        bio_MARK_MODIFIED(&bio,u);
        pos += count;
        done += count;
    }
    if (done) {
        ext2_note_content_change(c);
        if (pos > le2cpu32(c->in.i_size))
            c->in.i_size = cpu2le32(pos);
        if (p_geteuid())
            ext2_clear_regular_setid(c);
        c->in.i_ctime = c->in.i_mtime = cpu2le32(CURRENT_TIME);
        mark_inode_dirty(c);
        f->pos = pos;
        rc = ext2_sync_inode(c);
        return rc < 0 ? rc : done;
    }
    return rc;
}

static long _cdecl e_read(FILEPTR *f, char *buf, long bytes)
{
    COOKIE *c = (COOKIE *)f->fc.index;
    long rc = ext2_read_at_cookie(&f->fc,f->pos,buf,bytes);

    if (rc > 0) {
        f->pos += rc;
        if (c->s->writing && !(c->i_flags & MS_NOATIME) && !IS_IMMUTABLE(c)) {
            c->in.i_atime = cpu2le32(CURRENT_TIME);
            mark_inode_dirty(c);
        }
    }
    return rc;
}

static long _cdecl e_lseek(FILEPTR *f, long where, int whence)
{
    COOKIE *c = (COOKIE *)f->fc.index;
    QUAD position = where;

    if (ext2_media_status(&f->fc) < 0)
        return E_CHNG;
    if (whence == SEEK_CUR)
        position += f->pos;
    else if (whence == SEEK_END)
        position += le2cpu32(c->in.i_size);
    else if (whence != SEEK_SET)
        return EINVAL;
    if (position < 0 || position > INT32_MAX)
        return ERANGE;
    f->pos = (long)position;
    return f->pos;
}

long _cdecl ext2_read_at(const FILEPTR *f, ULONG offset, void *buffer, LONG count)
{
    return ext2_read_at_cookie(&f->fc,offset,buffer,count);
}

long _cdecl ext2_backing_size(const FILEPTR *f, ULONG *size)
{
    COOKIE *c = (COOKIE *)f->fc.index;

    if (ext2_media_status(&f->fc) < 0)
        return E_CHNG;
    if (!EXT2_ISREG(le2cpu16(c->in.i_mode)) || (f->flags & O_RWMODE) == O_WRONLY)
        return EACCES;
    *size = le2cpu32(c->in.i_size);
    return E_OK;
}

void _cdecl ext2_backing_key(const FILEPTR *f, const void **identity, UQUAD *generation)
{
    const COOKIE *c = (const COOKIE *)f->fc.index;

    *identity = c->s->di && c->s->di->valid ? c : NULL;
    *generation = c->content_generation;
}

long _cdecl ext2_ioctl_spec(const FILEPTR *f, UWORD command, XFS_IOCTL_SPEC *spec)
{
    UNUSED(f);
    if (command != GEMDOS_FTRUNCATE)
        return EINVFN;
    spec->kind = XFS_IOCTL_IN;
    spec->size = sizeof(LONG);
    return E_OK;
}

long _cdecl ext2_ioctl(FILEPTR *f, UWORD command, void *buffer, ULONG size)
{
    COOKIE *c = (COOKIE *)f->fc.index;
    LONG length, rc;

    if (command != GEMDOS_FTRUNCATE || size != sizeof(length))
        return EINVFN;
    memcpy(&length,buffer,sizeof(length));
    if (length < 0)
        return ERANGE;
    if (ext2_media_status(&f->fc) < 0)
        return E_CHNG;
    if (c->s->s_flags & MS_RDONLY)
        return EROFS;
    if ((f->flags & O_RWMODE) == O_RDONLY || IS_IMMUTABLE(c) || IS_APPEND(c))
        return EACCES;
    if ((ULONG)length < le2cpu32(c->in.i_size))
        return ext2_truncate(c,length);
    rc = ext2_zero_gap(c,length);
    if (rc < 0)
        return rc;
    if ((ULONG)length != le2cpu32(c->in.i_size))
        ext2_note_content_change(c);
    if (p_geteuid())
        ext2_clear_regular_setid(c);
    c->in.i_size = cpu2le32(length);
    c->in.i_ctime = c->in.i_mtime = cpu2le32(CURRENT_TIME);
    mark_inode_dirty(c);
    return ext2_sync_inode(c);
}

static long _cdecl
e_datime(FILEPTR *f, ushort *timeptr, int flag)
{
    COOKIE *c = (COOKIE *)f->fc.index;
    LONG rc;

    if (ext2_media_status(&f->fc) < 0)
        return E_CHNG;
    if (!flag) {
        xfs_dos_time(le2cpu32(c->in.i_mtime),0,&timeptr[1],&timeptr[0]);
        return E_OK;
    }
    if (c->s->s_flags & MS_RDONLY)
        return EROFS;
    if (IS_IMMUTABLE(c) || IS_APPEND(c))
        return EACCES;
    rc = ext2_begin_write(c->s);
    if (rc < 0)
        return rc;
    c->in.i_mtime = cpu2le32((ULONG)unixtime(timeptr[0],timeptr[1]));
    c->in.i_ctime = cpu2le32(CURRENT_TIME);
    mark_inode_dirty(c);
    return ext2_sync_inode(c);
}

static long _cdecl
e_select (FILEPTR *f, long proc, int mode)
{
    DEBUG (("Ext2-FS [%c]: e_select #%li: -> return 1", DriveToLetter(f->fc.dev), ((COOKIE *) f->fc.index)->inode));
    return 1;
}

static void _cdecl
e_unselect (FILEPTR *f, long proc, int mode)
{
    DEBUG (("Ext2-FS [%c]: e_unselect #%li: -> nop", DriveToLetter(f->fc.dev), ((COOKIE *) f->fc.index)->inode));
}
