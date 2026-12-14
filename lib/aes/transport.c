/* Native transport shared by the external AES libraries. */
#include "emutos.h"
#include "gemerror.h"
#include "transport.h"
#include "cuisbind.h"
#include "../ldso/runtime.h"
#if !defined(__x86_64__)
#include "biosbind.h"
#endif

LONG cuis_call(ULONG function, LONG handle)
{
    return cuis_native_call(function,(QUAD)handle,0,0,0,0,0);
}

LONG cuis_call5(ULONG function, LONG a, LONG b, LONG c, LONG d, LONG e)
{
    return cuis_native_call(function,(QUAD)a,(QUAD)b,(QUAD)c,(QUAD)d,(QUAD)e,0);
}

LONG cuis_call6(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    return cuis_native_call(function,a,b,c,d,e,f);
}

UQUAD aes_gemdos_call5(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e)
{
#if defined(__x86_64__)
    return cuis_x32_syscall(1,function,a,b,c,d,e,0);
#else
    return dl_syscall(function,a,b,c,d,e,0);
#endif
}

UQUAD aes_gemdos_call4(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    return aes_gemdos_call5(function,a,b,c,d,0);
}

UQUAD aes_gemdos_call(ULONG function, UQUAD a, UQUAD b, UQUAD c)
{
    return aes_gemdos_call4(function,a,b,c,0);
}

LONG aes_socket_send(LONG fd, LONG peer, const UBYTE header[PTOS_AES_HEADER_SIZE],
                         const UBYTE *data, size_t size, ULONG flags)
{
    PTOS_SOCKADDR_UN destination;
    PTOS_SOCKET_IOV iov[2] = {
        {(uintptr_t)header,PTOS_AES_HEADER_SIZE},
        {(uintptr_t)data,size}
    };
    PTOS_SOCKET_MSG message = {
        (uintptr_t)&destination, PTOS_AES_SOCKET_ADDR_SIZE, (uintptr_t)iov, 2, 0, 0
    };
    LONG result;

    ptos_aes_socket_name(&destination,peer);
    result = (LONG)aes_gemdos_call(GEMDOS_FSENDMSG32,fd,(uintptr_t)&message,flags);
    return result < 0 ? result : (size_t)result == size + PTOS_AES_HEADER_SIZE ? E_OK : EINTRN;
}

LONG aes_socket_receive(LONG fd, PTOS_SOCKET_RECORD *record, UBYTE header[PTOS_AES_HEADER_SIZE],
                        UBYTE *data, size_t size, ULONG flags)
{
    PTOS_SOCKET_IOV iov[2] = {{(uintptr_t)header,PTOS_AES_HEADER_SIZE},{(uintptr_t)data,size}};

    record->message.iov = (uintptr_t)iov;
    record->message.iovlen = size ? 2 : 1;
    return (LONG)aes_gemdos_call(GEMDOS_FRECVMSG32,fd,(uintptr_t)record,
        PTOS_MSG_DONTWAIT | PTOS_MSG_RECORD | PTOS_MSG_RESULT | flags);
}

LONG aes_process_call(ULONG function)
{
    return (LONG)aes_gemdos_call(function,0,0,0);
}

UQUAD aes_memory_call(ULONG function, UQUAD argument)
{
    return aes_gemdos_call(function,argument,0,0);
}

LONG aes_drive_map(void)
{
#if defined(__x86_64__)
    return cuis_x32_syscall(13,10,0,0,0,0,0,0);
#else
    return Drvmap();
#endif
}
