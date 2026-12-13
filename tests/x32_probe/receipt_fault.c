/* A real ring-3 publisher faults with a completion pending or just published.
 * Its sibling takes over through the normal CUIS and GEMDOS entry points. */
#include "config.h"
#include "pclone.h"
#include "threadcalls.h"
#if CONF_WITH_CUIS_RECEIPT_TEST
#include "../cuis/native_probe.h"
#include "cuis_process_receipt.h"
#include "pexecve.h"
#include "process_fd_abi.h"

typedef struct {
    LONG session, pid, fd;
    BOOL publish;
} PUBLISHER;

static LONG flush_receipts(LONG session)
{
    return probe_call6(CUIS_CHILD_RECEIPT,session,CUIS_RECEIPT_FLUSH,0,0,0,0);
}

static LONG observed_child(LONG session, LONG *fd)
{
    static const char path[] = "C:\\X32HELLO.TOS";
    const char *argv[] = {path, "On", NULL}, *envp[] = {NULL};
    PEXECVE_LAUNCH launch = {0};

    *fd = probe_call6(CUIS_CHILD_RECEIPT, session, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_OBSERVE, 0, 0, 0);
    if (*fd < 0) return *fd;
    launch.path = (uintptr_t)path;
    launch.argv = (uintptr_t)argv;
    launch.envp = (uintptr_t)envp;
    launch.process_fd = *fd;
    return probe_gemdos(GEMDOS_PEXECVE, PEXECVE_START_ATTRS, (uintptr_t)&launch, sizeof(launch), 0);
}

static void receipt_publisher(void *argument)
{
    PUBLISHER *publisher = argument;

    publisher->pid = observed_child(publisher->session, &publisher->fd);
    if (publisher->pid <= 0 ||
        probe_gemdos(0x13a, publisher->pid, 0, 0, 0) != ((publisher->pid << 16) | 0xff))
        return;
    if (publisher->publish &&
        flush_receipts(publisher->session) != E_OK)
        return;
    __asm__ volatile ("ud2");
}

static BOOL read_receipt(LONG session, LONG pid)
{
    UBYTE payload[12];
    PTOS_SOCKET_RECORD record = {0};

    return probe_message_read(session,payload,sizeof(payload),&record,0) == sizeof(payload) &&
        record.provenance == PTOS_RECORD_CHILD_EXIT && !record.sender &&
        (((UWORD)payload[2] << 8) | payload[3]) == pid && payload[4] == 255 && payload[5] == 255;
}

static int receipt_fault_case(BOOL publish)
{
    struct ptos_clone_args args = {0};
    PUBLISHER publisher = {0};
    PROCESS_COMPLETION completion;
    LONG stack, second, fd;
    ULONG status = 0;
    int32_t pid, tid;

    publisher.publish = publish;
    publisher.session = probe_message_session_open();
    stack = probe_gemdos(0x48, 8192, 0, 0, 0);
    if (publisher.session < 0 || stack <= 0) return 51;
    args.flags = CLONE_VM | CLONE_SAME_PROCESS;
    args.entry = receipt_publisher;
    args.argument = &publisher;
    args.stack_base = (void *)(uintptr_t)stack;
    args.stack_size = 8192;
    args.child_pid = &pid;
    args.child_tid = &tid;
    if (probe_gemdos(GEMDOS_PCLONE, (uintptr_t)&args, sizeof(args), 0, 0) <= 0 ||
        probe_gemdos(GEMDOS_PTHJOIN, tid, (uintptr_t)&status, 0, 0) != E_OK || status != 0xffff)
        return 52;
    if (probe_gemdos(0x104, publisher.fd, (uintptr_t)&completion, PFD_INFO, 0) != EIHNDL)
        return 53; /* The fault retired the exact launcher alias. */
    second = observed_child(publisher.session, &fd);
    if (second <= 0 || probe_gemdos(0x104, fd, (uintptr_t)&completion, PFD_INFO, 0) != E_OK)
        return 54;
    /* Use the generic descriptor to wait while leaving public wait rights. */
    {
        PTOS_POLLFD pfd = {fd, PTOS_POLLIN, 0};
        if (probe_gemdos(GEMDOS_FPOLL_TIME64, (uintptr_t)&pfd, 1, 0xffffffffUL, 0xffffffffUL) != 1 ||
            pfd.revents != PTOS_POLLIN)
            return 55;
    }
    if (!publish && flush_receipts(publisher.session) != E_OK)
        return 56;
    if (!read_receipt(publisher.session,publisher.pid) ||
        !read_receipt(publisher.session,second) ||
        probe_message_read(publisher.session,NULL,0,&(PTOS_SOCKET_RECORD){0},0) != EAGAIN)
        return 57;
    if (probe_gemdos(0x13a, second, 0, 0, 0) != ((second << 16) | 0xff) ||
        probe_session_close(publisher.session) || probe_gemdos(0x49, stack, 0, 0, 0))
        return 58;
    return 0;
}

int x32_receipt_fault_checks(void);
int x32_receipt_fault_checks(void)
{
    int result = receipt_fault_case(FALSE);
    return result ? result : receipt_fault_case(TRUE);
}
#endif
