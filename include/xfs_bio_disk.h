/* Partition-relative transport shared by the BIOS and XFS block cache. */
#ifndef XFS_BIO_DISK_H
#define XFS_BIO_DISK_H
#include "portab.h"

/* Private BIO device numbers above Z: refer to partitions without letters.
 * The disk scan runs before the heap is available. Reserve enough boot
 * slots for a standard 128-entry GPT even when the letters are already used.
 * EFI boot also uses these numbers when the volume directory is disabled.
 */
#if CONF_WITH_XFS_BIO && (CONF_WITH_VOLUMEFS || defined(TARGET_PC_X86_64_EFI))
#define XFS_BIO_PARTITION_SLOTS 128
#else
#define XFS_BIO_PARTITION_SLOTS 0
#endif
#define XFS_BIO_DEVICE_COUNT (BLKDEVNUM + XFS_BIO_PARTITION_SLOTS)

typedef struct {
    UWORD unit;
    ULONG start, sectors, sector_size;
    char id[4];
#if CONF_WITH_GPT_SUPPORT
    UBYTE guid[16];
#endif
    BOOL removable;
} XFS_BIO_VOLUME;

LONG xfs_bio_volume(WORD drive, BOOL probe, XFS_BIO_VOLUME *volume);
LONG xfs_bio_raw_floppy_volume(WORD unit, XFS_BIO_VOLUME *volume);
#if XFS_BIO_PARTITION_SLOTS
WORD xfs_bio_device_limit(void);
ULONG xfs_bio_partition_generation(WORD device);
void xfs_bio_forget_partitions(UWORD unit);
#endif
LONG xfs_bio_transfer(const XFS_BIO_VOLUME *volume, BOOL write, ULONG physical,
                      UWORD sectors, void *data);
LONG xfs_bio_media(WORD drive);
LONG xfs_bio_check_media(WORD drive);
#if CONF_WITH_GPT_SUPPORT
BOOL xfs_bio_mounted_guid_matches(WORD drive, const UBYTE guid[16]);
#endif
BOOL xfs_bio_media_invalidated(WORD drive);
void xfs_bio_accept_media(WORD drive);
void xfs_bio_disk_lost(UWORD unit);
BOOL xfs_bio_owns_drive(WORD drive);
BOOL xfs_bio_owns_unit(UWORD unit);
LONG xfs_bio_raw_access(UWORD unit, ULONG sector, UWORD sectors, BOOL write);
LONG xfs_bio_flush(WORD drive);
LONG xfs_bio_sync_all(void);
void xfs_bio_reclaim(void);
void xfs_bio_media_lost(WORD drive);
extern const struct bio ptos_bio;
#endif
