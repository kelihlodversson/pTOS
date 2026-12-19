/*
 * Filename:     balloc.c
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
 * balloc.c contains the blocks allocation and deallocation routines
 */

#include "ext2_balloc.h"
#include "ext2_bitmap.h"
#include "ext2_super.h"

static BOOL power_of(ULONG value, ULONG base)
{
    while (value > 1 && !(value % base))
        value /= base;
    return value == 1;
}

BOOL ext2_group_sparse(ULONG group)
{
    return group == 0 || power_of(group,3) || power_of(group,5) || power_of(group,7);
}

static BOOL group_data_block(const ext2_si *info, const ext2_gd *desc,
                             ULONG group, ULONG start, ULONG block)
{
    ULONG table = le2cpu32(desc->bg_inode_table);

    if (!(info->s_feature_ro_compat & EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER) ||
        ext2_group_sparse(group)) {
        ULONG backup = 1 + info->s_db_per_group;
        if (info->s_feature_compat & 0x0010)
            backup += le2cpu16(info->s_sb->s_reserved_gdt_blocks);
        if (block - start < backup)
            return FALSE;
    }
    return block != le2cpu32(desc->bg_block_bitmap) &&
           block != le2cpu32(desc->bg_inode_bitmap) &&
           (block < table || block - table >= info->s_itb_per_group);
}

BOOL ext2_data_block(SI *s, ULONG block)
{
    const ext2_si *info = &s->sbi;
    ULONG group, start;
    const ext2_gd *desc;

    if (!block || block < info->s_first_data_block || block >= info->s_blocks_count)
        return FALSE;
    group = (block - info->s_first_data_block) / info->s_blocks_per_group;
    start = info->s_first_data_block + group * info->s_blocks_per_group;
    desc = ext2_get_group_desc(s,group,NULL);
    return desc && group_data_block(info,desc,group,start,block);
}

LONG ext2_free_block(COOKIE *inode, ULONG block)
{
    SI *s = inode->s;
    ext2_si *info = &s->sbi;
    ULONG adjusted, bit, group;
    ext2_gd *desc;
    UNIT *metadata, *bitmap;

    if (!ext2_data_block(s,block))
        return EREAD;
    adjusted = block - info->s_first_data_block;
    bit = adjusted % info->s_blocks_per_group;
    group = adjusted / info->s_blocks_per_group;
    desc = ext2_get_group_desc(s,group,&metadata);
    if (!desc)
        return EREAD;
    bitmap = bio.read(s->di,le2cpu32(desc->bg_block_bitmap),info->s_blocksize);
    if (!bitmap || !ext2_clear_bit(bit,bitmap->data)) {
        bio.unlock(metadata);
        return EREAD;
    }
    desc->bg_free_blocks_count = cpu2le16(le2cpu16(desc->bg_free_blocks_count) + 1);
    info->s_sb->s_free_blocks_count = cpu2le32(le2cpu32(info->s_sb->s_free_blocks_count) + 1);
    bio_MARK_MODIFIED(&bio,bitmap);
    bio_MARK_MODIFIED(&bio,metadata);
    bio_MARK_MODIFIED(&bio,info->s_sb_unit);
    bio.unlock(metadata);
    return E_OK;
}

ULONG ext2_available_blocks(const SI *s)
{
    const ext2_si *info = &s->sbi;
    ULONG free = le2cpu32(info->s_sb->s_free_blocks_count);
    UWORD uid = p_geteuid();

    if (!uid || uid == info->s_resuid || (info->s_resgid && p_getegid() == info->s_resgid))
        return free;
    return free > info->s_r_blocks_count ? free - info->s_r_blocks_count : 0;
}

long ext2_new_block(COOKIE *inode, ULONG goal, long *error)
{
    SI *s = inode->s;
    ext2_si *info = &s->sbi;
    ULONG free = le2cpu32(info->s_sb->s_free_blocks_count);
    ULONG group = inode->i_block_group, offset = 0, visited;
    BOOL scan_start = FALSE;

    *error = ENOSPC;
    if (!ext2_available_blocks(s))
        return 0;
    if (goal >= info->s_first_data_block && goal < info->s_blocks_count) {
        ULONG adjusted = goal - info->s_first_data_block;
        group = adjusted / info->s_blocks_per_group;
        offset = adjusted % info->s_blocks_per_group;
        scan_start = offset != 0;
    }
    for (visited = 0; visited < info->s_groups_count + scan_start; visited++) {
        UNIT *metadata, *bitmap;
        ext2_gd *desc = ext2_get_group_desc(s,group,&metadata);
        ULONG start = info->s_first_data_block + group * info->s_blocks_per_group;
        ULONG limit = MIN(info->s_blocks_count - start,info->s_blocks_per_group);

        if (!desc) {
            *error = EREAD;
            return 0;
        }
        if (le2cpu16(desc->bg_free_blocks_count)) {
            bitmap = bio.read(s->di,le2cpu32(desc->bg_block_bitmap),info->s_blocksize);
            if (!bitmap) {
                bio.unlock(metadata);
                *error = EREAD;
                return 0;
            }
            for (; offset < limit; offset++) {
                if (ext2_test_bit(offset,bitmap->data) ||
                    !group_data_block(info,desc,group,start,start + offset))
                    continue;
                ext2_set_bit(offset,bitmap->data);
                desc->bg_free_blocks_count = cpu2le16(le2cpu16(desc->bg_free_blocks_count) - 1);
                info->s_sb->s_free_blocks_count = cpu2le32(free - 1);
                bio_MARK_MODIFIED(&bio,bitmap);
                bio_MARK_MODIFIED(&bio,metadata);
                bio_MARK_MODIFIED(&bio,info->s_sb_unit);
                bio.unlock(metadata);
                *error = E_OK;
                return start + offset;
            }
        }
        bio.unlock(metadata);
        offset = 0;
        if (++group == info->s_groups_count)
            group = 0;
    }
    return 0;
}
