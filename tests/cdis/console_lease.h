/* The console-lease regression uses the same launch protocol on each ABI. */
#ifndef TEST_CDIS_CONSOLE_LEASE
#define TEST_CDIS_CONSOLE_LEASE

#include <mint/mintbind.h>
#include <mint/osbind.h>
#include "cuisbind.h"
#include "cuis_process_receipt.h"
#include "pexecve.h"

static inline int scene_launch_console(LONG session, const char *path, const char *role, int fault)
{
    const char *args[] = {path, role, 0};
    PEXECVE_LAUNCH launch = {0};
    LONG pid, status;
    LONG fd = cuis_native_call(CUIS_STREAM_RECEIPT,session,CUIS_RECEIPT_RESERVE_FD,
                               CUIS_RECEIPT_CONSOLE,0,0,0);

    if (fd < 0) return 0;
    launch.path = (uintptr_t)path;
    launch.argv = (uintptr_t)args;
    launch.envp = (uintptr_t)(args + 2);
    launch.process_fd = fd;
    pid = trap_1_wwlll(GEMDOS_PEXECVE,PEXECVE_START_ATTRS,(long)&launch,sizeof(launch),0);
    if (cuis_native_call(CUIS_STREAM_RECEIPT,session,CUIS_RECEIPT_FINISH_LAUNCH,fd,0,0,0) < 0 ||
        pid <= 0) return 0;
    status = Pwaitpid(pid,0,0);
    return status >= 0 && ((status & 0xffff) != 0) == fault;
}

static inline int scene_console_child(int fault)
{
    (void)Cconws(fault ? "\033f\033c\002\033E" : "\033f\033c\001\033E");
    /* Hold the lease until QMP observes the actual fullscreen frame. */
    while ((Crawcin() & 0xff) != 'v') { }
    if (fault) __builtin_trap();
    return 0;
}

#endif
