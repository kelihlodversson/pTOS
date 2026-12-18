/*
 * Filename:     ext2sys.c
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

#include "ext2_xfs.h"
#include "ext2_internal.h"
#include "ext2_file.h"
#include "ext2_inode.h"
#include "ext2_ialloc.h"
#include "ext2_namei.h"
#include "ext2_super.h"
#include "ext2_truncate.h"
#define REQUIRE_EXT2_MEDIA(cookie) do { \
    LONG media = ext2_media_status(cookie); \
    if (media < 0) return media; \
} while (0)

static void ext2_retire(WORD dev);

static long _cdecl e_root       (int dev, fcookie *dir);

static long _cdecl e_lookup     (fcookie *dir, const char *name, fcookie *fc);
static DEVDRV * _cdecl e_getdev     (fcookie *fc, long *devsp);
static long _cdecl e_getxattr   (fcookie *fc, XATTR *xattr);
static long _cdecl e_stat64     (fcookie *fc, STAT *stat);

static long _cdecl e_chattr     (fcookie *fc, int attr);
static long _cdecl e_chown      (fcookie *fc, int uid, int gid);
static long _cdecl e_chmod      (fcookie *fc, unsigned mode);

static long _cdecl e_mkdir      (fcookie *dir, const char *name, unsigned mode);
static long _cdecl e_rmdir      (fcookie *dir, const char *name);
static long _cdecl e_creat      (fcookie *dir, const char *name, unsigned mode, int attr, fcookie *fc);
static long _cdecl e_remove     (fcookie *dir, const char *name);
static long _cdecl e_rename     (fcookie *olddir, char *oldname, fcookie *newdir, const char *newname);

static long _cdecl e_opendir    (DIR *dirh, int flag);
static long _cdecl e_readdir    (DIR *dirh, char *name, int namelen, fcookie *fc);
static long _cdecl e_rewinddir  (DIR *dirh);
static long _cdecl e_closedir   (DIR *dirh);

static long _cdecl e_pathconf   (fcookie *dir, int which);
static long _cdecl e_dfree      (fcookie *dir, long *buffer);
static long _cdecl e_wlabel     (fcookie *dir, const char *name);
static long _cdecl e_rlabel     (fcookie *dir, char *name, int namelen);

static long _cdecl e_symlink    (fcookie *dir, const char *name, const char *to);
static long _cdecl e_readlink   (fcookie *fc, char *buf, int len);
static long _cdecl e_hardlink   (fcookie *fromdir, const char *fromname, fcookie *todir, const char *toname);
static long _cdecl e_dskchng    (int drv, int mode);

static long _cdecl e_release    (fcookie *fc);
static long _cdecl e_dupcookie  (fcookie *dst, fcookie *src);
static long _cdecl e_sync       (void);



FILESYS ext2_filesys =
{
    .next =           NULL,

    fsflags:
    /*
     * FS_KNOPARSE      kernel shouldn't do parsing
     * FS_CASESENSITIVE file names are case sensitive
     * FS_NOXBIT        if a file can be read, it can be executed
     * FS_LONGPATH      file system understands "size" argument to "getname"
     * FS_NO_C_CACHE    don't cache cookies for this filesystem
     * FS_DO_SYNC       file system has a sync function
     * FS_OWN_MEDIACHANGE   filesystem control self media change (dskchng)
     * FS_REENTRANT_L1  fs is level 1 reentrant
     * FS_REENTRANT_L2  fs is level 2 reentrant
     * FS_EXT_1     extensions level 1 - mknod & unmount
     * FS_EXT_2     extensions level 2 - additional place at the end
     * FS_EXT_3     extensions level 3 - stat & native UTC timestamps
     */
    FS_CASESENSITIVE    |
    FS_LONGPATH     |
    FS_DO_SYNC      |
    FS_OWN_MEDIACHANGE  |
    FS_EXT_1        |
    FS_EXT_2        |
    FS_EXT_3        ,

    .root =           e_root,
    .lookup =         e_lookup,
    .creat =          e_creat,
    .getdev =         e_getdev,
    .getxattr =       e_getxattr,
    .chattr =         e_chattr,
    .chown =          e_chown,
    .chmode =         e_chmod,
    .mkdir =          e_mkdir,
    .rmdir =          e_rmdir,
    .remove =         e_remove,
    .rename =         e_rename,
    .opendir =        e_opendir,
    .readdir =        e_readdir,
    .rewinddir =      e_rewinddir,
    .closedir =       e_closedir,
    .pathconf =       e_pathconf,
    .dfree =          e_dfree,
    .writelabel =     e_wlabel,
    .readlabel =      e_rlabel,
    .symlink =        e_symlink,
    .readlink =       e_readlink,
    .hardlink =       e_hardlink,
    .dskchng =        e_dskchng,
    .release =        e_release,
    .dupcookie =      e_dupcookie,
    .sync =           e_sync,

    /* FS_EXT_1 */

    /* FS_EXT_2
     */

    /* FS_EXT_3 */
    .stat64 =         e_stat64,
    .res1 =           0,
    .res2 =           0,
    .res3 =           0,

    .lock = 0, sleepers: 0,
    .block = NULL, deblock: NULL
};


static long _cdecl
e_root (int drv, fcookie *fc)
{
    SI *s;

    if (drv < 0 || drv >= NUM_DRIVES)
        return EDRIVE;
    s = super[drv];
    if (s && xfs_bio_check_media(drv) == E_CHNG) {
        ext2_retire(drv);
        s = NULL;
    }

    DEBUG (("Ext2-FS [%c]: e_root enter (s = %p, mem = %li)", DriveToLetter(drv), s, memory));

    if (!s)
    {
        long i;

        i = read_ext2_sb_info (drv);
        if (i)
        {
            DEBUG (("Ext2-FS [%c]: e_root leave failure", DriveToLetter(drv)));
            return i;
        }

        s = super [drv];
    }

    fc->fs = &ext2_filesys;
    fc->dev = drv;
    fc->aux = 0;
    fc->index = (long) s->root; s->root->links++;

    DEBUG (("Ext2-FS [%c]: e_root leave ok (mem = %li)", DriveToLetter(drv), memory));
    return E_OK;
}

static long _cdecl
e_lookup (fcookie *dir, const char *name, fcookie *fc)
{
    COOKIE *c = (COOKIE *) dir->index;
    SI *s = ((COOKIE *)dir->index)->s;

    REQUIRE_EXT2_MEDIA(dir);

    DEBUG (("Ext2-FS [%c]: e_lookup (%s)", DriveToLetter(dir->dev), name));

    *fc = *dir;

    /* 1 - itself */
    if (!*name || (name [0] == '.' && name [1] == '\0'))
    {
        c->links++;

        DEBUG (("Ext2-FS [%c]: e_lookup: leave ok, (name = \".\")", DriveToLetter(dir->dev)));
        return E_OK;
    }

    /* 2 - parent dir */
    if (name [0] == '.' && name [1] == '.' && name [2] == '\0')
    {
        if (c->inode == EXT2_ROOT_INO)
        {
            DEBUG (("Ext2-FS [%c]: e_lookup: leave ok, EMOUNT, (name = \"..\")", DriveToLetter(dir->dev)));
            return EMOUNT;
        }
    }

    /* 3 - normal entry */
    {
        _DIR *dentry;
        long ret;

        dentry = ext2_search_entry (c, name, strlen (name));
        if (!dentry)
        {
            DEBUG (("Ext2-FS [%c]: e_lookup: leave ENOENT", DriveToLetter(dir->dev)));
            return ENOENT;
        }

        ret = get_cookie (s, dentry->inode, &c);
        if (ret)
        {
            DEBUG (("Ext2-FS [%c]: e_lookup: leave ret = %li", DriveToLetter(dir->dev), ret));
            return ret;
        }

        fc->index = (long) c;
    }

    DEBUG (("Ext2-FS [%c]: e_lookup: leave ok", DriveToLetter(dir->dev)));
    return E_OK;
}

