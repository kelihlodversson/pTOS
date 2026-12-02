#
# fs/build.mk - the filesystem layer
#
# FAT is always built. XFS adds the GEMDOS namespace and native dispatch.
#
obj-y += vfs_encoding.o
ifeq ($(CONF_WITH_XFS),y)
obj-y += xfs_namespace.o xfs.o mint_fat.o vfat_name.o
else
obj-y += fatfs.o
endif
obj-$(CONF_WITH_XFS_BIO) += xfs_bio.o
obj-$(CONF_WITH_FPIPE) += pipe_xfs.o
ifeq ($(CONF_WITH_XFS),y)
obj-$(CONF_WITH_MFASTCALL) += xfs_abi.o
endif
obj-$(CONF_WITH_XFS_TEST) += xfs_fixture.o xfs_test.o

obj-$(CONF_WITH_VIRTIO_9P) += virtio_9p_xfs.o
