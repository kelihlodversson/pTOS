/* Exercise actual GEMDOS pipes in the managed native worker. */
#include "../../include/fpipe.h"
#include "../../include/mintsignal.h"

static unsigned char pipe_fill[4096], pipe_drain[4096];
static short pipe_fds[2];
static short pipe_child_writer;
static volatile int pipe_peer_result;
static struct {
    void *stack;
    short fds[2];
    volatile int entered, returned;
} pipe_cancel;

static void pipe_peer_write(void *argument)
{
    char byte = 'x';

    (void)argument;
    pipe_peer_result = Fwrite(pipe_child_writer, 1, &byte);
    if (Fclose(pipe_child_writer))
        pipe_peer_result = -1;
}

static void pipe_peer_drain(void *argument)
{
    char byte;

    (void)argument;
    pipe_peer_result = Fread(pipe_fds[0], 1, &byte) == 1 && byte == 'p';
}

static void pipe_cancel_waiter(void *argument)
{
    char byte;

    (void)argument;
    pipe_cancel.entered = 1;
    Fread(pipe_cancel.fds[0], 1, &byte);
    pipe_cancel.returned = 1;
}

static void pipe_cancel_group(void *argument)
{
    int32_t tid;
    short status = 73;

    (void)argument;
    if (Fpipe(pipe_cancel.fds) ||
        launch_entry(pipe_cancel_waiter, CLONE_VM | CLONE_SAME_PROCESS,
                     pipe_cancel.stack, NULL, &tid) <= 0 ||
        poll64(NULL, 0, 50) || !pipe_cancel.entered || pipe_cancel.returned)
        status = 91;
    /* The reader may already be blocked with this process's writer open. */
    (void)term_group(status);
}

static void test_pipe_cancellation(void *group_stack)
{
    long stack = Malloc(RUNNABLE_STACK_SIZE);
    int32_t pid = 0;
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
    MAPPING_LIFETIME_SNAPSHOT before, after;
    int baseline;
#endif

    ptest_assert_msg(stack > 0, "allocate a cancellation waiter stack");
    if (stack <= 0)
        return;
    pipe_cancel.stack = (void *)stack;
    pipe_cancel.entered = pipe_cancel.returned = 0;
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
    baseline = mlt_snapshot(&before) == 0;
#endif
    if (launch_entry(pipe_cancel_group, CLONE_VM | CLONE_COPY_CWD, group_stack, &pid, NULL) > 0) {
        ptest_assert_msg(Pwaitpid(pid, 0, 0) == (((long)pid << 16) | 73) &&
                         pipe_cancel.entered && !pipe_cancel.returned,
                         "group exit cancels a blocked read before USER return");
#if defined(TEST_WITH_PRIVATE_CLONE_TEST) && defined(TEST_WITH_MMAP)
        ptest_assert_msg(baseline && mlt_snapshot(&after) == 0 &&
                         before.value[MLT_SFT_SLOTS] == after.value[MLT_SFT_SLOTS] &&
                         before.value[MLT_SFT_REFS] == after.value[MLT_SFT_REFS],
                         "cancellation releases both pipe descriptions and the retained I/O pin");
#endif
    } else {
        ptest_fail("launch the pipe cancellation group");
    }
    ptest_assert_msg(Mfree((void *)stack) == 0, "cancellation releases the reader's stack hold");
}

static void test_pipe_exhaustion(short source)
{
    short aliases[96];
    short failed[2] = {0x1234, 0x5678};
    unsigned count = 0;
    long fd, free_slot;

    while (count < sizeof(aliases) / sizeof(aliases[0])) {
        fd = Fdup(source);
        if (fd < 0)
            break;
        aliases[count++] = (short)fd;
    }
    ptest_assert_msg(count && count < sizeof(aliases) / sizeof(aliases[0]),
                     "saturate the managed descriptor table");
    if (count && count < sizeof(aliases) / sizeof(aliases[0])) {
        free_slot = aliases[--count];
        ptest_assert_msg(Fclose((short)free_slot) == 0, "leave room for one pipe end");
        ptest_assert_msg(Fpipe(failed) == -35L && failed[0] == 0x1234 && failed[1] == 0x5678,
                         "failed second publication preserves both output words");
        fd = Fdup(source);
        ptest_assert_msg(fd == free_slot, "failed creation returns its first descriptor");
        if (fd >= 0)
            Fclose((short)fd);
    }
    while (count)
        Fclose(aliases[--count]);
}