static DEVDRV * _cdecl
e_getdev (fcookie *fc, long *devsp)
{
    if (fc->fs == &ext2_filesys)
        return &ext2_dev;

    *devsp = ENOSYS;

    DEBUG (("Ext2-FS: e_getdev: leave failure"));
    return NULL;
}

static long _cdecl
e_getxattr (fcookie *fc, XATTR *ptr)
{
    COOKIE *c = (COOKIE *) fc->index;
    SI *s = ((COOKIE *)fc->index)->s;

    REQUIRE_EXT2_MEDIA(fc);

    {
        register ushort mode;

        ptr->mode = mode = le2cpu16 (c->in.i_mode);

# if EXT2_IFSOCK != S_IFSOCK
        if (EXT2_ISSOCK (mode))
        {
            ptr->mode &= ~EXT2_IFSOCK;
            ptr->mode |= S_IFSOCK;
        }
# endif
# if EXT2_IFLNK != S_IFLNK
        if (EXT2_ISLNK (mode))
        {
            ptr->mode &= ~EXT2_IFLNK;
            ptr->mode |= S_IFLNK;
        }
# endif
# if EXT2_IFREG != S_IFREG
        if (EXT2_ISREG (mode))
        {
            ptr->mode &= ~EXT2_IFREG;
            ptr->mode |= S_IFREG;
        }
# endif
# if EXT2_IFBLK != S_IFBLK
        if (EXT2_ISBLK (mode))
        {
            ptr->mode &= ~EXT2_IFBLK;
            ptr->mode |= S_IFBLK;
        }
# endif
# if EXT2_IFDIR != S_IFDIR
        if (EXT2_ISDIR (mode))
        {
            ptr->mode &= ~EXT2_IFDIR;
            ptr->mode |= S_IFDIR;
        }
# endif
# if EXT2_IFCHR != S_IFCHR
        if (EXT2_ISCHR (mode))
        {
            ptr->mode &= ~EXT2_IFCHR;
            ptr->mode |= S_IFCHR;
        }
# endif
# if EXT2_IFIFO != S_IFIFO
        if (EXT2_ISFIFO (mode))
        {
            ptr->mode &= ~EXT2_IFIFO;
            ptr->mode |= S_IFIFO;
        }
# endif

        /* fake attr field a little bit */
        if (S_ISDIR (ptr->mode))
        {
            ptr->attr = FA_DIR;
        }
        else
            ptr->attr = (ptr->mode & 0222) ? 0 : FA_RDONLY;
    }

    ptr->index  = c->inode;
    ptr->dev    = c->dev;
    ptr->rdev   = c->rdev;
    ptr->nlink  = le2cpu16 (c->in.i_links_count);
    ptr->uid    = c->in.osd2.linux2.l_i_uid_high ? 65534 : le2cpu16(c->in.i_uid);
    ptr->gid    = c->in.osd2.linux2.l_i_gid_high ? 65534 : le2cpu16(c->in.i_gid);
    ptr->size = EXT2_ISREG(le2cpu16(c->in.i_mode)) && c->in.i_size_high ?
                (long)UINT32_MAX : (long)le2cpu32(c->in.i_size);
    ptr->blksize    = EXT2_BLOCK_SIZE (s);
    /* nblocks is measured in blksize */
    ptr->nblocks    = le2cpu32 (c->in.i_blocks) / (ptr->blksize >> 9);

    xfs_dos_time(le2cpu32(c->in.i_mtime),0,&ptr->mdate,&ptr->mtime);
    xfs_dos_time(le2cpu32(c->in.i_atime),0,&ptr->adate,&ptr->atime);
    xfs_dos_time(le2cpu32(c->in.i_ctime),0,&ptr->cdate,&ptr->ctime);

    DEBUG (("Ext2-FS [%c]: e_getxattr: #%li -> ok", DriveToLetter(fc->dev), c->inode));
    return E_OK;
}

static long _cdecl
e_stat64 (fcookie *fc, STAT *ptr)
{
    COOKIE *c = (COOKIE *) fc->index;
    SI *s = ((COOKIE *)fc->index)->s;

    REQUIRE_EXT2_MEDIA(fc);

    ptr->dev = c->dev;
    ptr->ino = c->inode;
    {
        register ushort mode;

        ptr->mode = mode = le2cpu16 (c->in.i_mode);

# if EXT2_IFSOCK != S_IFSOCK
        if (EXT2_ISSOCK (mode))
        {
            ptr->mode &= ~EXT2_IFSOCK;
            ptr->mode |= S_IFSOCK;
        }
# endif
# if EXT2_IFLNK != S_IFLNK
        if (EXT2_ISLNK (mode))
        {
            ptr->mode &= ~EXT2_IFLNK;
            ptr->mode |= S_IFLNK;
        }
# endif
# if EXT2_IFREG != S_IFREG
        if (EXT2_ISREG (mode))
        {
            ptr->mode &= ~EXT2_IFREG;
            ptr->mode |= S_IFREG;
        }
# endif
# if EXT2_IFBLK != S_IFBLK
        if (EXT2_ISBLK (mode))
        {
            ptr->mode &= ~EXT2_IFBLK;
            ptr->mode |= S_IFBLK;
        }
# endif
# if EXT2_IFDIR != S_IFDIR
        if (EXT2_ISDIR (mode))
        {
            ptr->mode &= ~EXT2_IFDIR;
            ptr->mode |= S_IFDIR;
        }
# endif
# if EXT2_IFCHR != S_IFCHR
        if (EXT2_ISCHR (mode))
        {
            ptr->mode &= ~EXT2_IFCHR;
            ptr->mode |= S_IFCHR;
        }
# endif
# if EXT2_IFIFO != S_IFIFO
        if (EXT2_ISFIFO (mode))
        {
            ptr->mode &= ~EXT2_IFIFO;
            ptr->mode |= S_IFIFO;
        }
# endif
    }
    ptr->nlink      = le2cpu16 (c->in.i_links_count);
    ptr->uid = ((ULONG)le2cpu16(c->in.osd2.linux2.l_i_uid_high) << 16) | le2cpu16(c->in.i_uid);
    ptr->gid = ((ULONG)le2cpu16(c->in.osd2.linux2.l_i_gid_high) << 16) | le2cpu16(c->in.i_gid);
    ptr->rdev       = c->rdev;


    ptr->atime.time64 = le2cpu32(c->in.i_atime);
    ptr->atime.nanoseconds  = 0;


    ptr->mtime.time64 = le2cpu32(c->in.i_mtime);
    ptr->mtime.nanoseconds  = 0;


    ptr->ctime.time64 = le2cpu32(c->in.i_ctime);
    ptr->ctime.nanoseconds  = 0;

    ptr->size = le2cpu32(c->in.i_size);
    if (EXT2_ISREG(le2cpu16(c->in.i_mode)))
    {
        ULONG high = le2cpu32(c->in.i_size_high);
        if (high > INT32_MAX)
            return EOVERFLOW;
        ptr->size |= (llong)high << 32;
    }
    ptr->blocks     = le2cpu32 (c->in.i_blocks);
    ptr->blksize        = EXT2_BLOCK_SIZE (s);
    ptr->flags = le2cpu32(c->in.i_flags);
    ptr->gen = le2cpu32(c->in.i_version);

    bzero (ptr->res, sizeof (ptr->res));

    DEBUG (("Ext2-FS [%c]: e_stat: #%li -> ok", DriveToLetter(fc->dev), c->inode));
    return E_OK;
}

