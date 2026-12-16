/* Native AES messages for TOSRUN. GPL-2.0-or-later. */
#ifndef PTOS_AES_TOSRUN_ABI_H
#define PTOS_AES_TOSRUN_ABI_H

#include <stdint.h>

#define PTOS_VA_START   0x4711U     /* Absolute executable path and NUL. */
#define PTOS_AV_STARTED 0x4738U    /* PTY slave path and NUL, or empty on refusal. */
#define PTOS_VA_STARTVE 0x50545645U /* Native message ID (PTVE). */

/* VA_STARTVE body: NUL-terminated executable path, a big-endian uint16
 * tail size and argc, the original tail bytes (zero for a vector launch),
 * then argc NUL-terminated argument strings (including argv[0]). */
#define PTOS_VA_STARTVE_COUNTS 4U

/* Private exchange messages prefix their existing body with a zero marker
 * and a nonzero big-endian endpoint incarnation. Echo the prefix in
 * AV_STARTED. A prefix-only VA_START cancels that incarnation's claim and
 * a prefix-only AV_STARTED reports refusal. */
#define PTOS_TOSRUN_PREFIX_BYTES 5U

static inline void ptos_tosrun_prefix(uint8_t *message, uint32_t token)
{
    message[0] = 0;
    message[1] = token >> 24;
    message[2] = token >> 16;
    message[3] = token >> 8;
    message[4] = token;
}

static inline uint32_t ptos_tosrun_token(const uint8_t *message)
{
    return (uint32_t)message[1] << 24 | (uint32_t)message[2] << 16 |
           (uint32_t)message[3] << 8 | message[4];
}

#endif
