/*
 * Filename:     namei.c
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

#include "ext2_namei.h"
#include "ext2_inode.h"
#include "ext2_super.h"
# if 1
# define CACHE_DIR_HASHBITS (9)
# else
# define CACHE_DIR_HASHBITS (12)
# endif
# define CACHE_DIR_SIZE     (1UL << CACHE_DIR_HASHBITS)
# define CACHE_DIR_HASHMASK (CACHE_DIR_SIZE - 1)

typedef struct dir {
    struct dir *next;
    char *name;
    ushort namelen;
    ushort hash;
    ulong parent;
    ulong inode;
    ushort dev;
} _DIR;

static _DIR cache_dir [CACHE_DIR_SIZE];
static _DIR * dtable [CACHE_DIR_SIZE];

/* ?
 *  prevhash = (prevhash << 4) | (prevhash >> 28);
 *  return prevhash ^ TOUPPER (c);
 */

INLINE ulong
d_hash_hash (register const char *s)
{
    register ulong hash = 0;

    while (*s)
    {
        hash = ((hash << 5) - hash) + TOUPPER ((int)*s & 0xff);
        s++;
    }

    hash ^= (hash >> CACHE_DIR_HASHBITS) ^ (hash >> (CACHE_DIR_HASHBITS << 1));

    return hash & CACHE_DIR_HASHMASK;
}

INLINE long
d_hash_setup (_DIR *dentry, const char *name, long namelen)
{
    register ulong hash = 0;
    register char *s;

    dentry->namelen = namelen;
    dentry->name = s = kmalloc (namelen + 1);

    if (!s)
        return ENOMEM;

    while (namelen--)
    {
        *s = *name++;
        hash = ((hash << 5) - hash) + TOUPPER (*s);
        s++;
    }

    *s = '\0';

    hash ^= (hash >> CACHE_DIR_HASHBITS) ^ (hash >> (CACHE_DIR_HASHBITS << 1));

    dentry->hash = (hash & CACHE_DIR_HASHMASK);

    DEBUG (("Ext2-FS: %s, %i, %i", dentry->name, dentry->namelen, dentry->hash));
    return E_OK;
}

INLINE _DIR *
d_hash_lookup (register const char *s, register ulong parent, register ushort dev)
{
    register _DIR *dentry;

    for (dentry = dtable [d_hash_hash (s)]; dentry != NULL; dentry = dentry->next)
    {
        if ((dentry->dev == dev)
            && (dentry->parent == parent)
            && (strcmp (dentry->name, s) == 0))
        {
            DEBUG (("d_hash_lookup: match (s = %s, dentry->name = %s)!", s, dentry->name));
            return dentry;
        }
    }

    DEBUG (("d_hash_lookup: fail (%li, %s fail)!", d_hash_hash (s), s));
    return NULL;
}

INLINE void
d_hash_install (register _DIR *dentry)
{
    register const ulong hashval = dentry->hash;

    DEBUG (("c_hash_install: %i, %s", dentry->hash, dentry->name));

    dentry->next = dtable [hashval];
    dtable [hashval] = dentry;
}

INLINE void
d_hash_remove  (register _DIR *dentry)
{
    register const ulong hashval = dentry->hash;
    register _DIR **temp = & dtable [hashval];
    register long flag = 1;

    while (*temp)
    {
        if (*temp == dentry)
        {
            *temp = dentry->next;
            flag = 0;
            break;
        }
        temp = &(*temp)->next;
    }

    if (flag)
    {
        ALERT (("Ext2-FS: remove from hashtable fail in: d_hash_remove (addr = %p, %s)", dentry, dentry->name));
    }
}

static void d_del_dir(_DIR *dentry)
{
    if (dentry->name) {
        d_hash_remove(dentry);
        kfree(dentry->name,dentry->namelen + 1);
        dentry->name = NULL;
    }
}

void d_forget(COOKIE *dir, const char *name)
{
    _DIR *entry = d_hash_lookup(name,dir->inode,dir->dev);

    if (entry)
        d_del_dir(entry);
}

void d_get_dir(COOKIE *dir, ulong inode, const char *name, long namelen)
{
    static unsigned count;
    _DIR *entry = &cache_dir[count++ & CACHE_DIR_HASHMASK];

    d_del_dir(entry);
    if (d_hash_setup(entry,name,namelen))
        return;
    entry->parent = dir->inode;
    entry->inode = inode;
    entry->dev = dir->dev;
    d_hash_install(entry);
}

