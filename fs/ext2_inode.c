/*
 * Filename:     inode.c
 * Project:      ext2 file system driver for MiNT
 *
 * Note:         Please send suggestions, patches or bug reports to
 *               he MiNT mailing list <freemint-discuss@lists.sourceforge.net>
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

#include "ext2_inode.h"
#include "ext2_balloc.h"
#include "ext2_ialloc.h"
#include "ext2_super.h"
#include "ext2_truncate.h"
# if 1
# define COOKIE_HASHBITS    (8)
# else
# define COOKIE_HASHBITS    (12)
# endif
# define COOKIE_SIZE        (1UL << COOKIE_HASHBITS)
# define COOKIE_HASHMASK    (COOKIE_SIZE - 1)

static COOKIE cookies [COOKIE_SIZE];
static COOKIE *ctable [COOKIE_SIZE];

INLINE ulong
cookie_hash (register const ulong n)
{
    register ulong hash;

    hash  = n;
    hash ^= (hash >> COOKIE_HASHBITS) ^ (hash >> (COOKIE_HASHBITS << 1));

    return hash & COOKIE_HASHMASK;
}

INLINE COOKIE *
cookie_lookup (register const ulong inode, register const SI *s)
{
    register const ulong hashval = cookie_hash (inode);
    register COOKIE *c;

    for (c = ctable [hashval]; c != NULL; c = c->next)
    {
        if ((c->s == s) && (c->inode == inode))
        {
            DEBUG (("cookie_lookup: match (%li, #%li)!", hashval, inode));
            return c;
        }
    }

    DEBUG (("cookie_lookup: fail (%li, #%li)!", hashval, inode));
    return NULL;
}

void
cookie_install (register COOKIE *c)
{
    register const ulong hashval = cookie_hash (c->inode);

    DEBUG (("cookie_install: %li, inode = %li", hashval, c->inode));

    c->next = ctable [hashval];
    ctable [hashval] = c;
}

INLINE void
cookie_remove (register COOKIE *c)
{
    register const ulong hashval = cookie_hash (c->inode);
    register COOKIE **temp = & ctable [hashval];
    register long flag = 1;

    while (*temp)
    {
        if (*temp == c)
        {
            *temp = c->next;
            flag = 0;
            break;
        }
        temp = &(*temp)->next;
    }

    if (flag)
    {
        ALERT (("Ext2-FS: remove from hashtable fail in: cookie_remove (addr = %p, %lu)", c, c->inode));
    }
}

COOKIE *
get_new_cookie (void)
{
    register long i;

    for (i = 0; i < COOKIE_SIZE; i++)
    {
        static long count = 0;
        register COOKIE *c;

        count++;
        if (count == COOKIE_SIZE) count = 0;

        c = &(cookies [count]);
        if (!c->links)
        {
            if (c->inode)
            {
                register long r;

                r = SYNC_COOKIE (c);
                if (r)
                {
                    ALERT (("Ext2-FS: failed to update inode #%li (r = %li)", c->inode, r));
                    continue;
                }

                del_cookie (c);
            }

            bzero (c, sizeof (*c));

            c->links = 1;
            return c;
        }
    }

    ALERT (("Ext2-FS: get_new_cookie: no free COOKIE found"));

    return NULL;
}

COOKIE *
new_cookie (const ulong inode)
{
    COOKIE *c;

    c = get_new_cookie ();
    if (c)
    {
        c->inode = inode;

        cookie_install (c);
    }

    return c;
}

void
del_cookie (COOKIE *c)
{
    if (c->inode)
    {
        if (c->dirty)
            ALERT (("Ext2-FS [%c]: del_cookie: Inode #%li not written back!", DriveToLetter(c->dev), c->inode));

        cookie_remove (c);
    }

    if (c->open)
    {
        DEBUG (("Ext2-FS [%c]: open FILEPTR detect in: del_cookie #%li", DriveToLetter(c->dev), c->inode));
        c->open = NULL;
    }
    c->links = 0;
    c->inode = 0;
    c->dirty = 0;

}

void ext2_retire_cookies(SI *s)
{
    unsigned i;

    for (i = 0; i < COOKIE_SIZE; i++) {
        COOKIE *c = &cookies[i];
        if (c->inode && c->s == s) {
            c->dirty = 0;
            if (c->links)
                s->retired_cookies++;
            else
                del_cookie(c);
        }
    }
}

UNIT *ext2_inode_block(SI *s, ULONG number, ULONG *offset)
{
    const ext2_si *info = &s->sbi;
    ULONG group, address, block;
    const ext2_gd *desc;

    if ((!number || (number < info->s_first_ino && number != EXT2_ROOT_INO)) ||
        number > info->s_inodes_count)
        return NULL;
    group = (number - 1) / info->s_inodes_per_group;
    address = (number - 1) % info->s_inodes_per_group * info->s_inode_size;
    desc = ext2_get_group_desc(s,group,NULL);
    if (!desc)
        return NULL;
    block = le2cpu32(desc->bg_inode_table) + (address >> info->s_blocksize_bits);
    *offset = address & info->s_blocksize_mask;
    return bio.read(s->di,block,info->s_blocksize);
}

void ext2_load_inode_policy(COOKIE *inode)
{
    ULONG flags = le2cpu32(inode->in.i_flags);

    if (flags & EXT2_SYNC_FL)
        inode->i_flags |= MS_SYNCHRONOUS;
    if (flags & EXT2_APPEND_FL)
        inode->i_flags |= S_APPEND;
    if (flags & EXT2_IMMUTABLE_FL)
        inode->i_flags |= S_IMMUTABLE;
    if (flags & EXT2_NOATIME_FL)
        inode->i_flags |= MS_NOATIME;
}

long get_cookie(SI *s, long number, COOKIE **out)
{
    COOKIE *c = cookie_lookup(number,s);
    UNIT *u;
    ULONG offset;

    if (c) {
        c->links++;
        *out = c;
        return E_OK;
    }
    c = new_cookie(number);
    if (!c)
        return ENOMEM;
    c->s = s;
    u = ext2_inode_block(s,number,&offset);
    if (!u) {
        del_cookie(c);
        return EREAD;
    }
    memcpy(&c->in,u->data + offset,sizeof(c->in));
    if (!c->in.i_links_count || !c->in.i_mode ||
        (EXT2_ISDIR(le2cpu16(c->in.i_mode)) && (le2cpu32(c->in.i_size) > INT32_MAX ||
         (le2cpu32(c->in.i_size) & EXT2_BLOCK_SIZE_MASK(s))))) {
        del_cookie(c);
        return EREAD;
    }
    c->dev = s->dev;
    c->rdev = s->rdev;
    c->i_block_group = (number - 1) / EXT2_INODES_PER_GROUP(s);
    ext2_load_inode_policy(c);
    *out = c;
    return E_OK;
}

long put_cookie(COOKIE *c)
{
    ULONG offset;
    UNIT *u = ext2_inode_block(c->s,c->inode,&offset);

    if (!u)
        return EREAD;
    memcpy(u->data + offset,&c->in,sizeof(c->in));
    bio_MARK_MODIFIED(&bio,u);
    return E_OK;
}

void rel_cookie(COOKIE *c)
{
    SI *s = c->s;

    if (!c->links || --c->links)
        return;
    if (!s->di) {
        del_cookie(c);
        if (!--s->retired_cookies)
            kfree(s,sizeof(*s));
        return;
    }
    if (!c->in.i_links_count && !c->open && s->di->valid && !(s->s_flags & MS_RDONLY))
        ext2_delete_inode(c);
}

LONG ext2_sync_inode(COOKIE *inode)
{
    LONG rc;

    if (!(inode->i_flags & MS_SYNCHRONOUS))
        return E_OK;
    rc = SYNC_COOKIE(inode);
    return rc < 0 ? rc : xfs_bio_flush(inode->dev);
}

void ext2_clear_regular_setid(COOKIE *inode)
{
    unsigned mode = le2cpu16(inode->in.i_mode);

    if (EXT2_ISREG(mode) && (mode & (S_ISUID | S_ISGID))) {
        inode->in.i_mode = cpu2le16(mode & ~(S_ISUID | S_ISGID));
        mark_inode_dirty(inode);
    }
}

static LONG sync_volume_cookies(const SI *s)
{
    LONG first = E_OK;
    unsigned i;

    for (i = 0; i < COOKIE_SIZE; i++) {
        COOKIE *c = &cookies[i];
        if (c->inode && c->dirty && c->s->di && (!s || c->s == s)) {
            LONG rc = c->s->di->valid ? SYNC_COOKIE(c) : E_CHNG;
            if (first == E_OK && rc < 0)
                first = rc;
        }
    }
    return first;
}

LONG sync_cookies(void)
{
    return sync_volume_cookies(NULL);
}

LONG ext2_sync_volume(SI *s)
{
    LONG rc = sync_volume_cookies(s);

    if (rc < 0)
        return rc;
    if (!s->di || !s->di->valid)
        return E_CHNG;
    if (s->failed)
        return EWRITF;
    return xfs_bio_flush(s->dev);
}

BOOL ext2_has_unlinked_inodes(const SI *s)
{
    unsigned i;

    for (i = 0; i < COOKIE_SIZE; i++) {
        const COOKIE *c = &cookies[i];

        if (c->inode && c->s == s && !c->in.i_links_count)
            return TRUE;
    }
    return FALSE;
}

/* Free the classic one-block xattr area or drop its sharing reference. */
static LONG ext2_drop_xattr(COOKIE *inode)
{
    SI *s = inode->s;
    ULONG block = le2cpu32(inode->in.i_file_acl);
    ULONG sectors = EXT2_BLOCK_SIZE(s) >> 9;
    ULONG owned = le2cpu32(inode->in.i_blocks);
    ULONG references;
    UNIT *u;
    __u32 *header;

    if (!block)
        return E_OK;
    if (owned < sectors || !ext2_data_block(s,block))
        return EREAD;
    u = bio.read(s->di,block,EXT2_BLOCK_SIZE(s));
    if (!u)
        return EREAD;
    header = (__u32 *)u->data;
    references = le2cpu32(header[1]);
    if (le2cpu32(header[0]) != 0xea020000UL || !references || le2cpu32(header[2]) != 1)
        return EREAD;
    if (references == 1) {
        LONG rc = ext2_free_block(inode,block);
        if (rc < 0)
            return rc;
    } else {
        header[1] = cpu2le32(references - 1);
        bio_MARK_MODIFIED(&bio,u);
    }
    inode->in.i_file_acl = 0;
    inode->in.i_blocks = cpu2le32(owned - sectors);
    mark_inode_dirty(inode);
    return E_OK;
}

