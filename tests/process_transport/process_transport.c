/* Native GEMDOS launch and process observation on managed kernels. */
#include "test.h"
#include <mint/mintbind.h>
#include "../../include/ptos_job.h"
#include "../../include/ptos_process.h"
#include "../../include/fpoll_abi.h"

#if defined(TEST_WITH_FPOLL_TIME64)
static int capture_bindings(PTOS_BOUND_POLLFD *bindings, long source)
{
    unsigned i;
    for (i = 0; i < 4; i++)
        bindings[i] = (PTOS_BOUND_POLLFD){ {i == 3 ? source : i, PTOS_POLL_CAPTURE_BINDING, 0}, 0 };
    return trap_1_wllll(GEMDOS_FPOLL_TIME64, (long)bindings, PTOS_POLL_BINDINGS | 4U, 0, 0) >= 0;
}

static void check_launch_stdio(PEXECVE_LAUNCH request)
{
    static const char scratch[] = "C:\\PSTDIO.TMP";
    PTOS_BOUND_POLLFD before[4], after[4];
    char bytes[3];
    long file = Fcreate(scratch, 0), pid, status;

    ptest_assert_msg(file >= 0, "create a read-write standard I/O source");
    if (file < 0) return;
    ptest_assert_msg(capture_bindings(before, file) && before[3].binding &&
                     Fwrite(file, 1, "i") == 1 && Fseek(0, file, 0) == 0,
                     "capture the caller's bindings and seed standard input");
    request.flags = PEXECVE_STDIO;
    request.process_fd = -1;
    request.stdio_fd = -1;
    pid = PexecveStart(&request);
    ptest_assert_msg(pid == -37L && Pwaitpid(-1, 1, 0) == -33L,
                     "invalid standard I/O source fails without admitting a child");
    if (pid > 0) (void)Pwaitpid((short)pid, 0, 0);

    request.stdio_fd = file;
    pid = PexecveStart(&request);
    ptest_assert_msg(pid > 0, "start a child with redirected standard I/O");
    if (pid > 0) {
        status = Pwaitpid((short)pid, 0, 0);
        ptest_assert_msg(status == pid * 65536L && Fseek(0, file, 1) == 3 &&
                         Fseek(0, file, 0) == 0 && Fread(file, sizeof(bytes), bytes) == sizeof(bytes) &&
                         bytes[0] == 'i' && bytes[1] == 'o' && bytes[2] == 'e',
                         "child handles 0, 1 and 2 use the supplied open file and share its position");
    }
    ptest_assert_msg(capture_bindings(after, file) && after[0].binding == before[0].binding &&
                     after[1].binding == before[1].binding && after[2].binding == before[2].binding &&
                     after[3].binding == before[3].binding,
                     "launch preserves the caller's standard handles and source binding");
    ptest_assert_msg(Fclose(file) == 0 && Fdelete(scratch) == 0, "release the standard I/O fixture");
}
#endif

