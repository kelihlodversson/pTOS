/* Native AES messages for TOSRUN. GPL-2.0-or-later. */
#ifndef PTOS_AES_TOSRUN_ABI_H
#define PTOS_AES_TOSRUN_ABI_H

#define PTOS_VA_START   0x4711U     /* Absolute executable path and NUL. */
#define PTOS_AV_STARTED 0x4738U    /* PTY slave path and NUL, or empty on refusal. */
#define PTOS_VA_STARTVE 0x50545645U /* Native message ID (PTVE). */

/* VA_STARTVE body: NUL-terminated executable path, a big-endian uint16
 * tail size and argc, the original tail bytes (zero for a vector launch),
 * then argc NUL-terminated argument strings (including argv[0]). Empty
 * VA_START cancels a claim. */
#define PTOS_VA_STARTVE_COUNTS 4U

#endif
