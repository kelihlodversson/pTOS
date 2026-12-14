#ifndef PTOS_UNIX_SOCKET_H
#define PTOS_UNIX_SOCKET_H

#include "unix_socket_abi.h"

LONG unix_socket_call(WORD fn, const ULONG args[6], LONG max_fd);
typedef void (*UNIX_MAILBOX_CONSUMED)(ULONG endpoint, UWORD provenance, ULONG tag,
                                      ULONG part, ULONG bytes);
LONG unix_socket_mailbox_open(ULONG endpoint, UWORD sender, LONG (*prepare)(ULONG endpoint),
                              UNIX_MAILBOX_CONSUMED consumed);
void unix_socket_mailbox_retire(ULONG endpoint);
void unix_socket_mailbox_thread_exit(ULONG tid);
LONG unix_socket_mailbox_claim_reader(ULONG endpoint);
BOOL unix_socket_mailbox_ready(ULONG endpoint);
BOOL unix_socket_mailbox_head(ULONG endpoint, UQUAD serial, UWORD provenance, ULONG tag);
BOOL unix_socket_mailbox_space(ULONG endpoint, unsigned bytes, unsigned count);
LONG unix_socket_mailbox_publish(ULONG endpoint, UWORD sender, UWORD provenance,
                                 const void *data, unsigned length);
LONG unix_socket_mailbox_batch(ULONG endpoint, UWORD sender, UWORD provenance, ULONG tag,
                               const UBYTE *frames, unsigned length, unsigned count);

#endif
