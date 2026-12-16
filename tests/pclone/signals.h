/* Exercise the published MiNT trap numbers on a real user return. */
#include "../../include/mintsignal.h"
#include "../../include/job_control.h"

static volatile unsigned caught_signals, last_signal;
static void catch_signal(long signal)
{
    last_signal = signal;
    caught_signals++;
}

#if defined(TEST_WITH_FPOLL_TIME64)
#if defined(__mc68000__) && defined(TEST_WITH_MMAP)
static long alarm_trap_on_stack(unsigned short *frame)
{
    register long result __asm__("d0");

    __asm__ volatile (
        "move.l %%sp,%%a3\n\t"
        "move.l %1,%%sp\n\t"
        "trap #1\n\t"
        "move.l %%a3,%%sp"
        : "=d" (result) : "a" (frame)
        : "d1", "d2", "a0", "a1", "a2", "a3", "cc", "memory");
    return result;
}

static void test_truncated_alarm_traps(void)
{
    long mapping = clone_test_sys6(GEMDOS_MMAP, 0, 8192, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    ptest_assert_msg(mapping > 0, "allocate a trap argument buffer with a guard page");
    if (mapping <= 0)
        return;
    if (clone_test_sys6(GEMDOS_MPROT, mapping + 4096, 4096, PROT_NONE, 0, 0, 0) == 0) {
        unsigned short *end = (unsigned short *)(mapping + 4096);

        ptest_assert_msg(Tmalarm(20000) == 0, "arm the alarm before truncated calls");
        end[-1] = GEMDOS_TALARM;
        ptest_assert_msg(alarm_trap_on_stack(end - 1) == -40, "Talarm requires its full duration");
        end[-1] = GEMDOS_TMALARM;
        ptest_assert_msg(alarm_trap_on_stack(end - 1) == -40 && Tmalarm(0) > 0,
                         "a truncated Tmalarm leaves the alarm armed");
        end[-2] = GEMDOS_TSETITIMER;
        end[-1] = MINT_ITIMER_REAL;
        ptest_assert_msg(alarm_trap_on_stack(end - 2) == -40,
                         "Tsetitimer requires all four pointer arguments");
    } else {
        ptest_assert_msg(0, "protect the guard page after the trap arguments");
    }
    ptest_assert_msg(clone_test_sys6(GEMDOS_MUNMAP, mapping, 8192, 0, 0, 0, 0) == 0,
                     "release the trap argument buffer and guard page");
}
#endif

static void test_signal_alarm(void)
{
    const unsigned long alarm = 1UL << MINT_SIGALRM;
    long interval = 0, value = 0, old_interval, old_value;
    unsigned attempt;

    caught_signals = last_signal = 0;
    ptest_assert_msg(Psignal(MINT_SIGALRM, (long)catch_signal) == MINT_SIG_DFL,
                     "install the alarm handler");
    ptest_assert_msg(Talarm(20) == 0 && Tmalarm(-1) > 0 && Talarm(0) > 0 &&
                     Tmalarm(-1) == 0, "second and millisecond calls share a cancellable alarm");

    Psigblock(alarm);
    ptest_assert_msg(Tmalarm(25) == 0 && poll64(NULL, 0, 100) == 0 &&
                     Tmalarm(-1) == 0 && (Psigpending() & alarm) && !caught_signals,
                     "one-shot expiry remains pending while SIGALRM is masked");
    Psigsetmask(0);
    ptest_assert_msg(caught_signals == 1 && last_signal == MINT_SIGALRM,
                     "unmasking delivers the queued alarm once");

    caught_signals = 0;
    value = 35;
    ptest_assert_msg(Tsetitimer(MINT_ITIMER_REAL, &interval, &value, NULL, NULL) == 0 &&
                     poll64(NULL, 0, 500) == -128 && caught_signals == 1,
                     "an interval timer with zero reload interrupts a blocked poll once");
    ptest_assert_msg(poll64(NULL, 0, 100) == 0 && caught_signals == 1,
                     "the one-shot interval timer remains disarmed");

    interval = 40;
    value = 25;
    caught_signals = 0;
    ptest_assert_msg(Tsetitimer(MINT_ITIMER_REAL, &interval, &value, NULL, NULL) == 0,
                     "arm a periodic real-time timer");
    for (attempt = 0; attempt < 8 && caught_signals < 3; attempt++)
        (void)poll64(NULL, 0, 80);
    ptest_assert_msg(caught_signals >= 3 && last_signal == MINT_SIGALRM,
                     "periodic expiry rearms and delivers SIGALRM");
    value = 0;
    ptest_assert_msg(Tsetitimer(MINT_ITIMER_REAL, NULL, &value, &old_interval, &old_value) == 0 &&
                     old_interval == interval && old_value >= 0,
                     "disarm the periodic timer and return its prior settings");
    ptest_assert_msg(Tsetitimer(MINT_ITIMER_REAL, NULL, NULL, NULL, &old_value) == 0 &&
                     old_value == 0 && poll64(NULL, 0, 100) == 0,
                     "query a disarmed timer without rearming it");

    value = 20000;
    ptest_assert_msg(Tsetitimer(MINT_ITIMER_REAL, NULL, &value, NULL, NULL) == 0 &&
                     Tsetitimer(MINT_ITIMER_REAL, NULL, NULL, NULL, (long *)1) == -40 &&
                     Tsetitimer(MINT_ITIMER_REAL, NULL, NULL, NULL, &old_value) == 0 &&
                     old_value > 0, "an invalid output pointer preserves the active timer");
    value = 0;
    Tsetitimer(MINT_ITIMER_REAL, &value, &value, NULL, NULL);
    Tmalarm(0);
#if defined(__mc68000__) && defined(TEST_WITH_MMAP)
    test_truncated_alarm_traps();
#endif
    Psignal(MINT_SIGALRM, MINT_SIG_DFL);
}
#endif

#if defined(TEST_WITH_FPIPE)
static volatile long signal_read_result;
static mint_socket_fd_t signal_pipe_fds[2];
static long signal_poll_target;

static void signal_blocked_reader(void *argument)
{
    char byte;

    (void)argument;
    if (Fclose(signal_pipe_fds[1]))
        Pterm(91);
    signal_read_result = Fread(signal_pipe_fds[0], 1, &byte);
}

static void signal_poll_producer(void *argument)
{
    char byte = 'r';

    (void)argument;
    if (poll64(NULL, 0, 40) ||
        Fwrite(signal_pipe_fds[1], 1, &byte) != 1 ||
        Pkill(signal_poll_target, MINT_SIGUSR1))
        Pterm(91);
}

static void test_signal_poll(void *stack, long pid)
{
    PTOS_POLLFD fd = {0, PTOS_POLLIN, 0};
    int32_t child = 0;
    char byte;

    if (Fpipe(signal_pipe_fds)) {
        ptest_assert_msg(0, "prepare the signal and poll readiness fixture");
        return;
    }
    fd.fd = signal_pipe_fds[0];
    caught_signals = 0;
    signal_poll_target = pid;
    if (launch_entry(signal_poll_producer, CLONE_VM | CLONE_COPY_ALL_HANDLES,
                     stack, &child, NULL) > 0) {
        ptest_assert_msg(poll64(&fd, 1, 2000) == 1 && fd.revents == PTOS_POLLIN &&
                         Fread(signal_pipe_fds[0], 1, &byte) == 1 && byte == 'r',
                         "readable data wins when a caught signal wakes poll");
        ptest_assert_msg(Pwaitpid(child, 0, 0) == ((long)child << 16) &&
                         caught_signals == 1,
                         "poll readiness preserves pending signal delivery");
    } else {
        ptest_assert_msg(0, "launch an independent signal and poll producer");
    }
    Fclose(signal_pipe_fds[0]);
    Fclose(signal_pipe_fds[1]);
}

static void signal_broken_writer(void *argument)
{
    mint_socket_fd_t fds[2];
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
static int signal_spinner_alarm;
static volatile unsigned long signal_spinner_ticks;

static void signal_spin(void *argument)
{
    (void)argument;
    if (signal_spinner_alarm) {
        if (Psignal(MINT_SIGALRM, MINT_SIG_DFL) < 0 ||
            Tmalarm(signal_spinner_alarm == 2 ? 750 : 200) < 0)
            Pterm(91);
    } else {
        if (Psetuid(1234) != 1234) Pterm(91);
        Psigblock(1UL << MINT_SIGKILL);
    }
    signal_spinner_started = 1;
    while (!signal_spinner_release)
        signal_spinner_ticks++;
    Pterm(92);
}

static void test_signal_spinner(int alarm)
{
    long stack = Malloc(RUNNABLE_STACK_SIZE);
    int32_t child = 0;
    long status, expected;
    unsigned long ticks;
    unsigned turn;

    ptest_assert_msg(stack > 0, "allocate a stack for the preempted process");
    if (stack <= 0)
        return;
    signal_spinner_started = signal_spinner_release = 0;
    signal_spinner_alarm = alarm;
    signal_spinner_ticks = 0;
    if (launch_entry(signal_spin, CLONE_VM, (void *)stack, &child, NULL) > 0) {
        expected = ((long)child << 16) | ((alarm ? MINT_SIGALRM : MINT_SIGKILL) << 8);
        for (turn = 0; turn < 40 && !signal_spinner_started; turn++)
            if (poll64(NULL, 0, 50)) break;
        ptest_assert_msg(signal_spinner_started,
                         "observe a preempted compute-only PROCESS");
        if (!alarm) {
            long denied, euid = Pseteuid(2345);
            denied = Pkill(child, 0);
            ptest_assert_msg(Pseteuid(0) == 0 && euid == 2345 && denied == -36,
                             "reject signaling a PROCESS with unrelated credentials");
            ptest_assert_msg(Psetpgrp(child, 0) == child && Psetpgrp(child, -1) == child,
                             "the classic WORD ABI moves a live child to its own process group");
        }
        if (alarm != 1) {
            long selector = alarm ? child : -child;
            ptest_assert_msg(Pkill(selector, MINT_SIGSTOP) == 0 &&
                             Pwaitpid(selector, PTOS_WAIT_UNTRACED, 0) ==
                                 (((long)child << 16) | PTOS_WAIT_STOPPED(MINT_SIGSTOP)),
                             "stop a compute-only job and wait for its stop status");
            ticks = signal_spinner_ticks;
            ptest_assert_msg(poll64(NULL, 0, alarm ? 950 : 60) == 0 && ticks == signal_spinner_ticks &&
                             Pwaitpid(selector, PTOS_WAIT_UNTRACED | PTOS_WAIT_NOHANG, 0) == 0,
                             "the stopped child cannot run and its status is consumed once");
            ptest_assert_msg(Pkill(selector, MINT_SIGCONT) == 0,
                             "resume a compute-only job");
            if (!alarm)
                ptest_assert_msg(Pwaitpid(selector, PTOS_WAIT_CONTINUED, 0) ==
                                     (((long)child << 16) | PTOS_WAIT_RESUMED),
                                 "wait by process group for the continue transition");
        }
        if (!alarm) {
            ptest_assert_msg(Psignal(MINT_SIGKILL, MINT_SIG_IGN) == -36,
                             "SIGKILL cannot be ignored");
            ptest_assert_msg(Pkill(child, MINT_SIGKILL) == 0,
                             "send SIGKILL while the child is in its compute loop");
        }
        /* Completion may lag dispatch and teardown. Keep the spinner in
         * user code until completion or the bounded test fallback. */
        status = 0;
        for (turn = 0; turn < 40; turn++) {
            status = Pwaitpid(child, 1, 0);
            if (status || poll64(NULL, 0, 50)) break;
        }
        signal_spinner_release = 1;
        if (status == 0)
            Pwaitpid(child, 0, 0);
        ptest_assert_msg(status == expected, alarm ?
                         "default SIGALRM terminates the child without another syscall" :
                         "SIGKILL reaches a compute-only preempted process without another syscall");
    } else {
        ptest_assert_msg(0, "launch the compute-only signal target");
    }
    ptest_assert_msg(Mfree((void *)stack) == 0, "release the killed process's stack");
}
#endif

#if defined(TEST_WITH_MMAP)
static void test_lazy_signal_handler(long pid)
{
    static const char name[] = "SIGHAND.TMP";
#if defined(__x86_64__)
    static const unsigned char code[] = {0xc3}; /* ret */
#elif defined(__arm__)
    static const unsigned char code[] = {0x1e, 0xff, 0x2f, 0xe1}; /* bx lr */
#else
    static const unsigned char code[] = {0x4e, 0x75}; /* rts */
#endif
    long file = Fcreate(name, 0), mapping = -1;

    if (file >= 0 && Fwrite((short)file, sizeof(code), code) == sizeof(code))
        mapping = clone_test_sys6(GEMDOS_MMAP, 0, 4096, PROT_READ, MAP_PRIVATE, file, 0);
    ptest_assert_msg(mapping > 0, "map a fresh lazy signal handler");
    if (mapping > 0) {
        ptest_assert_msg(Psignal(MINT_SIGUSR2, mapping) == -40,
                         "read permission alone cannot authorize a signal handler");
        if (clone_test_sys6(GEMDOS_MPROT, mapping, 4096, PROT_READ | PROT_EXEC, 0, 0, 0) == 0 &&
            Psignal(MINT_SIGUSR2, mapping) == MINT_SIG_DFL) {
            ptest_assert_msg(Pkill(pid, MINT_SIGUSR2) == 0 &&
                             Psignal(MINT_SIGUSR2, MINT_SIG_DFL) == mapping,
                             "deliver to a lazy executable mapping and restore the caller");
        } else {
            ptest_assert_msg(0, "register a valid executable handler before first touch");
        }
        ptest_assert_msg(clone_test_sys6(GEMDOS_MUNMAP, mapping, 4096, 0, 0, 0, 0) == 0,
                         "release the lazy handler mapping after return");
    }
    if (file >= 0) {
        Fclose((short)file);
        Fdelete(name);
    }
}
#endif

static void test_signals(void)
{
    static const unsigned long usr1 = 1UL << MINT_SIGUSR1;
    MINT_SIGACTION action = {0}, previous = {0};
    long pid = Pgetpid();
    int failures = ptest_failures();

    ptest_begin("MiNT signals");
    ptest_assert_msg(Pkill(pid, 0) == 0 && Pkill(pid, MINT_NSIG) == -64 &&
                     Pkill(pid, -1) == -64, "MiNT Pkill signal range and existence probe");
    ptest_assert_msg(trap_1_w(GEMDOS_PSIGRETURN) == -36,
                     "stray Psigreturn cannot restore a user image");
    action.handler = (unsigned long)catch_signal;
    action.mask = 1UL << MINT_SIGUSR2;
    action.flags = MINT_SA_RESETHAND | MINT_SA_NODEFER;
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
                     previous.handler == MINT_SIG_DFL && previous.mask == action.mask &&
                     previous.flags == MINT_SA_NODEFER,
                     "one-shot disposition resets the handler and preserves the other action fields");

#if defined(TEST_WITH_FPOLL_TIME64)
    test_signal_alarm();
#endif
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
                    ptest_assert_msg(0, "launch a signal-interruptible pipe reader");
                }
                Fclose(signal_pipe_fds[0]);
                if (signal_pipe_fds[1] >= 0)
                    Fclose(signal_pipe_fds[1]);
            } else {
                ptest_assert_msg(0, "prepare the signal pipe reader");
            }
            test_signal_poll((void *)stack, pid);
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
                ptest_assert_msg(0, "launch the default SIGPIPE writer");
            }
            Psignal(MINT_SIGCHLD, MINT_SIG_DFL);
            ptest_assert_msg(Mfree((void *)stack) == 0,
                             "signal death and return both release the user stack");
        }
    }
#endif
#if defined(TEST_WITH_MMAP)
    test_lazy_signal_handler(pid);
#endif
#if defined(TEST_WITH_PREEMPTION) && defined(TEST_WITH_FPOLL_TIME64)
    test_signal_spinner(0);
    test_signal_spinner(1);
    test_signal_spinner(2);
#endif
    ptest_pass();
    if (ptest_failures() == failures)
        conws("native MiNT signal masks, delivery and return: PASS\r\n");
}