/* the only settable attribute is FA_RDONLY; if the bit is set,
 * the mode is changed so that no write permission exists
 */
static long _cdecl
e_chattr (fcookie *fc, int attr)
{
    COOKIE *c = (COOKIE *) fc->index;
    ushort mode;

    REQUIRE_EXT2_MEDIA(fc);

    DEBUG (("Ext2-FS [%c]: e_chattr: #%li, %x", DriveToLetter(fc->dev), c->inode, attr));

    if (c->s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_IMMUTABLE (c))
        return EACCES;

    if ((attr & FA_RDONLY) || (attr == 0))
    {
        mode = le2cpu16 (c->in.i_mode);

        if (attr)
        {
            /* turn off write permission */
            mode &= ~S_IWUGO;

            DEBUG (("Ext2-FS [%c]: e_chattr: turn off", DriveToLetter(fc->dev)));
            goto write;
        }
        else
        {
            if ((mode & S_IWUGO) == 0)
            {
                /* turn write permission back on */
                mode |= (mode & 0444) >> 1;

                DEBUG (("Ext2-FS [%c]: e_chattr: turn on", DriveToLetter(fc->dev)));
                goto write;
            }
        }
    }

    DEBUG (("Ext2-FS [%c]: e_chattr: return E_OK, nothing done", DriveToLetter(fc->dev)));
    return E_OK;

write:
    c->in.i_mode = cpu2le16 (mode);
    c->in.i_ctime = cpu2le32 (CURRENT_TIME);
    mark_inode_dirty (c);

    bio_SYNC_DRV (&bio, c->s->di);

    DEBUG (("Ext2-FS [%c]: e_chattr: done (%x), return E_OK", DriveToLetter(fc->dev), mode));
    return E_OK;
}

static long _cdecl
e_chown (fcookie *fc, int uid, int gid)
{
    COOKIE *c = (COOKIE *) fc->index;

    REQUIRE_EXT2_MEDIA(fc);

    DEBUG (("Ext2-FS [%c]: e_chown", DriveToLetter(fc->dev)));

    if (c->s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_IMMUTABLE (c))
        return EACCES;

    if (uid != -1) {
        c->in.i_uid = cpu2le16(uid);
        c->in.osd2.linux2.l_i_uid_high = 0;
    }
    if (gid != -1) {
        c->in.i_gid = cpu2le16(gid);
        c->in.osd2.linux2.l_i_gid_high = 0;
    }

    c->in.i_ctime = cpu2le32 (CURRENT_TIME);

    mark_inode_dirty (c);

    bio_SYNC_DRV (&bio, c->s->di);
    return E_OK;
}

static long _cdecl
e_chmod (fcookie *fc, unsigned mode)
{
    COOKIE *c = (COOKIE *) fc->index;

    REQUIRE_EXT2_MEDIA(fc);

    DEBUG (("Ext2-FS [%c]: e_chmod", DriveToLetter(fc->dev)));

    if (c->s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_IMMUTABLE (c))
        return EACCES;

    c->in.i_mode = cpu2le16 ((le2cpu16 (c->in.i_mode) & S_IFMT) | (mode & S_IALLUGO));
    c->in.i_ctime = cpu2le32 (CURRENT_TIME);

    mark_inode_dirty (c);

    bio_SYNC_DRV (&bio, c->s->di);
    return E_OK;
}

static long _cdecl
e_mkdir (fcookie *dir, const char *name, unsigned mode)
{
    SI *s = ((COOKIE *)dir->index)->s;
    COOKIE *dirc = (COOKIE *) dir->index;
    COOKIE *inode;

    long namelen = strlen (name);
    long err = E_OK;


    REQUIRE_EXT2_MEDIA(dir);

    DEBUG (("Ext2-FS [%c]: e_mkdir", DriveToLetter(dir->dev)));

    if (s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_IMMUTABLE (dirc))
        return EACCES;

    if (le2cpu16 (dirc->in.i_links_count) >= EXT2_LINK_MAX)
        return EMLINK;

    if (ext2_search_entry (dirc, name, namelen))
        return EEXIST;

    inode = ext2_new_inode (dirc, EXT2_IFDIR, &err);
    if (!inode)
        return EIO;

    inode->in.i_size = cpu2le32 (EXT2_BLOCK_SIZE (s));
    inode->in.i_blocks = 0;

    /* setup directory block */
    {
        ext2_d2 *de1;
        ext2_d2 *de2;
        UNIT *u;

        u = ext2_bread (inode, 0, &err);
        if (!u)
        {
            err = EIO;
            goto out_no_entry;
        }

        de1 = (ext2_d2 *) u->data;
        de1->inode = cpu2le32 (inode->inode);
        de1->name_len = 1;
        de1->rec_len = cpu2le16 (EXT2_DIR_REC_LEN (de1->name_len));
        de1->name [0] = '.';
        de1->name [1] = '\0';

        de2 = (ext2_d2 *) ((char *) de1 + le2cpu16 (de1->rec_len));
        de2->inode = cpu2le32 (dirc->inode);
        de2->name_len = 2;
        de2->rec_len = cpu2le16 (EXT2_BLOCK_SIZE (s) - EXT2_DIR_REC_LEN (1));
        de2->name [0] = '.';
        de2->name [1] = '.';
        de2->name [2] = '\0';

        if (EXT2_HAS_INCOMPAT_FEATURE (s, EXT2_FEATURE_INCOMPAT_FILETYPE))
        {
            de1->file_type = EXT2_FT_DIR;
            de2->file_type = EXT2_FT_DIR;
        }

        bio_MARK_MODIFIED (&bio, u);
    }

    inode->in.i_links_count = cpu2le16 (2);
    inode->in.i_mode = S_IFDIR | (mode & (S_IRWXUGO | S_ISVTX) /*& ~current->fs->umask*/);
    if (le2cpu16 (dirc->in.i_mode) & S_ISGID)
        inode->in.i_mode |= S_ISGID;
    inode->in.i_mode = cpu2le16 (inode->in.i_mode);
    mark_inode_dirty (inode);

    /* add name to directory */
    {
        ext2_d2 *de;
        UNIT *u;

        u = ext2_add_entry (dirc, name, namelen, &de, &err);
        if (!u)
            goto out_no_entry;

        de->inode = cpu2le32 (inode->inode);
        if (EXT2_HAS_INCOMPAT_FEATURE (s, EXT2_FEATURE_INCOMPAT_FILETYPE))
            de->file_type = EXT2_FT_DIR;

        bio_MARK_MODIFIED (&bio, u);
    }

    dirc->in.i_version = cpu2le32 (++event);
    dirc->in.i_links_count = cpu2le16 (le2cpu16 (dirc->in.i_links_count) + 1);
    dirc->in.i_flags = cpu2le32 (le2cpu32 (dirc->in.i_flags) & ~EXT2_BTREE_FL);
    mark_inode_dirty (dirc);

    /* update directory cache */
    (void) d_get_dir (dirc, inode->inode, name, namelen);

    err = E_OK;
    goto out;

out_no_entry:

    inode->in.i_links_count = 0;
    mark_inode_dirty (inode);

out:
    /* release the cookie */
    rel_cookie (inode);

    bio_SYNC_DRV (&bio, s->di);

    DEBUG (("Ext2-FS [%c]: e_mkdir: leave (%li)", DriveToLetter(dir->dev), err));
    return err;
}

