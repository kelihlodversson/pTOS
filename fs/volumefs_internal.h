/* Junctions between the volume directory and their XFS roots. */
#ifndef PTOS_VOLUMEFS_INTERNAL_H
#define PTOS_VOLUMEFS_INTERNAL_H

#include "volumefs.h"
#include "xfs.h"

#define VOLUMEFS_NAME_BYTES 64

/* A boot-time registration kept in resident storage by the provider. */
typedef struct volumefs_registration {
    struct volumefs_registration *next;
    const struct ptos_xfs_mount *mount;
    WORD device;
    UWORD id;
    char name[VOLUMEFS_NAME_BYTES];
} VOLUMEFS_REGISTRATION;

const struct ptos_xfs_mount *volumefs_mount(void);
LONG volumefs_register_mount(VOLUMEFS_REGISTRATION *entry,
                            const struct ptos_xfs_mount *mount, WORD device);
LONG volumefs_find(const char *name, char *canonical, UWORD *volume, ULONG *generation);
void volumefs_short_name(UWORD volume, const char *label, char alias[13]);
BOOL volumefs_mount_live(UWORD volume, ULONG generation);
LONG volumefs_open_mount(UWORD volume, ULONG generation, XFS_DIRREF *dir);
LONG xfs_mount_label(const struct ptos_xfs_mount *mount, WORD device, char *label, WORD capacity, BOOL *mounted);
LONG xfs_drive_label(WORD drive, char *label, WORD capacity, ULONG *generation);

#endif
