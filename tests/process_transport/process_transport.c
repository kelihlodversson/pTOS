/* Native GEMDOS launch and process observation on managed kernels. */
#include "test.h"
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include "../../include/pexecve.h"
#include "../../include/process_fd_abi.h"

#if defined(TEST_WITH_FPOLL_TIME64)
static long launch(short mode, PEXECVE_LAUNCH *request)
{
    return trap_1_wwlll(GEMDOS_PEXECVE, mode, (long)request, sizeof(*request), 0);
}
#endif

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
        fd = trap_1_w(GEMDOS_PFDOPEN);
        ptest_assert_msg(fd >= 0, "create a process observer in a headless client");
        if (fd >= 0) {
            request.process_fd = fd;
            pid = launch(PEXECVE_START_ATTRS, &request);
            ptest_assert_msg(pid > 0 && launch(PEXECVE_START_ATTRS, &request) == -36L,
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
        fd = trap_1_w(GEMDOS_PFDOPEN);
        ptest_assert_msg(fd >= 0, "create an independent process descriptor");
        if (fd >= 0) {
            request.process_fd = fd;
            pid = launch(PEXECVE_START_ATTRS, &request);
            ptest_assert_msg(!Fclose(fd) && pid > 0, "close the descriptor independently of PROCESS lifetime");
            if (pid > 0) {
                status = Pwaitpid((short)pid, 0, 0);
                ptest_assert_msg((status >> 16) == pid && (status & 255) == 255,
                                 "closing observation leaves public wait rights intact");
            }
        }
        request.process_fd = -1;
        ptest_assert_msg(launch(PEXECVE_DEFER_ATTRS, &request) == 0 &&
                         Pwaitpid(-1, 1, 0) == -33L,
                         "unpublished successor is outside the public wait domain");
        request.path = (uint32_t)(uintptr_t)"C:\\NOEXEC.TOS";
        ptest_assert_msg(launch(PEXECVE_DEFER_ATTRS, &request) == -33L,
                         "failed deferred replacement reports the loader error");
        ptest_assert_msg(trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_CANCEL_DEFERRED, 0, 0, 0) == 0 &&
                         trap_1_wwlll(GEMDOS_PEXECVE, PEXECVE_CANCEL_DEFERRED, 0, 0, 0) == 0,
                         "cancel a deferred successor idempotently");
    }
#else
    ptest_assert_msg(trap_1_w(GEMDOS_PFDOPEN) == -32L,
                     "a kernel without descriptor polling reports EINVFN");
#endif
    ptest_pass();
}
