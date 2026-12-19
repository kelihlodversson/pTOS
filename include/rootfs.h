/* System filesystem alias, separate from the recorded BIOS boot device. */
#ifndef PTOS_ROOTFS_H
#define PTOS_ROOTFS_H

#include "portab.h"

#define ROOTFS_DRIVE ('U' - 'A')

static inline BOOL rootfs_visible(LONG drives)
{
    return drives >= 0 && (drives & (1UL << ROOTFS_DRIVE));
}

LONG xfs_bind_system_root(WORD device, BOOL require_media);
LONG xfs_override_system_root(WORD alias);
BOOL xfs_system_root_present(void);

#ifdef TARGET_PC_X86_64_EFI
typedef struct {
    ULONG start, size;
    UBYTE signature[16], signature_type;
} EFI_BOOT_PARTITION;

extern EFI_BOOT_PARTITION efi_boot_partition;
#endif

/* A dedicated firmware partition can have a private BIO device number. */
WORD boot_config_device(void);
LONG xfs_open_boot_config(WORD device);

#endif