static void test_pipe_console(void)
{
    char line[] = {4, 99, '?', '?', '?', '?'};
    static const char data[] = "ab\r\nx";
    char next = 0;
    long input = Fdup(0);

    ptest_assert_msg(input >= 0, "save console input before pipe redirection");
    if (input < 0)
        return;
    if (Fwrite(pipe_fds[1], sizeof(data) - 1, data) == sizeof(data) - 1 &&
        Fforce(0, pipe_fds[0]) == 0) {
        Cconrs(line);
        ptest_assert_msg(line[1] == 2 && !memcmp(line + 2, "ab\r?", 4) &&
                         Fread(pipe_fds[0], 1, &next) == 1 && next == 'x',
                         "redirected Cconrs stores CR after the count and discards LF");
        ptest_assert_msg(Fforce(0, (short)input) == 0, "restore console input");
    } else {
        ptest_fail("redirect the prepared pipe to console input");
    }
    Fclose((short)input);
}

static void test_fpipe(void)
{
    PTOS_POLLFD fds[2];
    char byte = 'p';
    long writer, stack, bytes, result;
    int32_t pid = 0, tid = 0, status = -1;
    unsigned i;
    int failures = ptest_failures();

    ptest_begin("Fpipe FreeMiNT ABI and descriptor ownership");
    ptest_assert_msg(Fpipe((void *)0) == -40L &&
                     Fpipe((void *)0x80001000UL) == -40L, "validate descriptor output first");
    result = Fpipe(pipe_fds);
    ptest_assert_msg(result == 0 && pipe_fds[0] >= 0 && pipe_fds[1] >= 0 &&
                     pipe_fds[0] != pipe_fds[1], "read descriptor first, write descriptor second");
    if (result)
        return;
    fds[0] = (PTOS_POLLFD){pipe_fds[0], PTOS_POLLIN | PTOS_POLLOUT, 0};
    fds[1] = (PTOS_POLLFD){pipe_fds[1], PTOS_POLLIN | PTOS_POLLOUT, 0};
    ptest_assert_msg(Fcntl(pipe_fds[0], 0, 3) == 0 && Fcntl(pipe_fds[1], 0, 3) == 1 &&
                     Fwrite(pipe_fds[0], 1, &byte) == -36L &&
                     Fread(pipe_fds[1], 1, &byte) == -36L && Fseek(0, pipe_fds[0], 0) == -6L,
                     "enforce access direction and stream seek error");
    ptest_assert_msg(poll64(fds, 2, 0) == 1 && !fds[0].revents && fds[1].revents == PTOS_POLLOUT,
                     "empty pipe is only writable");
    ptest_assert_msg(Fcntl(pipe_fds[0], GEMDOS_O_NDELAY, GEMDOS_F_SETFL) == 0 &&
                     Fread(pipe_fds[0], 1, &byte) == -326L &&
                     Fcntl(pipe_fds[0], 0, GEMDOS_F_SETFL) == 0,
                     "an empty nonblocking read reports EAGAIN");
    test_pipe_exhaustion(pipe_fds[0]);
    test_pipe_console();

    writer = Fdup(pipe_fds[1]);
    ptest_assert_msg(writer >= 0 && Fcntl((short)writer, GEMDOS_O_NDELAY, GEMDOS_F_SETFL) == 0 &&
                     Fcntl(pipe_fds[1], 0, 3) == (1 | GEMDOS_O_NDELAY),
                     "nonblocking mode belongs to the shared open description");
    if (writer < 0)
        goto done;
    for (i = 0; i < sizeof(pipe_fill); i++)
        pipe_fill[i] = (unsigned char)(i % 251);
    ptest_assert_msg(Fwrite((short)writer, sizeof(pipe_fill), pipe_fill) == sizeof(pipe_fill) &&
                     Fwrite((short)writer, 1, &byte) == -326L &&
                     Fcntl(pipe_fds[0], (long)(uintptr_t)&bytes, GEMDOS_FIONREAD) == 0 &&
                     bytes == sizeof(pipe_fill), "full pipe applies backpressure and reports bytes");
    ptest_assert_msg(poll64(fds, 2, 0) == 1 && fds[0].revents == PTOS_POLLIN && !fds[1].revents,
                     "full pipe is only readable");
    ptest_assert_msg(Fread(pipe_fds[0], 13, pipe_drain) == 13 &&
                     Fwrite((short)writer, sizeof(pipe_fill), pipe_fill) == 13 &&
                     Fread(pipe_fds[0], sizeof(pipe_drain), pipe_drain) == sizeof(pipe_drain) &&
                     !memcmp(pipe_drain, pipe_fill + 13, sizeof(pipe_fill) - 13) &&
                     !memcmp(pipe_drain + sizeof(pipe_fill) - 13, pipe_fill, 13),
                     "short nonblocking write and ring wrap retain byte order");
    ptest_assert_msg(Fclose((short)writer) == 0 && Fcntl(pipe_fds[1], 0, GEMDOS_F_SETFL) == 0,
                     "close a writer alias without closing its endpoint");

    stack = Malloc(RUNNABLE_STACK_SIZE);
    ptest_assert_msg(stack > 0, "allocate a pipe worker stack");
    if (stack <= 0)
        goto done;
    memset(pipe_fill, 'p', sizeof(pipe_fill));
    result = Fwrite(pipe_fds[1], sizeof(pipe_fill), pipe_fill);
    ptest_assert_msg(result == sizeof(pipe_fill), "fill the blocking writer");
    pipe_peer_result = 0;
    if (result == sizeof(pipe_fill) &&
        launch_entry(pipe_peer_drain, CLONE_VM | CLONE_SAME_PROCESS, (void *)stack, NULL, &tid) > 0) {
        ptest_assert_msg(Fwrite(pipe_fds[1], 1, &byte) == 1,
                         "blocked writer resumes after its sibling frees space");
        ptest_assert_msg(join_tid(tid, &status) == 0 && status == 0 && pipe_peer_result == 1,
                         "reap the pipe reader and verify the drained byte");
    } else {
        ptest_fail("launch the pipe reader sibling");
    }
    ptest_assert_msg(Fread(pipe_fds[0], sizeof(pipe_drain), pipe_drain) == sizeof(pipe_drain),
                     "drain the pipe");

    pipe_child_writer = Fdup(pipe_fds[1]);
    if (pipe_child_writer >= 0 &&
        launch_entry(pipe_peer_write, CLONE_VM | CLONE_SAME_PROCESS, (void *)stack, NULL, &tid) > 0) {
        ptest_assert_msg(poll64(fds, 1, 2000) == 1 && fds[0].revents == PTOS_POLLIN &&
                         Fread(pipe_fds[0], 1, &byte) == 1 && byte == 'x',
                         "write wakes a blocked Fpoll on the other end");
        ptest_assert_msg(join_tid(tid, &status) == 0 && status == 0, "reap the pipe poll producer");
    } else {
        if (pipe_child_writer >= 0)
            Fclose(pipe_child_writer);
        ptest_fail("launch the pipe poll producer");
    }

    pipe_child_writer = pipe_fds[1];
    pipe_peer_result = 0;
    result = launch_entry(pipe_peer_write, CLONE_VM | CLONE_COPY_ALL_HANDLES,
                          (void *)stack, &pid, NULL);
    ptest_assert_msg(result > 0 && pid > 0, "inherit the two ends in a separate PROCESS");
    if (result > 0 && pid > 0) {
        ptest_assert_msg(Fclose(pipe_fds[1]) == 0, "close the parent's writer before the child");
        pipe_fds[1] = -1;
        ptest_assert_msg(Fread(pipe_fds[0], 1, &byte) == 1 && byte == 'x',
                         "blocked reader receives bytes from the inherited writer");
        ptest_assert_msg(Pwaitpid(pid, 0, 0) == ((long)pid << 16) && pipe_peer_result == 1,
                         "reap the separate PROCESS with its exact pipe references");
        ptest_assert_msg(poll64(fds, 1, 0) == 1 &&
                         fds[0].revents == (PTOS_POLLIN | PTOS_POLLHUP) &&
                         Fread(pipe_fds[0], 1, &byte) == 0 &&
                         Fcntl(pipe_fds[0], (long)(uintptr_t)&bytes, GEMDOS_FIONREAD) == 0 &&
                         bytes == 0x7fffffffL,
                         "final writer close produces EOF and hangup");
    }
    test_pipe_cancellation((void *)stack);
    ptest_assert_msg(Mfree((void *)stack) == 0, "release pipe worker stack");

done:
    Fclose(pipe_fds[0]);
    if (pipe_fds[1] >= 0)
        Fclose(pipe_fds[1]);
    result = Fpipe(pipe_fds);
    ptest_assert_msg(result == 0, "create a fresh pipe after teardown");
    if (!result) {
#if defined(TEST_WITH_SIGNALS)
        long old_handler = Psignal(MINT_SIGPIPE, MINT_SIG_IGN);
#endif
        Fclose(pipe_fds[0]);
        fds[1] = (PTOS_POLLFD){pipe_fds[1], PTOS_POLLOUT, 0};
        ptest_assert_msg(Fwrite(pipe_fds[1], 1, &byte) == -81L &&
                         poll64(fds + 1, 1, 0) == 1 && fds[1].revents == PTOS_POLLERR,
                         "final reader close yields EPIPE and POLLERR");
#if defined(TEST_WITH_SIGNALS)
        if (old_handler >= 0)
            Psignal(MINT_SIGPIPE, old_handler);
#endif
        Fclose(pipe_fds[1]);
    }
    ptest_pass();
    if (ptest_failures() == failures)
        conws("native Fpipe blocking, ownership and readiness: PASS\r\n");
}
