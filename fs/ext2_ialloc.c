/*
 * Filename:     ialloc.c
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

/*
 * ialloc.c contains the inodes allocation and deallocation routines
 */

#include "ext2_ialloc.h"
#include "ext2_bitmap.h"
#include "ext2_inode.h"
#include "ext2_super.h"

LONG ext2_free_inode(COOKIE *inode)
{
    SI *s = inode->s;
    ext2_si *info = &s->sbi;
    ULONG number = inode->inode, group, bit;
    UNIT *metadata, *bitmap;
    ext2_gd *desc;
    LONG rc;

    if (inode->links || inode->in.i_links_count || number < EXT2_FIRST_INO(s) ||
        number > info->s_inodes_count)
        return EREAD;
    rc = SYNC_COOKIE(inode);
    if (rc < 0)
        return rc;
    group = (number - 1) / info->s_inodes_per_group;
    bit = (number - 1) % info->s_inodes_per_group;
    desc = ext2_get_group_desc(s,group,&metadata);
    if (!desc)
        return EREAD;
    bitmap = bio.read(s->di,le2cpu32(desc->bg_inode_bitmap),info->s_blocksize);
    if (!bitmap || !ext2_clear_bit(bit,bitmap->data)) {
        bio.unlock(metadata);
        return EREAD;
    }
    desc->bg_free_inodes_count = cpu2le16(le2cpu16(desc->bg_free_inodes_count) + 1);
    if (EXT2_ISDIR(le2cpu16(inode->in.i_mode)))
        desc->bg_used_dirs_count = cpu2le16(le2cpu16(desc->bg_used_dirs_count) - 1);
    info->s_sb->s_free_inodes_count = cpu2le32(le2cpu32(info->s_sb->s_free_inodes_count) + 1);
    bio_MARK_MODIFIED(&bio,bitmap);
    bio_MARK_MODIFIED(&bio,metadata);
    bio_MARK_MODIFIED(&bio,info->s_sb_unit);
    bio.unlock(metadata);
    del_cookie(inode);
    return E_OK;
}

static long directory_group(SI *s, ULONG preferred)
{
    ULONG group, best = preferred, blocks = 0;

    for (group = 0; group < s->sbi.s_groups_count; group++) {
        const ext2_gd *desc = ext2_get_group_desc(s,group,NULL);
        ULONG free;

        if (!desc)
            return EREAD;
        free = le2cpu16(desc->bg_free_blocks_count);
        if (free > blocks && le2cpu16(desc->bg_free_inodes_count)) {
            best = group;
            blocks = free;
        }
    }
    return best;
}

COOKIE *ext2_new_inode(COOKIE *dir, long mode, long *error)
{
    SI *s = dir->s;
    ext2_si *info = &s->sbi;
    COOKIE *inode = get_new_cookie();
    ULONG free = le2cpu32(info->s_sb->s_free_inodes_count);
    ULONG group = dir->i_block_group, visited;
    ULONG inherited_flags = EXT2_NODUMP_FL | EXT2_NOATIME_FL;
    unsigned parent_mode = le2cpu16(dir->in.i_mode);

    *error = ENOMEM;
    if (!inode)
        return NULL;
    *error = ENOSPC;
    if (!free || !dir->in.i_links_count)
        goto fail;
    if (EXT2_ISREG(mode) || EXT2_ISDIR(mode))
        inherited_flags |= EXT2_SYNC_FL;
    if (EXT2_ISDIR(mode)) {
        long preferred = directory_group(s,group);

        if (preferred < 0) {
            *error = preferred;
            goto fail;
        }
        group = preferred;
        inherited_flags |= EXT2_DIRSYNC_FL;
    }
    inherited_flags &= le2cpu32(dir->in.i_flags);
    for (visited = 0; visited < info->s_groups_count; visited++) {
        UNIT *metadata, *bitmap;
        ext2_gd *desc = ext2_get_group_desc(s,group,&metadata);
        ULONG start = group * info->s_inodes_per_group + 1;
        ULONG limit = MIN(info->s_inodes_count - start + 1,info->s_inodes_per_group);
        ULONG bit = info->s_first_ino > start ? info->s_first_ino - start : 0;

        if (!desc) {
            *error = EREAD;
            goto fail;
        }
        if (le2cpu16(desc->bg_free_inodes_count)) {
            bitmap = bio.read(s->di,le2cpu32(desc->bg_inode_bitmap),info->s_blocksize);
            if (!bitmap) {
                bio.unlock(metadata);
                *error = EREAD;
                goto fail;
            }
            for (; bit < limit; bit++) {
                ULONG offset, version;
                UNIT *table;
                ext2_in *disk_inode;

                if (ext2_test_bit(bit,bitmap->data))
                    continue;
                bio.lock(bitmap);
                table = ext2_inode_block(s,start + bit,&offset);
                if (!table) {
                    bio.unlock(bitmap);
                    bio.unlock(metadata);
                    *error = EREAD;
                    goto fail;
                }
                disk_inode = (ext2_in *)(table->data + offset);
                version = le2cpu32(disk_inode->i_version);
                memset(disk_inode,0,info->s_inode_size);
                bio_MARK_MODIFIED(&bio,table);
                ext2_set_bit(bit,bitmap->data);
                bio_MARK_MODIFIED(&bio,bitmap);
                bio.unlock(bitmap);
                desc->bg_free_inodes_count = cpu2le16(le2cpu16(desc->bg_free_inodes_count) - 1);
                if (EXT2_ISDIR(mode))
                    desc->bg_used_dirs_count = cpu2le16(le2cpu16(desc->bg_used_dirs_count) + 1);
                info->s_sb->s_free_inodes_count = cpu2le32(free - 1);
                bio_MARK_MODIFIED(&bio,metadata);
                bio_MARK_MODIFIED(&bio,info->s_sb_unit);
                bio.unlock(metadata);
                inode->s = s;
                inode->inode = start + bit;
                inode->dev = s->dev;
                inode->i_block_group = group;
                inode->in.i_version = cpu2le32(version + 1);
                inode->in.i_mode = cpu2le16(mode);
                inode->in.i_links_count = cpu2le16(1);
                inode->in.i_flags = cpu2le32(inherited_flags);
                ext2_load_inode_policy(inode);
                inode->in.i_uid = cpu2le16(p_geteuid());
                if (parent_mode & S_ISGID) {
                    inode->in.i_gid = dir->in.i_gid;
                    inode->in.osd2.linux2.l_i_gid_high = dir->in.osd2.linux2.l_i_gid_high;
                } else {
                    inode->in.i_gid = cpu2le16(p_getegid());
                }
                inode->in.i_atime = inode->in.i_ctime = inode->in.i_mtime = cpu2le32(CURRENT_TIME);
                mark_inode_dirty(inode);
                cookie_install(inode);
                *error = E_OK;
                return inode;
            }
        }
        bio.unlock(metadata);
        if (++group == info->s_groups_count)
            group = 0;
    }

fail:
    del_cookie(inode);
    return NULL;
}