void
ext2_delete_inode (COOKIE *inode)
{
    if (inode->inode == EXT2_ACL_IDX_INO
        || inode->inode == EXT2_ACL_DATA_INO)
    {
        return;
    }

    inode->in.i_dtime = cpu2le32 (CURRENT_TIME);
    mark_inode_dirty (inode);

    if (inode->in.i_blocks &&
        (EXT2_ISREG(le2cpu16(inode->in.i_mode)) || EXT2_ISDIR(le2cpu16(inode->in.i_mode)) ||
         EXT2_ISLNK(le2cpu16(inode->in.i_mode))) && ext2_truncate(inode,0) < 0) {
        inode->s->failed = TRUE;
        return;
    }

    if (ext2_drop_xattr(inode) < 0 || ext2_free_inode(inode) < 0)
        inode->s->failed = TRUE;
}


/* Return the inode slot and, for indirect blocks, the indices walked from
 * the outermost table to the leaf. Ext2 pointers always occupy four bytes. */
static unsigned ext2_block_path(const SI *s, ULONG block, unsigned path[4])
{
    ULONG count = EXT2_ADDR_PER_BLOCK(s);
    unsigned bits = EXT2_ADDR_PER_BLOCK_BITS(s), depth, i;

    if (block < EXT2_NDIR_BLOCKS) {
        path[0] = block;
        return 1;
    }
    block -= EXT2_NDIR_BLOCKS;
    for (depth = 1; depth <= 3; depth++) {
        ULONG span = 1UL << (depth * bits);
        if (block < span) {
            path[0] = EXT2_NDIR_BLOCKS + depth - 1;
            for (i = 1; i <= depth; i++)
                path[i] = (block >> ((depth - i) * bits)) & (count - 1);
            return depth + 1;
        }
        block -= span;
    }
    return 0;
}

