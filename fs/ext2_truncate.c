/*
 * Filename:     truncate.c
 * Project:      ext2 file system driver for MiNT
 *
 * Note:         Please send suggestions, patches or bug reports to
 *               the MiNT mailing list <freemint-discuss@lists.sourceforge.net>
 *
 * Copying:      Copyright 1999 Frank Naumann (fnaumann@freemint.de)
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

#include "ext2_truncate.h"
#include "ext2_inode.h"
#include "ext2_balloc.h"
#include "ext2_super.h"

/* Visit only populated branches. The parent stays pinned while BIO loads
 * child tables and allocation bitmaps. Holes can appear at any depth. */
static LONG truncate_branch(COOKIE *inode, __u32 *slot, UNIT *parent,
                            unsigned depth, ULONG keep)
{
    SI *s = inode->s;
    ULONG block = le2cpu32(*slot), count = EXT2_ADDR_PER_BLOCK(s);
    ULONG span = 1UL << (depth * EXT2_ADDR_PER_BLOCK_BITS(s));
    ULONG sectors = EXT2_BLOCK_SIZE(s) >> 9;
    LONG rc;

    if (!block || keep >= span)
        return E_OK;
    if (!ext2_data_block(s,block))
        return EREAD;
    if (depth) {
        UNIT *table = bio.read(s->di,block,EXT2_BLOCK_SIZE(s));
        __u32 *entries;
        ULONG i, child_span = span / count;
        BOOL used = FALSE;

        if (!table || table == parent)
            return EREAD;
        bio.lock(table);
        entries = (__u32 *)table->data;
        for (i = keep / child_span; i < count; i++) {
            ULONG child_start = i * child_span;
            rc = truncate_branch(inode,&entries[i],table,depth - 1,
                                 keep > child_start ? keep - child_start : 0);
            if (rc < 0) {
                bio.unlock(table);
                return rc;
            }
        }
        for (i = 0; i < count && !used; i++)
            used = entries[i] != 0;
        bio.unlock(table);
        if (used)
            return E_OK;
    }
    if (le2cpu32(inode->in.i_blocks) < sectors)
        return EREAD;
    rc = ext2_free_block(inode,block);
    if (rc < 0)
        return rc;
    *slot = 0;
    if (parent)
        bio_MARK_MODIFIED(&bio,parent);
    inode->in.i_blocks = cpu2le32(le2cpu32(inode->in.i_blocks) - sectors);
    mark_inode_dirty(inode);
    return E_OK;
}

LONG ext2_truncate(COOKIE *inode, ULONG size)
{
    SI *s = inode->s;
    ULONG blocksize = EXT2_BLOCK_SIZE(s), base = 0;
    ULONG keep = (size >> EXT2_BLOCK_SIZE_BITS(s)) + !!(size & (blocksize - 1));
    ULONG partial = size & (blocksize - 1);
    unsigned mode = le2cpu16(inode->in.i_mode), i;
    LONG rc;

    if (!EXT2_ISREG(mode) && !EXT2_ISDIR(mode) && !EXT2_ISLNK(mode))
        return EACCES;
    if (EXT2_ISREG(mode) && size != le2cpu32(inode->in.i_size))
        ext2_note_content_change(inode);
    if (p_geteuid())
        ext2_clear_regular_setid(inode);
    if (EXT2_ISLNK(mode) && le2cpu32(inode->in.i_size) < sizeof(inode->in.i_block) &&
        le2cpu32(inode->in.i_blocks) <= (inode->in.i_file_acl ? blocksize >> 9 : 0)) {
        memset(inode->in.i_block,0,sizeof(inode->in.i_block));
    } else {
        for (i = 0; i < EXT2_N_BLOCKS; i++) {
            unsigned depth = i < EXT2_NDIR_BLOCKS ? 0 : i - EXT2_NDIR_BLOCKS + 1;
            rc = truncate_branch(inode,&inode->in.i_block[i],NULL,depth,keep > base ? keep - base : 0);
            if (rc < 0) {
                s->failed = TRUE;
                return rc;
            }
            base += 1UL << (depth * EXT2_ADDR_PER_BLOCK_BITS(s));
        }
        if (partial) {
            long read_error = E_OK;
            UNIT *u = ext2_read(inode,keep - 1,&read_error);
            if (read_error < 0) {
                s->failed = TRUE;
                return read_error;
            }
            if (u) {
                memset(u->data + partial,0,blocksize - partial);
                bio_MARK_MODIFIED(&bio,u);
            }
        }
    }
    inode->in.i_size = cpu2le32(size);
    inode->in.i_mtime = inode->in.i_ctime = cpu2le32(CURRENT_TIME);
    mark_inode_dirty(inode);
    return ext2_sync_inode(inode);
}
