/* Native GEMDOS launch and process observation on managed kernels. */
#include "test.h"
#include <mint/mintbind.h>
#include "../../include/ptos_process.h"
#include "../../include/fpoll_abi.h"

void test_process_transport(void);
void test_process_transport(void)
{
    ptest_begin("process_transport");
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