UNIT *ext2_read(COOKIE *inode, long block, long *error)
{
    SI *s = inode->s;
    unsigned path[4], depth = ext2_block_path(s,block,path), i;
    UNIT *u = NULL;
    const __u32 *entries = inode->in.i_block;
    long rc = EREAD;

    if (depth) {
        for (i = 0; i < depth; i++) {
            ULONG number = le2cpu32(entries[path[i]]);
            if (!number) {
                u = NULL;
                break;
            }
            if (!ext2_data_block(s,number) || !(u = bio.read(s->di,number,EXT2_BLOCK_SIZE(s)))) {
                u = NULL;
                goto out;
            }
            entries = (const __u32 *)u->data;
        }
        rc = E_OK;
    }
out:
    if (error)
        *error = rc;
    return u;
}

UNIT *ext2_bread(COOKIE *inode, long block, long *error)
{
    SI *s = inode->s;
    unsigned path[4], depth = ext2_block_path(s,block,path), i;
    UNIT *held[4] = {NULL,NULL,NULL,NULL}, *result = NULL;
    __u32 *allocated[4] = {NULL,NULL,NULL,NULL};
    __u32 *entries = inode->in.i_block;
    ULONG blocksize = EXT2_BLOCK_SIZE(s), sectors = blocksize >> 9;
    ULONG goal = inode->i_next_alloc_goal;

    *error = EFBIG;
    if (!depth)
        return NULL;
    if (goal && goal < s->sbi.s_blocks_count - 1)
        goal++;
    for (i = 0; i < depth; i++) {
        __u32 *slot = &entries[path[i]];
        ULONG number = le2cpu32(*slot);
        UNIT *u;

        *error = EREAD;
        if (number) {
            if (!ext2_data_block(s,number) || !(u = bio.read(s->di,number,blocksize)))
                goto rollback;
        } else {
            long fresh = ext2_new_block(inode,goal,error);
            if (!fresh)
                goto rollback;
            number = fresh;
            u = bio.getunit(s->di,number,blocksize);
            if (!u) {
                if (ext2_free_block(inode,number) < 0)
                    s->failed = TRUE;
                *error = EREAD;
                goto rollback;
            }
            memset(u->data,0,blocksize);
            bio_MARK_MODIFIED(&bio,u);
            *slot = cpu2le32(number);
            allocated[i] = slot;
            if (i)
                bio_MARK_MODIFIED(&bio,held[i - 1]);
            inode->in.i_blocks = cpu2le32(le2cpu32(inode->in.i_blocks) + sectors);
            mark_inode_dirty(inode);
            goal = number + 1;
        }
        if (i + 1 == depth) {
            inode->i_next_alloc_goal = number;
            result = u;
            *error = E_OK;
        } else {
            bio.lock(u);
            held[i] = u;
            entries = (__u32 *)u->data;
        }
    }
    for (i = 0; i + 1 < depth; i++)
        bio.unlock(held[i]);
    return result;

rollback:
    while (i) {
        i--;
        if (allocated[i]) {
            if (ext2_free_block(inode,le2cpu32(*allocated[i])) < 0) {
                s->failed = TRUE;
                break;
            }
            *allocated[i] = 0;
            if (i)
                bio_MARK_MODIFIED(&bio,held[i - 1]);
            mark_inode_dirty(inode);
            inode->in.i_blocks = cpu2le32(le2cpu32(inode->in.i_blocks) - sectors);
        }
    }
    for (i = 0; i < depth && held[i]; i++)
        bio.unlock(held[i]);
    return NULL;
}