void
d_inv_dir (ushort dev)
{
    register long i;

    for (i = 0; i < CACHE_DIR_SIZE; i++)
    {
        _DIR *dentry;

        dentry = &(cache_dir [i]);
        if (dentry->dev == dev)
        {
            if (dentry->name)
                d_del_dir (dentry);
        }
    }
}

long ext2_check_dir_entry(const char *caller, COOKIE *dir, ext2_d2 *entry, UNIT *unit, ulong offset)
{
    size_t position = (UBYTE *)entry - unit->data;
    unsigned length;

    UNUSED(caller);
    UNUSED(offset);
    if (position > unit->size || unit->size - position < 8)
        return FALSE;
    length = le2cpu16(entry->rec_len);
    if (length < 8 || (length & 3) || length > unit->size - position ||
        length < EXT2_DIR_REC_LEN(entry->name_len))
        return FALSE;
    if (!entry->inode)
        return TRUE;
    return entry->name_len && !memchr(entry->name,0,entry->name_len) &&
           !memchr(entry->name,'/',entry->name_len) &&
           (!dir || le2cpu32(entry->inode) <= dir->s->sbi.s_inodes_count);
}

static BOOL ext2_match(long length, const char *name, const ext2_d2 *entry)
{
    return entry->inode && length == entry->name_len && !memcmp(name,entry->name,length);
}

long ext2_find_entry(COOKIE *dir, const char *name, long namelen, UNIT **unit, ext2_d2 **result)
{
    SI *s = dir->s;
    ULONG blocksize = EXT2_BLOCK_SIZE(s), size = le2cpu32(dir->in.i_size);
    ULONG block;

    if (!EXT2_ISDIR(le2cpu16(dir->in.i_mode)))
        return ENOTDIR;
    if (namelen > EXT2_NAME_LEN)
        return ENAMETOOLONG;
    if (namelen <= 0)
        return EINVAL;
    if (!size || size % blocksize)
        return EREAD;
    for (block = 0; block < size / blocksize; block++) {
        long rc;
        UNIT *u = ext2_read(dir,block,&rc);
        ULONG offset;

        if (!u)
            return rc < 0 ? rc : EREAD;
        for (offset = 0; offset < blocksize; ) {
            ext2_d2 *entry = (ext2_d2 *)(u->data + offset);
            if (!ext2_check_dir_entry("lookup",dir,entry,u,offset))
                return EREAD;
            if (ext2_match(namelen,name,entry)) {
                *unit = u;
                *result = entry;
                return E_OK;
            }
            offset += le2cpu16(entry->rec_len);
        }
    }
    return ENOENT;
}

long ext2_search_entry(COOKIE *dir, const char *name, long namelen, ULONG *inode)
{
    const _DIR *cached = d_hash_lookup(name,dir->inode,dir->dev);
    ext2_d2 *entry;
    UNIT *unit;
    long rc;

    if (cached) {
        *inode = cached->inode;
        return E_OK;
    }
    rc = ext2_find_entry(dir,name,namelen,&unit,&entry);
    if (rc < 0)
        return rc;
    *inode = le2cpu32(entry->inode);
    d_get_dir(dir,*inode,entry->name,entry->name_len);
    return E_OK;
}

/*
 *  ext2_add_entry()
 *
 * Adds a file entry after the caller has confirmed the name is absent.
 * Returns NULL and sets *err on failure.
 *
 * NOTE!! The inode part of 'de' is left at 0 - which means you
 * may not sleep between calling this and putting something into
 * the entry, as someone else might have used it while you slept.
 */
