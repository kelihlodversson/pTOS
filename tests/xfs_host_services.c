/* Hosted namespace fixtures inject a FILESYS and have no disk service. */
#include "emutos.h"
#include "devfs.h"
#include "ptos_xfs_bio.h"
#include "xfs_bio_disk.h"

const BIO ptos_bio;

BOOL devfs_is_legacy_character(const struct fcookie *cookie)
{
    (void)cookie;
    return FALSE;
}

#if XFS_BIO_PARTITION_SLOTS
ULONG xfs_host_partition_generations[3];

WORD xfs_bio_device_limit(void)
{
    return BLKDEVNUM + ARRAY_SIZE(xfs_host_partition_generations);
}

ULONG xfs_bio_partition_generation(WORD device)
{
    return device >= BLKDEVNUM && device < xfs_bio_device_limit() ?
        xfs_host_partition_generations[device - BLKDEVNUM] : 0;
}
#endif
