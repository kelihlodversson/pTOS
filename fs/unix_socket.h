#ifndef PTOS_UNIX_SOCKET_H
#define PTOS_UNIX_SOCKET_H

#include "unix_socket_abi.h"

LONG unix_socket_call(WORD fn, const ULONG args[6], LONG max_fd);

#endif