UNIT *
ext2_add_entry (COOKIE *dir, const char *name, long namelen, ext2_d2 **res_dir, long *err)
{
    SI *s;
    UNIT *u;
    ext2_d2 *de, *de1;

    ULONG blocksize, offset;
    ushort rec_len;

    *res_dir = NULL;

    if (!dir || !dir->in.i_links_count)
    {
        *err = EINVAL;
        return NULL;
    }

    s = dir->s;
    blocksize = EXT2_BLOCK_SIZE(s);

    if (namelen > EXT2_NAME_LEN)
    {
        *err = ENAMETOOLONG;
        return NULL;
    }

    if (!namelen)
    {
        *err = EACCES;
        return NULL;
    }

    /* Is this a busy deleted directory?
     * Can't create new files if so
     */
    if (!dir->in.i_size)
    {
        *err = ENOENT;
        return NULL;
    }

    u = ext2_read (dir, 0, err);
    if (!u)
    {
        if (*err == E_OK)
            *err = EREAD;
        return NULL;
    }

    rec_len = EXT2_DIR_REC_LEN (namelen);
    offset = 0;
    de = (ext2_d2 *) u->data;

    while (1)
    {
        if ((UBYTE *)de == u->data + blocksize)
        {
            ULONG block = offset >> EXT2_BLOCK_SIZE_BITS(s);

            if (offset >= le2cpu32(dir->in.i_size))
            {
                if (offset > INT32_MAX - blocksize) {
                    *err = EFBIG;
                    return NULL;
                }
                u = ext2_bread(dir,block,err);
                if (!u)
                    return NULL;
                de = (ext2_d2 *) u->data;
                de->inode = 0;
                de->rec_len = cpu2le16(blocksize);
                dir->in.i_size = cpu2le32(offset + blocksize);
                dir->in.i_flags = cpu2le32 (le2cpu32 (dir->in.i_flags) & ~EXT2_BTREE_FL);
                mark_inode_dirty (dir);
            }
            else
            {
                u = ext2_read(dir,block,err);
                if (!u) {
                    if (*err == E_OK)
                        *err = EREAD;
                    return NULL;
                }
                de = (ext2_d2 *) u->data;
            }
        }

        if (!ext2_check_dir_entry ("ext2_add_entry", dir, de, u, offset))
        {
            *err = EREAD;
            return NULL;
        }

        if (ext2_match (namelen, name, de))
        {
            *err = EEXIST;
            return NULL;
        }

        if ((de->inode == 0 && le2cpu16 (de->rec_len) >= rec_len)
            || (le2cpu16 (de->rec_len) >= EXT2_DIR_REC_LEN (de->name_len) + rec_len))
        {
            offset += le2cpu16 (de->rec_len);
            if (de->inode)
            {
                de1 = (ext2_d2 *) ((char *) de + EXT2_DIR_REC_LEN (de->name_len));
                de1->rec_len = cpu2le16 (le2cpu16 (de->rec_len) - EXT2_DIR_REC_LEN (de->name_len));
                de->rec_len = cpu2le16 (EXT2_DIR_REC_LEN (de->name_len));
                de = de1;
            }

            de->inode = 0;
            de->name_len = namelen;
            de->file_type = 0;
            memcpy (de->name, name, namelen);

            dir->in.i_mtime = dir->in.i_ctime = cpu2le32 (CURRENT_TIME);
            dir->in.i_flags = cpu2le32 (le2cpu32 (dir->in.i_flags) & ~EXT2_BTREE_FL);
            dir->in.i_version = cpu2le32 (++event);
            mark_inode_dirty (dir);

            bio_MARK_MODIFIED (&bio, u);


            *res_dir = de;
            *err = E_OK;

            return u;
        }

        offset += le2cpu16 (de->rec_len);
        de = (ext2_d2 *) ((char *) de + le2cpu16 (de->rec_len));
    }

    /* never reached */
    return NULL;
}

/*
 * ext2_delete_entry deletes a directory entry by merging it with the
 * previous entry
 */
long
ext2_delete_entry (ext2_d2 *dir, UNIT *u)
{
    ext2_d2 *de = (ext2_d2 *) u->data;
    ext2_d2 *pde = NULL;
    long i = 0;

    while (i < u->size)
    {
        if (!ext2_check_dir_entry ("ext2_delete_entry", NULL, de, u, i))
            return EIO;

        if (de == dir)
        {
            if (pde)
                pde->rec_len =
                    cpu2le16 (le2cpu16 (pde->rec_len) +
                        le2cpu16 (dir->rec_len));

            dir->inode = 0;

            bio_MARK_MODIFIED (&bio, u);
            return 0;
        }

        i += le2cpu16 (de->rec_len);
        pde = de;
        de = (ext2_d2 *) ((char *) de + le2cpu16 (de->rec_len));
    }

    return ENOENT;
}
