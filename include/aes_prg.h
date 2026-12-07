/* OrthoTOS to libaes startup contract for native classic PRGs.
 * The interpreter keeps the image and its environment mapped while AES
 * uses the record. The command and 128-byte tail are copied at appl_init. */
#ifndef PTOS_AES_PRG_H
#define PTOS_AES_PRG_H

#include <stdint.h>

typedef struct {
    const char *command;
    const char *tail;
    const char *environment;
    uint32_t environment_bytes;
    uint32_t accessory;
} AES_PRG_LAUNCH;

#endif
