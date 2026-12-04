/* Partition-relative transport shared by the BIOS and XFS block cache. */
#ifndef XFS_BIO_DISK_H
#define XFS_BIO_DISK_H
#include "portab.h"

typedef struct {
    UWORD unit;
    ULONG start, sectors, sector_size;
    char id[4];
    BOOL removable;
} XFS_BIO_VOLUME;

LONG xfs_bio_volume(WORD drive, BOOL probe, XFS_BIO_VOLUME *volume);
LONG xfs_bio_transfer(const XFS_BIO_VOLUME *volume, BOOL write, ULONG physical,
                      UWORD sectors, void *data);
LONG xfs_bio_media(WORD drive);
LONG xfs_bio_check_media(WORD drive);
void xfs_bio_accept_media(WORD drive);
void xfs_bio_disk_lost(UWORD unit);
BOOL xfs_bio_owns_drive(WORD drive);
LONG xfs_bio_raw_access(UWORD unit, ULONG sector, UWORD sectors, BOOL write);
LONG xfs_bio_flush(WORD drive);
LONG xfs_bio_sync_all(void);
void xfs_bio_reclaim(void);
void xfs_bio_media_lost(WORD drive);
extern const struct bio ptos_bio;
#endif