void test_process_transport(void);
void test_process_transport(void)
{
    ptest_begin("process_transport");
    ptest_assert_msg(getpgid((pid_t)40000) == -1 && errno == ESRCH &&
                     getsid(-1) == -1 && errno == ESRCH,
                     "POSIX group and session queries report ESRCH for out-of-range PIDs");
    ptest_assert_msg(setpgid(0, -1) == -1 && errno == EINVAL,
                     "POSIX process group changes report EINVAL for invalid arguments");
    ptest_assert_msg(Ssystem(S_INQUIRE, -9L, 0L) == -32L && Ssystem(-9, 0L, 72L) == -32L,
                     "retired Ssystem process selector is neither discoverable nor callable");
#if defined(TEST_WITH_FPOLL_TIME64)
    {
        static const char path[] = "C:\\PROCXIT.TOS";
        char *argv[] = {(char *)path, "F", 0};
        char *envp[] = {0};
        PEXECVE_LAUNCH request = {0};
        PROCESS_COMPLETION completion;
        long fd, pid, status;

        ptest_assert_msg(trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_START_ATTRS, 0, sizeof(request), 0) == -40L &&
                         trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_START_ATTRS, (long)&request, -1L, 0) == -25L &&
                         trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_START_ATTRS, (long)&request+1, sizeof(request), 0) == -25L,
                         "typed launch checks extent, size and alignment before loading");
        request.path = (uint32_t)(uintptr_t)path;
        request.argv = (uint32_t)(uintptr_t)argv;
        request.envp = (uint32_t)(uintptr_t)envp;
        fd = Pfdopen();
        ptest_assert_msg(fd >= 0, "create a process observer in a headless client");
        if (fd >= 0) {
            request.process_fd = fd;
            pid = PexecveStart(&request);
            ptest_assert_msg(pid > 0 && PexecveStart(&request) == -36L,
                             "a single descriptor can bind only one process");
            if (pid > 0) {
                status = Pwaitpid((short)pid, 0, 0);
                ptest_assert_msg((status >> 16) == pid && Fread(fd, sizeof(completion), &completion) == sizeof(completion) &&
                                 completion.pid == pid && completion.state == PROCESS_COMPLETED &&
                                 completion.kind == PROCESS_COMPLETION_SIGNAL && completion.signal > 0 &&
                                 completion.status == 0,
                                 "reaping retains explicit fault completion");
            }
            ptest_assert_msg(!Fclose(fd), "close the fault observation descriptor");
        }
        argv[1] = 0;
        fd = Pfdopen();
        ptest_assert_msg(fd >= 0, "create an independent process descriptor");
        if (fd >= 0) {
            request.process_fd = fd;
            pid = PexecveStart(&request);
            ptest_assert_msg(!Fclose(fd) && pid > 0, "close the descriptor independently of PROCESS lifetime");
            if (pid > 0) {
                status = Pwaitpid((short)pid, 0, 0);
                ptest_assert_msg((status >> 16) == pid && (status & 255) == 255,
                                 "closing observation leaves public wait rights intact");
            }
        }
        fd = Pfdopen();
        ptest_assert_msg(fd >= 0, "create a detached launch observer");
        if (fd >= 0) {
            PTOS_POLLFD ready = {fd, PTOS_POLLIN, 0};
            request.process_fd = fd;
            request.flags = PEXECVE_DETACHED;
            pid = PexecveStart(&request);
            ptest_assert_msg(pid > 0 && Pwaitpid((short)pid, 1, 0) == -33L,
                             "a detached child stays outside the parent's wait domain");
            if (pid > 0)
                ptest_assert_msg(trap_1_wllll(GEMDOS_FPOLL_TIME64, (long)&ready, 1, 0, 2000) == 1 &&
                                 ready.revents == PTOS_POLLIN &&
                                 Fread(fd, sizeof(completion), &completion) == sizeof(completion) &&
                                 completion.pid == pid && completion.state == PROCESS_COMPLETED &&
                                 completion.kind == PROCESS_COMPLETION_NORMAL && completion.status == 0xffff &&
                                 Pwaitpid((short)pid, 1, 0) == -33L,
                                 "detached exit remains observable without a parent reap");
            ptest_assert_msg(!Fclose(fd), "close the detached launch observer");
        }
        argv[1] = "S";
        check_launch_stdio(request);
        argv[1] = 0;
        request.flags = 0;
        request.process_fd = -1;
        ptest_assert_msg(PexecveDefer(&request) == 0 &&
                         Pwaitpid(-1, 1, 0) == -33L,
                         "unpublished successor is outside the public wait domain");
        request.path = (uint32_t)(uintptr_t)"C:\\NOEXEC.TOS";
        ptest_assert_msg(PexecveDefer(&request) == -33L,
                         "failed deferred replacement reports the loader error");
        ptest_assert_msg(PexecveCancelDeferred() == 0 &&
                         PexecveCancelDeferred() == 0,
                         "cancel a deferred successor idempotently");
    }
#else
    ptest_assert_msg(Pfdopen() == -32L,
                     "a kernel without descriptor polling reports EINVFN");
#endif
    ptest_pass();
}
