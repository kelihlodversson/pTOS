#ifndef PTOS_DRIVE_ABI_H
#define PTOS_DRIVE_ABI_H

/* Ssystem(S_DRIVE_REMOVABLE, drive, 0), with A: numbered 0.
 * Returns 1 for removable media, 0 for a fixed volume such as V:, or a
 * negative GEMDOS error if the drive cannot be classified. Does not
 * access the medium. */
#define S_DRIVE_REMOVABLE (-11)

#endif
