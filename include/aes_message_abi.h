/* Internal AF_UNIX address and record formats for AES endpoints. */
#ifndef PTOS_AES_MESSAGE_ABI_H
#define PTOS_AES_MESSAGE_ABI_H

#include "portab.h"
#include "unix_socket_abi.h"

#define PTOS_AES_SOCKET_NAME "\0pTOS.AES"
#define PTOS_AES_SOCKET_PREFIX (sizeof(PTOS_AES_SOCKET_NAME) - 1)
#define PTOS_AES_SOCKET_ADDR_SIZE (sizeof(UWORD) + PTOS_AES_SOCKET_PREFIX + 4)
#define PTOS_AES_PACKET_MAX 16384U
#define PTOS_AES_HEADER_SIZE 8U
#define PTOS_AES_FRAME_VERSION 1U
#define PTOS_AES_FRAME_NATIVE 0U

static inline void ptos_aes_message_header(UBYTE *header, ULONG name)
{
    unsigned i;
    header[0] = PTOS_AES_FRAME_VERSION;
    header[1] = PTOS_AES_FRAME_NATIVE;
    header[2] = header[3] = 0;
    for (i = 0; i < 4; i++)
        header[4 + i] = (UBYTE)(name >> (24 - 8 * i));
}

static inline void ptos_aes_socket_name(PTOS_SOCKADDR_UN *name, ULONG endpoint)
{
    const char prefix[] = PTOS_AES_SOCKET_NAME;
    unsigned i;

    name->family = PTOS_AF_UNIX;
    for (i = 0; i < PTOS_AES_SOCKET_PREFIX; i++)
        name->path[i] = prefix[i];
    for (i = 0; i < 4; i++)
        name->path[PTOS_AES_SOCKET_PREFIX + i] = (UBYTE)(endpoint >> (24 - 8 * i));
}

#endif