/* routine to check that the specified directory is empty (for rmdir)
 */
static long
empty_dir (COOKIE *inode)
{
    SI *s = inode->s;
    UNIT *u;
    ext2_d2 *de;
    ext2_d2 *de1;

    long i_size = le2cpu32 (inode->in.i_size);
    long offset;
    long err;


    if (i_size < EXT2_DIR_REC_LEN (1) + EXT2_DIR_REC_LEN (2)
        || !(u = ext2_read (inode, 0, &err)))
    {
            ALERT (("Ext2-FS [%c]: empty_dir: bad directory (dir #%li) - no data block", DriveToLetter(inode->dev), inode->inode));
        return 1;
    }

    de = (ext2_d2 *) u->data;
    de1 = (ext2_d2 *) ((char *) de + le2cpu16 (de->rec_len));

    if (le2cpu32 (de->inode) != inode->inode
        || !de1->inode
        || (de->name [0] != '.' || de->name [1] != '\0')
        || (de1->name [0] != '.' || de1->name [1] != '.' || de1->name [2] != '\0'))
    {
            ALERT (("Ext2-FS [%c]: empty_dir: bad directory (dir #%li) - no `.' or `..'", DriveToLetter(inode->dev), inode->inode));
        return 1;
    }

    offset = le2cpu16 (de->rec_len) + le2cpu16 (de1->rec_len);
    de = (ext2_d2 *) ((char *) de1 + le2cpu16 (de1->rec_len));
    while (offset < i_size)
    {
        if (!u || (void *) de >= (void *) (u->data + EXT2_BLOCK_SIZE (s)))
        {
            u = ext2_read (inode, offset >> EXT2_BLOCK_SIZE_BITS (s), &err);
            if (!u)
            {
                ALERT (("Ext2-FS [%c]: empty_dir: directory #%lu contains a hole at offset %lu",
                    DriveToLetter(s->dev), inode->inode, offset));

                offset += EXT2_BLOCK_SIZE (s);
                continue;
            }

            de = (ext2_d2 *) u->data;
        }

        if (!ext2_check_dir_entry ("empty_dir", inode, de, u, offset))
            return 1;

        if (de->inode)
            return 0;

        offset += le2cpu16 (de->rec_len);
        de = (ext2_d2 *) ((char *) de + le2cpu16 (de->rec_len));
    }

    return 1;
}

static long _cdecl
e_rmdir (fcookie *dir, const char *name)
{
    SI *s = ((COOKIE *)dir->index)->s;
    COOKIE *dirc = (COOKIE *) dir->index;
    COOKIE *inode;
    _DIR *dentry;

    long namelen = strlen (name);
    long retval = E_OK;


    REQUIRE_EXT2_MEDIA(dir);

    DEBUG (("Ext2-FS [%c]: e_rmdir (%s)", DriveToLetter(dir->dev), name));

    if (namelen > EXT2_NAME_LEN)
        return ENAMETOOLONG;

    if (s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_IMMUTABLE(dirc) || IS_APPEND(dirc))
        return EACCES;

    dentry = ext2_search_entry (dirc, name, namelen);
    if (!dentry)
        return ENOENT;

    retval = get_cookie (s, dentry->inode, &inode);
    if (retval)
        return retval;

    if (IS_IMMUTABLE (inode))
    {
        retval = EACCES;
        goto out;
    }

    if (!EXT2_ISDIR (le2cpu16 (inode->in.i_mode)))
    {
        retval = ENOTDIR;
        goto out;
    }

    if (inode->inode != dentry->inode)
    {
        retval = EIO;
        goto out;
    }

    if (!empty_dir (inode))
    {
        retval = ENOTEMPTY;
        goto out;
    }

    /* remove name from directory */
    {
        ext2_d2 *de;
        UNIT *u;

        u = ext2_find_entry (dirc, name, namelen, &de);
        if (!u)
        {
            retval = ENOENT;
            goto out;
        }

        if (le2cpu32 (de->inode) != inode->inode)
        {
            retval = ENOENT;
            goto out;
        }

        retval = ext2_delete_entry (de, u);
        dirc->in.i_version = cpu2le32 (++event);

        if (retval)
            goto out;

        /* update directory cache
         */

        /* remove entry itself */
        d_del_dir (dentry);

        /* and possible cached '.' and '..' entries */
        dentry = d_lookup (inode, ".");
        if (dentry)
            d_del_dir (dentry);

        dentry = d_lookup (inode, "..");
        if (dentry)
            d_del_dir (dentry);


    }

    if (le2cpu16 (inode->in.i_links_count) != 2)
        ALERT (("Ext2-FS [%c]: e_rmdir: empty directory has nlink != 2 (%u)", DriveToLetter(dir->dev), le2cpu16 (inode->in.i_links_count)));

    inode->in.i_version = cpu2le32 (++event);
    inode->in.i_links_count = 0;
    inode->in.i_ctime = cpu2le32 (CURRENT_TIME);
    mark_inode_dirty (inode);

    dirc->in.i_links_count = cpu2le16 (le2cpu16 (dirc->in.i_links_count) - 1);
    dirc->in.i_ctime = dirc->in.i_mtime = inode->in.i_ctime;
    dirc->in.i_flags = cpu2le32 (le2cpu32 (dirc->in.i_flags) & ~EXT2_BTREE_FL);
    mark_inode_dirty (dirc);

out:
    /* release the cookie */
    rel_cookie (inode);

    bio_SYNC_DRV (&bio, s->di);

    DEBUG (("Ext2-FS [%c]: e_rmdir: leave (%li)", DriveToLetter(dir->dev), retval));
    return retval;
}

static long _cdecl
e_creat (fcookie *dir, const char *name, unsigned mode, int attr, fcookie *fc)
{
    COOKIE *dirc = (COOKIE *) dir->index;
    COOKIE *inode;

    long namelen = strlen (name);
    long err = EIO;


    REQUIRE_EXT2_MEDIA(dir);

    DEBUG (("Ext2-FS [%c]: e_creat enter (%s)", DriveToLetter(dir->dev), name));

    if (dirc->s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_IMMUTABLE (dirc))
        return EACCES;

    if (ext2_search_entry (dirc, name, namelen))
        return EEXIST;

    inode = ext2_new_inode (dirc, mode, &err);
    if (!inode)
        return err;

    /* add name to directory */
    {
        ext2_d2 *de;
        UNIT *u;

        u = ext2_add_entry (dirc, name, namelen, &de, &err);
        if (!u)
        {
            inode->in.i_links_count = cpu2le16 (le2cpu16 (inode->in.i_links_count) - 1);
            mark_inode_dirty (inode);

            /* release cookie (also delete the inode) */
            rel_cookie (inode);

            return err;
        }
        de->inode = cpu2le32 (inode->inode);

        if (EXT2_HAS_INCOMPAT_FEATURE (dirc->s, EXT2_FEATURE_INCOMPAT_FILETYPE))
            de->file_type = EXT2_FT_REG_FILE;

        bio_MARK_MODIFIED (&bio, u);
    }

    dirc->in.i_version = cpu2le32 (++event);
    mark_inode_dirty (dirc);

    /* update directory cache */
    (void) d_get_dir (dirc, inode->inode, name, strlen (name));

    *fc = *dir;
    fc->index = (long) inode;

    bio_SYNC_DRV (&bio, inode->s->di);

    DEBUG (("Ext2-FS [%c]: e_creat leave OK (#%li, uid = %i, gid = %i)", DriveToLetter(dir->dev), inode->inode, le2cpu16 (inode->in.i_uid), le2cpu16 (inode->in.i_gid)));
    return E_OK;
}

