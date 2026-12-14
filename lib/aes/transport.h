#ifndef LIBAES_TRANSPORT_H
#define LIBAES_TRANSPORT_H
#include "cuis.h"
#include "native_fd_abi.h"
#include "aes_message_abi.h"
LONG cuis_call(ULONG function, LONG handle);
LONG cuis_call5(ULONG function, LONG a, LONG b, LONG c, LONG d, LONG e);
LONG cuis_call6(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f);
static inline LONG aes_batch_call(ULONG operation, UQUAD session, UQUAD scope,
                                  UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    return cuis_call6(CUIS_SHUTDOWN_BATCH,session,CUIS_BATCH_COMMAND(operation,scope),a,b,c,d);
}
static inline LONG aes_batch_status(LONG session, CUIS_BATCH_STATUS *status)
{
    return aes_batch_call(CUIS_BATCH_QUERY,session,0,(uintptr_t)status,0,0,0);
}
LONG aes_socket_send(LONG fd, LONG peer, const UBYTE header[PTOS_AES_HEADER_SIZE],
                     const UBYTE *data, size_t size, ULONG flags);
LONG aes_socket_receive(LONG fd, PTOS_SOCKET_RECORD *record, UBYTE header[PTOS_AES_HEADER_SIZE],
                        UBYTE *data, size_t size, ULONG flags);
UQUAD aes_gemdos_call(ULONG function, UQUAD a, UQUAD b, UQUAD c);
UQUAD aes_gemdos_call5(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e);
UQUAD aes_gemdos_call4(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d);
UQUAD aes_memory_call(ULONG function, UQUAD argument);
LONG aes_process_call(ULONG function);
LONG aes_drive_map(void);
/* Generic Ssystem(S_GETLVAL) exposes the authoritative 200-Hz system clock.
 * Keep the libaes deadline ring independent of GUI registration. */
static inline LONG aes_clock_ticks(void)
{
    return (LONG)((ULONG)aes_gemdos_call(0x154, 0x000a, 0x4ba, 0) & 0x7fffffffUL);
}
#endif
