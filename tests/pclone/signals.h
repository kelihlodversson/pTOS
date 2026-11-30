/* Exercise the published MiNT trap numbers on a real user return. */
#include "../../include/mintsignal.h"

static volatile unsigned caught_signals, last_signal;
static void catch_signal(long signal)
{
    last_signal = signal;
    caught_signals++;
}

#if defined(TEST_WITH_FPIPE)
static volatile long signal_read_result;
static short signal_pipe_fds[2];

static void signal_blocked_reader(void *argument)
{
    char byte;

    (void)argument;
    if (Fclose(signal_pipe_fds[1]))
        Pterm(91);
    signal_read_result = Fread(signal_pipe_fds[0], 1, &byte);
}

static void signal_broken_writer(void *argument)
{
    short fds[2];
    char byte = 's';

    (void)argument;
    if (Psignal(MINT_SIGPIPE, MINT_SIG_DFL) < 0 || Fpipe(fds) || Fclose(fds[0]))
        Pterm(91);
    (void)Fwrite(fds[1], 1, &byte);
    Pterm(92);
}
#endif

#if defined(TEST_WITH_PREEMPTION) && defined(TEST_WITH_FPOLL_TIME64)
static volatile int signal_spinner_started, signal_spinner_release;

static void signal_spin(void *argument)
{
    (void)argument;
    Psigblock(1UL << MINT_SIGKILL);
    signal_spinner_started = 1;
    while (!signal_spinner_release)
        ;
    Pterm(92);
}

static void test_signal_kill(void)
{
    long stack = Malloc(RUNNABLE_STACK_SIZE);
    int32_t child = 0;
    long status, expected;

    ptest_assert_msg(stack > 0, "allocate a stack for the preempted process");
    if (stack <= 0)
        return;
    signal_spinner_started = signal_spinner_release = 0;
    if (launch_entry(signal_spin, CLONE_VM, (void *)stack, &child, NULL) > 0) {
        expected = ((long)child << 16) | (MINT_SIGKILL << 8);
        ptest_assert_msg(poll64(NULL, 0, 60) == 0 && signal_spinner_started,
                         "observe a preempted compute-only PROCESS");
        ptest_assert_msg(Psignal(MINT_SIGKILL, MINT_SIG_IGN) == -36 &&
                         Pkill(child, MINT_SIGKILL) == 0,
                         "SIGKILL cannot be ignored or masked");
        poll64(NULL, 0, 60);
        status = Pwaitpid(child, 1, 0);
        signal_spinner_release = 1;
        if (status == 0)
            Pwaitpid(child, 0, 0);
        ptest_assert_msg(status == expected,
                         "SIGKILL reaches a compute-only preempted process without another syscall");
    } else {
        ptest_fail("launch the compute-only signal target");
    }
    ptest_assert_msg(Mfree((void *)stack) == 0, "release the killed process's stack");
}
#endif

