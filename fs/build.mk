#
# fs/build.mk - the filesystem layer
#
# All mounted filesystems use the XFS namespace and native dispatch.
#
obj-y += vfs_encoding.o
obj-y += xfs_namespace.o xfs.o mint_fat.o vfat_name.o
obj-$(CONF_WITH_XFS_BIO) += xfs_bio.o
obj-y += pipe_xfs.o unix_socket.o
obj-$(CONF_WITH_VOLUMEFS) += volumefs.o procfs.o devfs.o pty_xfs.o
obj-$(CONF_WITH_RAMFS) += ram_xfs.o
obj-$(CONF_WITH_MFASTCALL) += xfs_abi.o
obj-$(CONF_WITH_XFS_TEST) += xfs_fixture.o xfs_test.o

obj-$(CONF_WITH_VIRTIO_9P) += virtio_9p_xfs.o
obj-$(CONF_WITH_EXT2) += ext2_internal.o ext2_super.o ext2_inode.o ext2_ialloc.o ext2_balloc.o
obj-$(CONF_WITH_EXT2) += ext2_bitmap.o ext2_namei.o ext2_truncate.o ext2_xfs.o ext2_file.o
