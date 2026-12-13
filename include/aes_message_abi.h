/* Internal AF_UNIX address and record formats for AES endpoints. */
#ifndef PTOS_AES_MESSAGE_ABI_H
#define PTOS_AES_MESSAGE_ABI_H

#include "portab.h"
#include "unix_socket_abi.h"

#define PTOS_AES_SOCKET_NAME "\0pTOS.AES"
#define PTOS_AES_SOCKET_PREFIX (sizeof(PTOS_AES_SOCKET_NAME) - 1)
#define PTOS_AES_SOCKET_ADDR_SIZE (sizeof(UWORD) + PTOS_AES_SOCKET_PREFIX + 4)
#define PTOS_AES_PACKET_MAX 32776U
#define PTOS_AES_HEADER_SIZE 8U
#define PTOS_AES_FRAME_VERSION 1U
#define PTOS_AES_FRAME_NATIVE 0U
#define PTOS_AES_FRAME_LEGACY 1U
#define PTOS_AES_FRAME_WORDS 2U
#define PTOS_AES_WORD_MESSAGE_SIZE 16U

static inline void ptos_aes_message_header(UBYTE *header, ULONG name)
{
    unsigned i;
    header[0] = PTOS_AES_FRAME_VERSION;
    header[1] = PTOS_AES_FRAME_NATIVE;
    header[2] = header[3] = 0;
    for (i = 0; i < 4; i++)
        header[4 + i] = (UBYTE)(name >> (24 - 8 * i));
}

static inline void ptos_aes_words_frame(UBYTE *frame, const WORD *words)
{
    unsigned i;
    ptos_aes_message_header(frame,(UWORD)words[0]);
    frame[1] = PTOS_AES_FRAME_WORDS;
    for (i = 0; i < PTOS_AES_WORD_MESSAGE_SIZE / 2; i++) {
        frame[PTOS_AES_HEADER_SIZE + i * 2] = (UWORD)words[i] >> 8;
        frame[PTOS_AES_HEADER_SIZE + i * 2 + 1] = (UBYTE)words[i];
    }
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
