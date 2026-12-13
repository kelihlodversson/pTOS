#ifndef PTOS_UNIX_SOCKET_H
#define PTOS_UNIX_SOCKET_H

#include "unix_socket_abi.h"

LONG unix_socket_call(WORD fn, const ULONG args[6], LONG max_fd);
LONG unix_socket_mailbox_open(ULONG endpoint, UWORD sender, LONG (*prepare)(ULONG endpoint));
void unix_socket_mailbox_retire(ULONG endpoint);
void unix_socket_mailbox_thread_exit(ULONG tid);
BOOL unix_socket_mailbox_ready(ULONG endpoint);
LONG unix_socket_mailbox_publish(ULONG endpoint, UWORD sender, UWORD provenance,
                                 const void *data, unsigned length);

#endif