static long _cdecl
e_remove (fcookie *dir, const char *name)
{
    COOKIE *dirc = (COOKIE *) dir->index;
    COOKIE *inode;

    _DIR *dentry;

    long namelen = strlen (name);
    long retval;


    REQUIRE_EXT2_MEDIA(dir);

    DEBUG (("Ext2-FS [%c]: e_remove: enter (%s)", DriveToLetter(dir->dev), name));

    if (namelen > EXT2_NAME_LEN)
        return ENAMETOOLONG;

    if (dirc->s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_IMMUTABLE(dirc) || IS_APPEND(dirc))
        return EACCES;

    dentry = ext2_search_entry (dirc, name, namelen);
    if (!dentry)
        return ENOENT;

    retval = get_cookie (dirc->s, dentry->inode, &inode);
    if (retval)
        return retval;

    if (EXT2_ISDIR (le2cpu16 (inode->in.i_mode))
        || IS_APPEND (inode)
        || IS_IMMUTABLE (inode))
    {
        retval = EACCES;
        goto out;
    }

    if (dentry->inode != inode->inode)
    {
        retval = EIO;
        goto out;
    }

    if (!inode->in.i_links_count)
    {
        ALERT (("Ext2-FS [%c]: ext2_unlink: Deleting nonexistent file (%lu), %d", DriveToLetter(inode->dev), inode->inode, le2cpu16 (inode->in.i_links_count)));
        inode->in.i_links_count = cpu2le16 (1);
    }

    /* remove name from directory */
    {
        ext2_d2 *de;
        UNIT *u;

        u = ext2_find_entry (dirc, name, namelen, &de);
        if (!u)
        {
            retval = ENOENT;
            goto out;
        }

        retval = ext2_delete_entry (de, u);
        if (retval)
        {
            retval = EACCES;
            goto out;
        }

        /* update directory cache */
        d_del_dir (dentry);
    }

    dirc->in.i_version = cpu2le32 (++event);
    dirc->in.i_ctime = dirc->in.i_mtime = cpu2le32 (CURRENT_TIME);
    dirc->in.i_flags = cpu2le32 (le2cpu32 (dirc->in.i_flags) & ~EXT2_BTREE_FL);
    mark_inode_dirty (dirc);

    inode->in.i_links_count = cpu2le16 (le2cpu16 (inode->in.i_links_count) - 1);
    inode->in.i_ctime = dirc->in.i_ctime;
    mark_inode_dirty (inode);

    retval = E_OK;

out:
    /* release cookie (also delete the inode if neccessary) */
    rel_cookie (inode);

    bio_SYNC_DRV (&bio, dirc->s->di);

    DEBUG (("Ext2-FS [%c]: e_remove: leave (%li)", DriveToLetter(dir->dev), retval));
    return retval;
}

static long _cdecl
e_rename (fcookie *olddir, char *oldname, fcookie *newdir, const char *newname)
{
# define PARENT_INO(buffer) \
    (((ext2_d2 *) ((char *) (buffer) + le2cpu16 (((ext2_d2 *) (buffer))->rec_len)))->inode)

    SI *s = ((COOKIE *)olddir->index)->s;

    COOKIE *olddirc = (COOKIE *) olddir->index;
    COOKIE *newdirc = (COOKIE *) newdir->index;
    COOKIE *inode = NULL;

    _DIR *olddentry;
    _DIR *tmpdentry;

    UNIT *old_u = NULL;
    UNIT *new_u = NULL;
    UNIT *dir_u = NULL;

    ext2_d2 *old_de;
    ext2_d2 *new_de;

    long retval = ENOENT;


    REQUIRE_EXT2_MEDIA(olddir);

    DEBUG (("Ext2-FS [%c]: e_rename: #%li: %s -> #%li: %s", DriveToLetter(olddir->dev), olddirc->inode, oldname, newdirc->inode, newname));

    /* check cross drives */
    if (olddir->dev != newdir->dev)
    {
        DEBUG (("Ext2-FS [%c]: e_rename: cross device [%c] -> EXDEV!", DriveToLetter(olddir->dev), DriveToLetter(newdir->dev)));
        return EXDEV;
    }
# if 0  /* paranoia check :-) */
    /* check cross drives - redundant here */
    if (olddirc->dev != newdirc->dev)
    {
        ALERT (("Ext2-FS [%c]: e_rename: !!! cross device [%c] -> EXDEV!", DriveToLetter(olddirc->dev), DriveToLetter(newdirc->dev)));
        return EXDEV;
    }
# endif

    if (s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_APPEND(olddirc) || IS_IMMUTABLE (olddirc) || !EXT2_ISDIR (le2cpu16 (olddirc->in.i_mode))
        || IS_IMMUTABLE (newdirc) || !EXT2_ISDIR (le2cpu16 (newdirc->in.i_mode)))
    {
        return EACCES;
    }

    olddentry = ext2_search_entry (olddirc, oldname, strlen (oldname));
    if (!olddentry)
        goto end_rename;

    old_u = ext2_find_entry (olddirc, oldname, strlen (oldname), &old_de);
    if (!old_u)
        goto end_rename;

    bio.lock (old_u);

    DEBUG (("olddentry->inode = %li <-> old_de->inode = %li", olddentry->inode, le2cpu32 (old_de->inode)));

    retval = get_cookie (s, olddentry->inode, &inode);
    if (retval)
    {
        inode = NULL;
        goto end_rename;
    }

    retval = EACCES;

# if 0
    if ((old_dir->i_mode & S_ISVTX)
        && current->fsuid != old_inode->i_uid
        && current->fsuid != old_dir->i_uid && !capable (CAP_FOWNER))
    {
        goto end_rename;
    }
# endif

    if (IS_APPEND (inode) || IS_IMMUTABLE (inode))
        goto end_rename;

    if (EXT2_ISDIR (le2cpu16 (inode->in.i_mode)))
    {
        COOKIE *check;

        retval = get_cookie (s, newdirc->inode, &check);
        if (retval)
            goto end_rename;

        ASSERT ((check == newdirc));

        {
        ULONG hops = s->sbi.s_inodes_count;
        for (;;)
        {
            _DIR *tmp;

            if (!hops--) {
                rel_cookie(check);
                retval = ELOOP;
                goto end_rename;
            }

            if (check->inode == inode->inode)
            {
                DEBUG (("Ext2-FS [%c]: invalid directory move", DriveToLetter(check->dev)));

                rel_cookie (check);

                retval = EINVAL;
                goto end_rename;
            }

            if (check->inode == EXT2_ROOT_INO)
            {
                rel_cookie (check);
                break;
            }

            tmp = ext2_search_entry (check, "..", 2);
            if (!tmp)
            {
                DEBUG (("Ext2-FS [%c]: ext2_search_entry fail in e_rename", DriveToLetter(check->dev)));

                rel_cookie (check);

                retval = EACCES;
                goto end_rename;
            }

            rel_cookie (check);

            retval = get_cookie (s, tmp->inode, &check);
            if (retval)
            {
                DEBUG (("Ext2-FS [%c]: get_cookie fail in e_rename", DriveToLetter(check->dev)));

                goto end_rename;
            }
        }

        }

        if (le2cpu16 (newdirc->in.i_links_count) >= EXT2_LINK_MAX)
        {
            retval = EMLINK;
            goto end_rename;
        }

        dir_u = ext2_read (inode, 0, &retval);
        if (!dir_u)
            goto end_rename;

        bio.lock (dir_u);

        {
            ext2_d2 *dot = (ext2_d2 *)dir_u->data;
            ULONG offset;
            ext2_d2 *parent;
            if (!ext2_check_dir_entry("rename",inode,dot,dir_u,0))
                goto end_rename;
            offset = le2cpu16(dot->rec_len);
            parent = (ext2_d2 *)(dir_u->data + offset);
            if (!ext2_check_dir_entry("rename",inode,parent,dir_u,offset) ||
                parent->name_len != 2 || memcmp(parent->name,"..",2) ||
                le2cpu32(parent->inode) != olddirc->inode)
                goto end_rename;
        }
    }

    tmpdentry = ext2_search_entry (newdirc, newname, strlen (newname));
    if (tmpdentry)
        goto end_rename;

    new_u = ext2_add_entry (newdirc, newname, strlen (newname), &new_de, &retval);
    if (!new_u)
        goto end_rename;

    bio.lock (new_u);

    new_de->inode = cpu2le32 (inode->inode);
    if (EXT2_HAS_INCOMPAT_FEATURE (s, EXT2_FEATURE_INCOMPAT_FILETYPE))
        new_de->file_type = old_de->file_type;

    bio_MARK_MODIFIED (&bio, new_u);
    bio.unlock (new_u); new_u = NULL;

    ext2_delete_entry (old_de, old_u);
    bio.unlock (old_u); old_u = NULL;

    if (newdirc != olddirc)
    {
        newdirc->in.i_version = cpu2le32 (++event);
        newdirc->in.i_ctime = newdirc->in.i_mtime = cpu2le32 (CURRENT_TIME);
        newdirc->in.i_flags = cpu2le32 (le2cpu32 (newdirc->in.i_flags) & ~EXT2_BTREE_FL);

        if (EXT2_ISDIR (le2cpu16 (inode->in.i_mode)))
        {
            olddirc->in.i_links_count = cpu2le16 (le2cpu16 (olddirc->in.i_links_count) - 1);
            newdirc->in.i_links_count = cpu2le16 (le2cpu16 (newdirc->in.i_links_count) + 1);

            PARENT_INO (dir_u->data) = cpu2le32 (newdirc->inode);

            bio_MARK_MODIFIED (&bio, dir_u);
            bio.unlock (dir_u); dir_u = NULL;
        }

        mark_inode_dirty (newdirc);
    }

    olddirc->in.i_version = cpu2le32 (++event);
    olddirc->in.i_ctime = olddirc->in.i_mtime = cpu2le32 (CURRENT_TIME);
    olddirc->in.i_flags = cpu2le32 (le2cpu32 (olddirc->in.i_flags) & ~EXT2_BTREE_FL);
    mark_inode_dirty (olddirc);

    /* update directory cache */
    d_del_dir (olddentry);
    (void) d_get_dir (newdirc, inode->inode, newname, strlen (newname));

    retval = E_OK;

end_rename:

    if (inode) rel_cookie (inode);

    if (old_u) bio.unlock (old_u);
    if (new_u) bio.unlock (new_u);
    if (dir_u) bio.unlock (dir_u);

    DEBUG (("Ext2-FS [%c]: e_rename: leave r = %li", DriveToLetter(olddir->dev), retval));
    return retval;
}

