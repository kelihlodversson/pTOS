/* Native transport shared by the external AES libraries. */
#include "emutos.h"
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