static void test_signals(void)
{
    static const unsigned long usr1 = 1UL << MINT_SIGUSR1;
    MINT_SIGACTION action = {0}, previous = {0};
    long pid = Pgetpid();
    int failures = ptest_failures();

    ptest_assert_msg(Pkill(pid, 0) == 0 && Pkill(pid, MINT_NSIG) == -64 &&
                     Pkill(pid, -1) == -64, "MiNT Pkill signal range and existence probe");
    ptest_assert_msg(trap_1_w(GEMDOS_PSIGRETURN) == -36,
                     "stray Psigreturn cannot restore a user image");
    action.handler = (unsigned long)catch_signal;
    action.mask = 1UL << MINT_SIGUSR2;
    action.flags = MINT_SA_RESETHAND;
    caught_signals = last_signal = 0;
    ptest_assert_msg(Psigaction(MINT_SIGUSR1, &action, &previous) == 0 &&
                     previous.handler == MINT_SIG_DFL && previous.mask == 0 &&
                     previous.flags == 0, "install the packed MiNT sigaction without changing the prior action");
    ptest_assert_msg(Psigblock(usr1) == 0 && Pkill(pid, MINT_SIGUSR1) == 0 &&
                     Pkill(pid, MINT_SIGUSR1) == 0 && Psigpending() == (long)usr1 &&
                     caught_signals == 0, "masked ordinary signals coalesce");
    Psigpause(0);
    ptest_assert_msg(caught_signals == 1 && last_signal == MINT_SIGUSR1 &&
                     Psigpending() == 0 && Psigsetmask(0) == (long)usr1,
                     "Psigpause delivers with the temporary mask and restores the original mask");
    ptest_assert_msg(Psigaction(MINT_SIGUSR1, 0, &previous) == 0 &&
                     previous.handler == MINT_SIG_DFL && previous.flags == 0,
                     "one-shot disposition resets before entering the handler");

#if defined(TEST_WITH_FPIPE)
    {
        long stack = Malloc(RUNNABLE_STACK_SIZE);
        int32_t child = 0;

        ptest_assert_msg(stack > 0, "allocate a stack for signal wait and completion checks");
        if (stack > 0) {
            if (Psignal(MINT_SIGUSR1, (long)catch_signal) >= 0 && !Fpipe(signal_pipe_fds)) {
                if (launch_entry(signal_blocked_reader, CLONE_VM | CLONE_COPY_ALL_HANDLES,
                                 (void *)stack, &child, NULL) > 0) {
                    caught_signals = 0;
                    signal_read_result = 1;
                    /* The reader can only finish on a signal or a terminal
                     * endpoint. The parent retains its writer across the wait. */
                    ptest_assert_msg(poll64(NULL, 0, 60) == 0 &&
                                     Pkill(child, MINT_SIGUSR1) == 0,
                                     "send a signal to an independent blocked PROCESS");
                    ptest_assert_msg(poll64(NULL, 0, 60) == 0 &&
                                     signal_read_result == -128 && caught_signals == 1,
                                     "signal wakes pipe read with EINTR and runs the inherited handler");
                    /* EOF releases the reader even if interrupted wakeup broke. */
                    Fclose(signal_pipe_fds[1]);
                    signal_pipe_fds[1] = -1;
                    ptest_assert_msg(Pwaitpid(child, 0, 0) == ((long)child << 16),
                                     "reap the signal-interrupted reader");
                } else {
                    ptest_fail("launch a signal-interruptible pipe reader");
                }
                Fclose(signal_pipe_fds[0]);
                if (signal_pipe_fds[1] >= 0)
                    Fclose(signal_pipe_fds[1]);
            } else {
                ptest_fail("prepare the signal pipe reader");
            }
            Psignal(MINT_SIGUSR1, MINT_SIG_DFL);
            caught_signals = 0;
            Psignal(MINT_SIGCHLD, (long)catch_signal);
            if (launch_entry(signal_broken_writer, CLONE_VM, (void *)stack, &child, NULL) > 0) {
                ptest_assert_msg(Pwaitpid(child, 0, 0) ==
                                 (((long)child << 16) | (MINT_SIGPIPE << 8)),
                                 "default SIGPIPE terminates a PROCESS with the MiNT signal status");
                ptest_assert_msg(caught_signals == 1 && last_signal == MINT_SIGCHLD,
                                 "terminal PROCESS publication posts SIGCHLD to its parent");
            } else {
                ptest_fail("launch the default SIGPIPE writer");
            }
            Psignal(MINT_SIGCHLD, MINT_SIG_DFL);
            ptest_assert_msg(Mfree((void *)stack) == 0,
                             "signal death and return both release the user stack");
        }
    }
#endif
#if defined(TEST_WITH_PREEMPTION) && defined(TEST_WITH_FPOLL_TIME64)
    test_signal_kill();
#endif
    ptest_pass();
    if (ptest_failures() == failures)
        conws("native MiNT signal masks, delivery and return: PASS\r\n");
}
