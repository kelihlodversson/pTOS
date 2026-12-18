/*
 * Filename:     super.c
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

#include "ext2_super.h"
#include "ext2_balloc.h"
#include "ext2_inode.h"
#include "ext2_namei.h"

#define EXT2_COMPAT_JOURNAL 0x0004
#define EXT2_COMPAT_WRITABLE 0x0038 /* ext_attr, resize_inode, dir_index */

static BOOL ext2_geometry(SI *s, const ext2_sb *sb)
{
    ext2_si *info = &s->sbi;
    ULONG shift = le2cpu32(sb->s_log_block_size);
    ULONG blocks, inode_groups;

    if (shift > 2 || shift != le2cpu32(sb->s_log_frag_size))
        return FALSE;
    info->s_blocksize_bits = 10 + shift;
    info->s_blocksize = 1UL << info->s_blocksize_bits;
    info->s_blocksize_mask = info->s_blocksize - 1;
    info->s_first_data_block = le2cpu32(sb->s_first_data_block);
    info->s_blocks_count = le2cpu32(sb->s_blocks_count);
    info->s_blocks_per_group = le2cpu32(sb->s_blocks_per_group);
    info->s_inodes_count = le2cpu32(sb->s_inodes_count);
    info->s_inodes_per_group = le2cpu32(sb->s_inodes_per_group);
    info->s_r_blocks_count = le2cpu32(sb->s_r_blocks_count);
    if (info->s_first_data_block != (shift == 0) ||
        info->s_blocks_count <= info->s_first_data_block || info->s_blocks_count > INT32_MAX ||
        info->s_blocksize < s->di->pssize ||
        info->s_blocks_count > s->di->size / (info->s_blocksize / s->di->pssize) ||
        !info->s_blocks_per_group || info->s_blocks_per_group > info->s_blocksize * 8 ||
        le2cpu32(sb->s_frags_per_group) != info->s_blocks_per_group ||
        !info->s_inodes_per_group || info->s_inodes_per_group > info->s_blocksize * 8 ||
        info->s_inodes_count < EXT2_GOOD_OLD_FIRST_INO ||
        le2cpu32(sb->s_free_blocks_count) > info->s_blocks_count ||
        le2cpu32(sb->s_free_inodes_count) > info->s_inodes_count ||
        info->s_r_blocks_count > info->s_blocks_count)
        return FALSE;

    info->s_rev_level = le2cpu32(sb->s_rev_level);
    if (info->s_rev_level > EXT2_MAX_SUPP_REV)
        return FALSE;
    if (info->s_rev_level) {
        info->s_first_ino = le2cpu32(sb->s_first_ino);
        info->s_inode_size = le2cpu16(sb->s_inode_size);
        info->s_feature_compat = le2cpu32(sb->s_feature_compat);
        info->s_feature_incompat = le2cpu32(sb->s_feature_incompat);
        info->s_feature_ro_compat = le2cpu32(sb->s_feature_ro_compat);
    } else {
        info->s_first_ino = EXT2_GOOD_OLD_FIRST_INO;
        info->s_inode_size = EXT2_GOOD_OLD_INODE_SIZE;
    }
    if (info->s_first_ino < EXT2_GOOD_OLD_FIRST_INO ||
        info->s_first_ino > info->s_inodes_count ||
        info->s_inode_size < sizeof(ext2_in) || info->s_inode_size > info->s_blocksize ||
        (info->s_inode_size & (info->s_inode_size - 1)) ||
        (info->s_feature_incompat & ~EXT2_FEATURE_INCOMPAT_SUPP) ||
        (info->s_feature_compat & EXT2_COMPAT_JOURNAL))
        return FALSE;

    info->s_inodes_per_block = info->s_blocksize / info->s_inode_size;
    if (info->s_inodes_per_group % info->s_inodes_per_block)
        return FALSE;
    info->s_itb_per_group = info->s_inodes_per_group / info->s_inodes_per_block;
    info->s_desc_per_block_bits = info->s_blocksize_bits - 5;
    info->s_desc_per_block = 1UL << info->s_desc_per_block_bits;
    info->s_desc_per_block_mask = info->s_desc_per_block - 1;
    info->s_addr_per_block_bits = info->s_blocksize_bits - 2;
    info->s_addr_per_block = 1UL << info->s_addr_per_block_bits;
    blocks = info->s_blocks_count - info->s_first_data_block;
    info->s_groups_count = 1 + (blocks - 1) / info->s_blocks_per_group;
    inode_groups = 1 + (info->s_inodes_count - 1) / info->s_inodes_per_group;
    if (inode_groups != info->s_groups_count)
        return FALSE;
    info->s_db_per_group = 1 + (info->s_groups_count - 1) / info->s_desc_per_block;
    if (info->s_db_per_group >= info->s_blocks_per_group)
        return FALSE;
    info->s_resuid = le2cpu16(sb->s_def_resuid);
    info->s_resgid = le2cpu16(sb->s_def_resgid);

    if (BIO_WP_CHECK(s->di) ||
        le2cpu16(sb->s_state) != EXT2_VALID_FS ||
        (info->s_feature_compat & ~EXT2_COMPAT_WRITABLE) ||
        (info->s_feature_ro_compat & ~EXT2_FEATURE_RO_COMPAT_SUPP))
        s->s_flags |= MS_RDONLY;
    return TRUE;
}

