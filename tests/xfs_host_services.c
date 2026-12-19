/* Hosted namespace fixtures inject a FILESYS and have no disk service. */
#include "emutos.h"
#include "devfs.h"
#include "gemerror.h"
#include "kproc.h"
#include "ptos_xfs_bio.h"
#include "xfs_bio_disk.h"

const BIO ptos_bio;

__attribute__((weak)) BOOL kproc_credentials(PD *pd, KPROC_CREDENTIALS *out)
{
    (void)pd;
    *out = (KPROC_CREDENTIALS){0};
    return TRUE;
}

BOOL devfs_is_legacy_character(const struct fcookie *cookie)
{
    (void)cookie;
    return FALSE;
}

__attribute__((weak)) LONG xfs_bio_check_media(WORD drive)
{
    (void)drive;
    return EUNDEV;
}

#if CONF_WITH_GPT_SUPPORT
__attribute__((weak)) BOOL xfs_bio_mounted_guid_matches(WORD drive, const UBYTE guid[16])
{
    (void)drive;
    (void)guid;
    return FALSE;
}
#endif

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