/* A DOS-compatible alias must still name the same case-sensitive entry
 * after legacy callers uppercase it. Never synthesize a distinct name. */
static BOOL ext2_short_name(const char *name)
{
    const char *p;

    if (!xfs_short_component(name))
        return FALSE;
    for (p = name; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            return FALSE;
    return TRUE;
}

static long _cdecl ext2_component_names(fcookie *parent, fcookie *child,
                                         const char *input, char *canonical, char *alias)
{
    UNUSED(parent);
    UNUSED(child);
    strcpy(canonical,input);
    if (ext2_short_name(input))
        strcpy(alias,input);
    else
        *alias = 0;
    return E_OK;
}

typedef struct {
    ULONG offset, version;
} EXT2_CURSOR;

static long _cdecl e_opendir(DIR *dir, int flags)
{
    const EXT2_CURSOR cursor = {0,0};

    REQUIRE_EXT2_MEDIA(&dir->fc);

    UNUSED(flags);
    memcpy(dir->fsstuff,&cursor,sizeof(cursor));
    return E_OK;
}

static long _cdecl e_readdir(DIR *dir, char *name, int capacity, fcookie *fc)
{
    COOKIE *c = (COOKIE *)dir->fc.index;
    SI *s = c->s;
    EXT2_CURSOR cursor;
    ULONG size = le2cpu32(c->in.i_size);
    ULONG blocksize = EXT2_BLOCK_SIZE(s);
    BOOL short_name = !!(dir->flags & TOS_SEARCH);
    int prefix = short_name ? 0 : sizeof(ULONG);

    REQUIRE_EXT2_MEDIA(&dir->fc);
    memcpy(&cursor,dir->fsstuff,sizeof(cursor));
    while (cursor.offset < size) {
        ULONG offset = cursor.offset & (blocksize - 1);
        ULONG start = cursor.offset - offset;
        UNIT *unit = ext2_read(c,start >> EXT2_BLOCK_SIZE_BITS(s),NULL);
        ext2_d2 *entry;
        ULONG index, next;
        COOKIE *child;
        long rc;
        char component[EXT2_NAME_LEN + 1];

        if (!unit)
            return EREAD;
        if (cursor.version != c->in.i_version) {
            ULONG pos = 0;
            while (pos < offset) {
                entry = (ext2_d2 *)(unit->data + pos);
                if (!ext2_check_dir_entry("readdir",c,entry,unit,pos))
                    return EREAD;
                pos += le2cpu16(entry->rec_len);
            }
            cursor.version = c->in.i_version;
            cursor.offset = start + pos;
            if (pos == blocksize)
                continue;
            offset = pos;
        }
        entry = (ext2_d2 *)(unit->data + offset);
        if (!ext2_check_dir_entry("readdir",c,entry,unit,offset))
            return EREAD;
        next = start + offset + le2cpu16(entry->rec_len);
        index = le2cpu32(entry->inode);
        if (!index) {
            cursor.offset = next;
            continue;
        }
        memcpy(component,entry->name,entry->name_len);
        component[entry->name_len] = 0;
        if (short_name && strcmp(component,".") && strcmp(component,"..") &&
            !ext2_short_name(component)) {
            cursor.offset = next;
            continue;
        }
        if (capacity <= prefix + entry->name_len)
            return EBADARG;
        rc = get_cookie(s,index,&child);
        if (rc < 0)
            return rc;
        if (prefix)
            memcpy(name,&index,sizeof(index));
        strcpy(name + prefix,component);
        *fc = dir->fc;
        fc->index = (long)child;
        cursor.offset = next;
        memcpy(dir->fsstuff,&cursor,sizeof(cursor));
        return E_OK;
    }
    memcpy(dir->fsstuff,&cursor,sizeof(cursor));
    return ENMFIL;
}

static long _cdecl e_rewinddir(DIR *dir)
{
    return e_opendir(dir,dir->flags);
}

static long _cdecl e_closedir(DIR *dir)
{
    UNUSED(dir);
    return E_OK;
}

static long _cdecl ext2_clone_dir(DIR *newdir, const DIR *source)
{
    memcpy(newdir->fsstuff,source->fsstuff,sizeof(EXT2_CURSOR));
    return E_OK;
}

static long _cdecl
e_pathconf (fcookie *dir, int which)
{
    REQUIRE_EXT2_MEDIA(dir);

    DEBUG (("Ext2-FS [%c]: e_pathconf (%i)", DriveToLetter(dir->dev), which));

    switch (which)
    {
        case DP_INQUIRE:    return DP_VOLNAMEMAX;
        case DP_IOPEN:      return UNLIMITED;
        case DP_MAXLINKS:   return EXT2_LINK_MAX;
        case DP_PATHMAX:    return UNLIMITED;
        case DP_NAMEMAX:    return EXT2_NAME_LEN;
        case DP_ATOMIC:     return EXT2_BLOCK_SIZE (((COOKIE *)dir->index)->s);
        case DP_TRUNC:      return DP_NOTRUNC;
        case DP_CASE:       return DP_CASESENS;
        case DP_MODEATTR:   return (DP_ATTRBITS | DP_MODEBITS
                        | DP_FT_DIR
                        | DP_FT_CHR
                        | DP_FT_BLK
                        | DP_FT_REG
                        | DP_FT_LNK
                        | DP_FT_SOCK
                        | DP_FT_FIFO
                    /*  | DP_FT_MEM */
                    );
        case DP_XATTRFIELDS:    return (DP_INDEX
                        | DP_DEV
                    /*  | DP_RDEV   */
                        | DP_NLINK
                        | DP_UID
                        | DP_GID
                        | DP_BLKSIZE
                        | DP_SIZE
                        | DP_NBLOCKS
                        | DP_ATIME
                        | DP_CTIME
                        | DP_MTIME
                    );
        case DP_VOLNAMEMAX: return 0;
    }

    DEBUG (("Ext2-FS: e_pathconf: leave failure"));
    return ENOSYS;
}

static long _cdecl
e_dfree (fcookie *dir, long *buffer)
{
    SI *s = ((COOKIE *)dir->index)->s;

    REQUIRE_EXT2_MEDIA(dir);

    DEBUG (("Ext2-FS [%c]: e_dfree", DriveToLetter(dir->dev)));

    buffer[0] = le2cpu32 (s->sbi.s_sb->s_free_blocks_count);
    buffer[1] = s->sbi.s_blocks_count;
    buffer[2] = EXT2_BLOCK_SIZE (s);
    buffer[3] = 1;

    /* correct free blocks count for non-privileged user */
    if (p_geteuid ())
    {
        long s_r_blocks_count = le2cpu32 (s->sbi.s_sb->s_r_blocks_count);

        if (buffer[0] > s_r_blocks_count)
            buffer[0] -= s_r_blocks_count;
    }

    return E_OK;
}

static long _cdecl e_wlabel(fcookie *dir, const char *name)
{
    SI *s = ((COOKIE *)dir->index)->s;
    size_t length = strlen(name);
    char *label;

    REQUIRE_EXT2_MEDIA(dir);
    label = s->sbi.s_sb->s_volume_name;

    if (s->s_flags & MS_RDONLY)
        return EROFS;
    if (length > sizeof(s->sbi.s_sb->s_volume_name))
        return ERANGE;
    memset(label,0,sizeof(s->sbi.s_sb->s_volume_name));
    memcpy(label,name,length);
    bio_MARK_MODIFIED(&bio,s->sbi.s_sb_unit);
    return E_OK;
}

static long _cdecl e_rlabel(fcookie *dir, char *name, int capacity)
{
    SI *s = ((COOKIE *)dir->index)->s;
    const char *label;
    size_t length = 0;

    REQUIRE_EXT2_MEDIA(dir);
    label = s->sbi.s_sb->s_volume_name;

    while (length < sizeof(s->sbi.s_sb->s_volume_name) && label[length])
        length++;

    if (capacity <= 0 || length >= (size_t)capacity)
        return ERANGE;
    memcpy(name,label,length);
    name[length] = 0;
    return E_OK;
}

static long _cdecl
e_symlink (fcookie *dir, const char *name, const char *to)
{
    COOKIE *dirc = (COOKIE *) dir->index;
    COOKIE *inode;
    UNIT *u = NULL;
    char *link;

    long namelen = strlen (name);
    long tolen = strlen (to);
    long err;


    REQUIRE_EXT2_MEDIA(dir);

    DEBUG (("Ext2-FS [%c]: e_symlink: enter (%s, %s)", DriveToLetter(dir->dev), name, to));

    if (dirc->s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_IMMUTABLE (dirc))
        return EACCES;

    if (ext2_search_entry (dirc, name, namelen))
        return EEXIST;

    if (!tolen || tolen >= EXT2_BLOCK_SIZE (dirc->s))
        return EACCES;

    inode = ext2_new_inode (dirc, EXT2_IFLNK, &err);
    if (!inode)
        return err;

    inode->in.i_mode = cpu2le16 (EXT2_IFLNK | S_IRWXUGO);

    if (tolen >= sizeof (inode->in.i_block))
    {
        DEBUG (("tolen = %ld, normal symlink", tolen));

        u = ext2_bread (inode, 0, &err);
        if (!u)
            goto out_no_entry;

        link = (char *)u->data;
    }
    else
    {
        DEBUG (("tolen = %ld, fast symlink", tolen));

        link = (char *) inode->in.i_block;
    }

    /* copy target name */
    {
        long i = 0;
        char c;

        while (i < EXT2_BLOCK_SIZE (inode->s) - 1 && (c = *to++))
            link [i++] = c;

        link [i] = 0;

        inode->in.i_size = cpu2le32 (i);
        mark_inode_dirty (inode);

        if (u) bio_MARK_MODIFIED (&bio, u);
    }

    /* add name to directory */
    {
        ext2_d2 *de;

        u = ext2_add_entry (dirc, name, namelen, &de, &err);
        if (!u)
        {
            err = EACCES;
            goto out_no_entry;
        }

        de->inode = cpu2le32 (inode->inode);

        if (EXT2_HAS_INCOMPAT_FEATURE (dirc->s, EXT2_FEATURE_INCOMPAT_FILETYPE))
            de->file_type = EXT2_FT_SYMLINK;

        dirc->in.i_version = cpu2le32 (++event);
        mark_inode_dirty (dirc);

        bio_MARK_MODIFIED (&bio, u);
    }

    /* update directory cache */
    (void) d_get_dir (dirc, inode->inode, name, strlen (name));

    err = E_OK;
    goto out;

out_no_entry:

    inode->in.i_links_count = cpu2le16 (le2cpu16 (inode->in.i_links_count) - 1);
    mark_inode_dirty (inode);

out:
    /* release the cookie */
    rel_cookie (inode);

    bio_SYNC_DRV (&bio, dirc->s->di);

    DEBUG (("Ext2-FS [%c]: e_symlink: leave (%li)", DriveToLetter(dir->dev), err));
    return err;
}

static long _cdecl e_readlink(fcookie *fc, char *buf, int capacity)
{
    COOKIE *inode = (COOKIE *)fc->index;
    SI *s = inode->s;
    ULONG size = le2cpu32(inode->in.i_size);
    ULONG ea_sectors = inode->in.i_file_acl ? EXT2_BLOCK_SIZE(s) >> 9 : 0;
    const char *target;

    REQUIRE_EXT2_MEDIA(fc);
    if (!EXT2_ISLNK(le2cpu16(inode->in.i_mode)))
        return EACCES;
    if (capacity <= 0 || size >= (ULONG)capacity)
        return ERANGE;
    if (le2cpu32(inode->in.i_blocks) <= ea_sectors) {
        if (size >= sizeof(inode->in.i_block))
            return EREAD;
        target = (const char *)inode->in.i_block;
    } else {
        UNIT *u;
        if (size >= EXT2_BLOCK_SIZE(s) || !(u = ext2_read(inode,0,NULL)))
            return EREAD;
        target = (const char *)u->data;
    }
    if (!size || memchr(target,0,size))
        return EREAD;
    memcpy(buf,target,size);
    buf[size] = 0;
    return E_OK;
}

static long _cdecl
e_hardlink (fcookie *fromdir, const char *fromname, fcookie *todir, const char *toname)
{
    COOKIE *fromdirc = (COOKIE *) fromdir->index;
    COOKIE *todirc = (COOKIE *) todir->index;
    COOKIE *inode;

    _DIR *dentry;

    ushort i_mode;
    long err;


    REQUIRE_EXT2_MEDIA(fromdir);

    DEBUG (("Ext2-FS [%c]: e_hardlink enter (%s -> %s)", DriveToLetter(fromdir->dev), fromname, toname));

    if (fromdirc->s->s_flags & MS_RDONLY)
        return EROFS;

    if (IS_IMMUTABLE (todirc))
        return EACCES;

    dentry = ext2_search_entry (fromdirc, fromname,  strlen (fromname));
    if (!dentry)
        return EACCES;

    err = get_cookie (fromdirc->s, dentry->inode, &inode);
    if (err)
        return err;

    i_mode = le2cpu16 (inode->in.i_mode);

    if (EXT2_ISDIR (i_mode))
    {
        err = EACCES;
        goto out;
    }

    if (IS_APPEND (inode) || IS_IMMUTABLE (inode))
    {
        err =  EACCES;
        goto out;
    }

    if (le2cpu16 (inode->in.i_links_count) >= EXT2_LINK_MAX)
    {
        err =  EMLINK;
        goto out;
    }

    /* add name to directory */
    {
        long tonamelen = strlen (toname);
        ext2_d2 *de;
        UNIT *u;

        if (ext2_search_entry (todirc, toname, tonamelen))
        {
            err = EEXIST;
            goto out;
        }

        u = ext2_add_entry (todirc, toname, tonamelen, &de, &err);
        if (!u)
            goto out;

        de->inode = cpu2le32 (inode->inode);
        if (EXT2_HAS_INCOMPAT_FEATURE (inode->s, EXT2_FEATURE_INCOMPAT_FILETYPE))
        {
            if (EXT2_ISREG (i_mode))
                de->file_type = EXT2_FT_REG_FILE;
            else if (EXT2_ISDIR (i_mode))
                de->file_type = EXT2_FT_DIR;
            else if (EXT2_ISLNK (i_mode))
                de->file_type = EXT2_FT_SYMLINK;
            else if (EXT2_ISCHR (i_mode))
                de->file_type = EXT2_FT_CHRDEV;
            else if (EXT2_ISBLK (i_mode))
                de->file_type = EXT2_FT_BLKDEV;
            else if (EXT2_ISFIFO (i_mode))
                de->file_type = EXT2_FT_FIFO;
            else if (EXT2_ISSOCK (i_mode))
                de->file_type = EXT2_FT_SOCK;
            else
                de->file_type = EXT2_FT_UNKNOWN;
        }

        bio_MARK_MODIFIED (&bio, u);
    }

    todirc->in.i_version = cpu2le32 (++event);
    mark_inode_dirty (todirc);

    inode->in.i_links_count = cpu2le16 (le2cpu16 (inode->in.i_links_count) + 1);
    inode->in.i_ctime = cpu2le32 (CURRENT_TIME);
    mark_inode_dirty (inode);

    err = E_OK;

out:
    /* release cookie */
    rel_cookie (inode);

    bio_SYNC_DRV (&bio, fromdirc->s->di);

    DEBUG (("Ext2-FS [%c]: e_hardlink: leave (%li)", DriveToLetter(fromdir->dev), err));
    return err;
}

static void ext2_retire(WORD dev)
{
    SI *s = super[dev];

    super[dev] = NULL;
    d_inv_dir(dev);
    ext2_release_volume(s);
    ext2_retire_cookies(s);
    xfs_invalidate_block_drive(ext2_mount(),dev);
    rel_cookie(s->root);
}

static long _cdecl e_dskchng(int drive, int force)
{
    long rc;

    if (drive < 0 || drive >= NUM_DRIVES || !super[drive])
        return E_OK;
    if (force)
        xfs_bio_media_lost(drive);
    rc = xfs_bio_check_media(drive);
    if (rc != E_CHNG)
        return rc;
    ext2_retire(drive);
    return 1;
}

LONG ext2_media_status(const fcookie *cookie)
{
    const COOKIE *c = (const COOKIE *)cookie->index;
    LONG rc;

    if (!c->s->di)
        return E_CHNG;
    rc = xfs_bio_check_media(c->dev);
    if (rc == E_CHNG)
        ext2_retire(c->dev);
    return rc;
}

static long _cdecl
e_release (fcookie *fc)
{
    register COOKIE *c = (COOKIE *) fc->index;

    DEBUG (("Ext2-FS [%c]: e_release: #%li : %li", DriveToLetter(fc->dev), c->inode, c->links));

    rel_cookie (c);

    return E_OK;
}

static long _cdecl
e_dupcookie (fcookie *dst, fcookie *src)
{
    REQUIRE_EXT2_MEDIA(src);

    ((COOKIE *) src->index)->links++;
    *dst = *src;

    return E_OK;
}

static long _cdecl e_sync(void)
{
    WORD drive;
    LONG rc = sync_cookies();
    if (rc < 0)
        return rc;
    for (drive = 0; drive < NUM_DRIVES; drive++)
        if (super[drive] && super[drive]->failed)
            return EWRITF;
    return E_OK;
}

LONG ext2_shutdown(void)
{
    WORD drive;
    LONG first = E_OK;

    for (drive = 0; drive < NUM_DRIVES; drive++) {
        SI *s = super[drive];
        LONG rc;
        if (!s || (s->s_flags & MS_RDONLY) || s->failed)
            continue;
        rc = xfs_bio_flush(drive);
        if (rc == E_OK) {
            s->sbi.s_sb->s_state = cpu2le16(EXT2_VALID_FS);
            s->sbi.s_sb->s_wtime = cpu2le32(CURRENT_TIME);
            rc = bio.write(s->sbi.s_sb_unit);
        }
        if (first == E_OK && rc < 0)
            first = rc;
    }
    return first;
}

static const struct ptos_xfs_extensions ext2_extensions = {
    .version = PTOS_XFS_EXT_VERSION,
    .size = sizeof(ext2_extensions),
    .clone_dir = ext2_clone_dir,
    .component_names = ext2_component_names,
    .backing_size = ext2_backing_size,
    .read_at = ext2_read_at,
    .ioctl_spec = ext2_ioctl_spec,
    .ioctl = ext2_ioctl,
    .flags = PTOS_XFS_DIR_INDEX | PTOS_XFS_UNSIGNED_DOS_FIELDS |
             PTOS_XFS_NATIVE_OPEN | PTOS_XFS_MINT_SHARE | PTOS_XFS_MODE_PERMISSIONS,
};

const struct ptos_xfs_mount *ext2_mount(void)
{
    static const struct ptos_xfs_mount mount = {&ext2_filesys,&ext2_extensions};
    return &mount;
}

BOOL ext2_partition(WORD drive)
{
    XFS_BIO_VOLUME volume;

    if (drive < 2 || xfs_bio_volume(drive,FALSE,&volume) < 0)
        return FALSE;
    return !memcmp(volume.id,"LNX",3) || !memcmp(volume.id,"\0D\x83",3);
}