static BOOL ext2_groups_valid(SI *s)
{
    ext2_si *info = &s->sbi;
    ULONG group;
    ULONG start = info->s_first_data_block;

    for (group = 0; group < info->s_groups_count; group++) {
        ext2_gd *desc = ext2_get_group_desc(s,group,NULL);
        ULONG block_map = le2cpu32(desc->bg_block_bitmap);
        ULONG inode_map = le2cpu32(desc->bg_inode_bitmap);
        ULONG table = le2cpu32(desc->bg_inode_table);
        ULONG last = MIN(info->s_blocks_count - start,info->s_blocks_per_group);
        ULONG end = start + last;
        ULONG first = start;

        if (!(info->s_feature_ro_compat & EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER) ||
            ext2_group_sparse(group)) {
            ULONG backup = 1 + info->s_db_per_group;
            if (info->s_feature_compat & 0x0010) /* resize_inode */
                backup += le2cpu16(info->s_sb->s_reserved_gdt_blocks);
            if (backup >= last)
                return FALSE;
            first += backup;
        }
        if (block_map < first || block_map >= end || inode_map < first || inode_map >= end ||
            block_map == inode_map || table < first || table >= end ||
            info->s_itb_per_group > end - table ||
            (block_map >= table && block_map - table < info->s_itb_per_group) ||
            (inode_map >= table && inode_map - table < info->s_itb_per_group) ||
            le2cpu16(desc->bg_free_blocks_count) > last ||
            le2cpu16(desc->bg_free_inodes_count) > info->s_inodes_per_group)
            return FALSE;
        start = end;
    }
    return TRUE;
}

void ext2_release_volume(SI *s)
{
    ext2_si *info = &s->sbi;
    ULONG i;

    if (info->s_group_desc) {
        for (i = 0; i < info->s_db_per_group && info->s_group_desc_units[i]; i++)
            bio.rel_resident(info->s_group_desc_units[i]);
        kfree(info->s_group_desc,info->s_group_desc_size);
        info->s_group_desc = NULL;
    }
    if (info->s_sb_unit) {
        bio.rel_resident(info->s_sb_unit);
        info->s_sb_unit = NULL;
    }
    bio.free_di(s->di);
    s->di = NULL;
}

static long ext2_mount_volume(ushort drive, BOOL readonly)
{
    DI *di = bio.get_di(drive);
    SI *s;
    ext2_si *info;
    UNIT *u;
    ext2_sb *sb;
    ULONG size, block, offset, i;
    LONG rc = EMEDIUMTYPE;

    if (!di)
        return EDRIVE;
    s = kmalloc(sizeof(*s));
    if (!s) {
        bio.free_di(di);
        return ENOMEM;
    }
    memset(s,0,sizeof(*s));
    s->di = di;
    s->dev = drive;
    if (readonly)
        s->s_flags |= MS_RDONLY;
    info = &s->sbi;
    size = MAX(di->pssize,1024);
    block = size == 1024;
    offset = block ? 0 : 1024;
    bio.set_lshift(di,size);
    u = bio.read(di,block,size);
    if (!u)
        goto fail;
    sb = (ext2_sb *)(u->data + offset);
    if (le2cpu16(sb->s_magic) != EXT2_SUPER_MAGIC)
        goto fail;
    if (!ext2_geometry(s,sb))
        goto fail;

    bio.set_lshift(di,info->s_blocksize);
    block = info->s_first_data_block;
    info->s_sb_unit = bio.get_resident(di,block,info->s_blocksize);
    if (!info->s_sb_unit)
        goto fail;
    info->s_sb = (ext2_sb *)(info->s_sb_unit->data + (block ? 0 : 1024));
    info->s_group_desc_size = info->s_db_per_group * 2 * sizeof(void *);
    info->s_group_desc = kmalloc(info->s_group_desc_size);
    if (!info->s_group_desc) {
        rc = ENOMEM;
        goto fail;
    }
    memset(info->s_group_desc,0,info->s_group_desc_size);
    info->s_group_desc_units = (UNIT **)(info->s_group_desc + info->s_db_per_group);
    for (i = 0; i < info->s_db_per_group; i++) {
        u = bio.get_resident(di,block + 1 + i,info->s_blocksize);
        if (!u)
            goto fail;
        info->s_group_desc[i] = (ext2_gd *)u->data;
        info->s_group_desc_units[i] = u;
    }
    if (!ext2_groups_valid(s))
        goto fail;
    rc = get_cookie(s,EXT2_ROOT_INO,&s->root);
    if (rc < 0)
        goto fail;
    if (!EXT2_ISDIR(le2cpu16(s->root->in.i_mode))) {
        del_cookie(s->root);
        rc = EMEDIUMTYPE;
        goto fail;
    }
    if (!(s->s_flags & MS_RDONLY)) {
        sb = info->s_sb;
        sb->s_state = cpu2le16(0);
        sb->s_mtime = cpu2le32(CURRENT_TIME);
        sb->s_mnt_count = cpu2le16(le2cpu16(sb->s_mnt_count) + 1);
        rc = bio.write(info->s_sb_unit);
        if (rc < 0) {
            /* Release the failed probe without queuing an attempted mount
             * time update for writeback when the device is reacquired. */
            xfs_bio_media_lost(drive);
            del_cookie(s->root);
            goto fail;
        }
        bio.config(drive,BIO_WB,ENABLE);
    }
    super[drive] = s;
    return E_OK;

fail:
    ext2_release_volume(s);
    kfree(s,sizeof(*s));
    return rc;
}

long read_ext2_sb_info(ushort drive)
{
    long rc = ext2_mount_volume(drive,FALSE);

    /* Some transports report write protection only on the first write. */
    return rc == EWRPRO ? ext2_mount_volume(drive,TRUE) : rc;
}
