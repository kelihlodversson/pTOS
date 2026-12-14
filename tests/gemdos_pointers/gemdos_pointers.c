/*
 * gemdos_pointers.c - regression test for the validation of GEMDOS pointers
 * (CONF_WITH_USER_COPY, #437, #439)
 *
 * A call with a null pointer, or a negative length, is refused before it
 * runs (EIMBA, ERANGE).  The calls are chosen so that every shape of the
 * argument frame is met: a pointer after a word (Fread, Frename), a pointer
 * first (Dgetpath, Fdatime, Fopen) and the four-argument Pexec().  On m68k
 * the frame is packed in words, and a wrong width would read the pointer or
 * the length from the wrong place and let the call through (or refuse a good
 * one).  A build without the check passes without testing anything.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#define PTLIBC_LEGACY_GEMDOS_FDS
#include "test.h"
#include <stdio.h>
#include <mint/osbind.h>
#include <mint/mintbind.h>
#if defined(TEST_WITH_PROCESS_FILES) && defined(TEST_WITH_FPIPE)
#include <stdlib.h>
#include <mint/poll.h>
#include <sys/socket.h>
#include <string.h>
#include <unistd.h>
#endif
#include "../../include/native_fd_abi.h"

#define EIMBA   (-40L)
#define ERANGE  (-64L)

#define EIHNDL  (-37L)

#if defined(TEST_WITH_USER_ASPACE) && defined(TEST_WITH_MULTITHREADING) && defined(TEST_WITH_XFS)
static void native_file_owners(void)
{
    static const char path[] = "FOWNERS.TMP";
    long fd = Fcreate(path, 0);
    long handles[128];
    unsigned count = 0, i;
    char byte;

    ptest_assert_msg(fd >= 0, "could not create the open-file owner fixture");
    if (fd < 0)
        return;
    ptest_assert_msg(Fwrite((short)fd, 2, "XY") == 2, "could not fill the open-file owner fixture");
    Fclose((short)fd);
    while (count < sizeof(handles) / sizeof(*handles)) {
        fd = count & 1 ? Fopen(path, 0) : trap_1_wlw(GEMDOS_FOPEN32, (long)path, 0);
        if (fd < 0)
            break;
        handles[count++] = fd;
    }
    ptest_assert_msg(count == sizeof(handles) / sizeof(*handles),
                     "128 independent opens must fit despite the former SFT limit");
    for (i = 0; i < count; i++) {
        byte = 0;
        ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, handles[i], 1, (long)&byte) == 1 && byte == 'X',
                         "independent open-file descriptions lost their separate offsets");
        ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, handles[i]) == 0,
                         "independent open-file owner did not close");
    }
    ptest_assert_msg(Fdelete(path) == 0, "could not delete the open-file owner fixture");
}

static void native_fd_calls(void)
{
    static const char path[] = "FDABI.TMP";
    char out = 0;
    long fd = Fcreate(path, 0);

    ptest_assert_msg(fd >= 0, "could not create the descriptor ABI fixture");
    if (fd < 0)
        return;
    ptest_assert_msg(Fwrite((short)fd, 1, "Q") == 1, "could not fill the descriptor ABI fixture");
    ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd) == 0, "native close of legacy create failed");

    fd = trap_1_wlw(GEMDOS_FOPEN32, (long)path, 0);
    ptest_assert_msg(fd >= 0, "native open failed");
    if (fd >= 0) {
        ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd + 0x10000L) == EIHNDL,
                         "native close truncated a 32-bit descriptor");
        ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, fd - 0x10000L, 1, (long)&out) == EIHNDL,
                         "native read truncated a negative 32-bit descriptor");
        ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, fd + 0x10000L, 1, (long)&out) == EIHNDL,
                         "native read truncated a positive 32-bit descriptor");
        ptest_assert_msg(Fread((short)fd, 1, &out) == 1 && out == 'Q',
                         "legacy read of native open failed");
        ptest_assert_msg(Fclose((short)fd) == 0, "legacy close of native open failed");
    }

    fd = Fopen(path, 0);
    ptest_assert_msg(fd >= 0, "legacy open failed");
    if (fd >= 0) {
        out = 0;
        ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, fd, 1, (long)&out) == 1 && out == 'Q',
                         "native read of legacy open failed");
        ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd) == 0, "native close of legacy open failed");
    }
    ptest_assert_msg(Fdelete(path) == 0, "could not remove the descriptor ABI fixture");

    fd = trap_1_wlw(GEMDOS_FOPEN32, (long)"CON:", 0);
    ptest_assert_msg(fd >= 6, "native device open did not allocate a numbered descriptor");
    if (fd >= 6)
        ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd) == 0, "native device close failed");
    ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, -1) == 0, "native close rejected BIOS handle -1");
    ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, -4) == EIHNDL, "native close accepted an invalid BIOS handle");

#ifdef TEST_WITH_FPIPE
    {
        struct {
            long fd[2];
            unsigned long guard;
        } pipe = {{-1, -1}, 0x41424344UL};

        ptest_assert_msg(trap_1_wl(GEMDOS_FPIPE32, (long)&pipe.fd) == 0,
                         "native pipe creation failed");
        ptest_assert_msg(pipe.fd[0] >= 6 && pipe.fd[1] > pipe.fd[0] && pipe.guard == 0x41424344UL,
                         "native pipe did not copy two 32-bit descriptors");
        if (pipe.fd[0] >= 6 && pipe.fd[1] > pipe.fd[0]) {
            out = 0;
            ptest_assert_msg(Fwrite((short)pipe.fd[1], 1, "P") == 1, "legacy write to native pipe failed");
            ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, pipe.fd[0], 1, (long)&out) == 1 && out == 'P',
                             "native pipe read failed");
            ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, pipe.fd[0]) == 0, "native pipe reader close failed");
            ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, pipe.fd[1]) == 0, "native pipe writer close failed");
        }
    }
#endif

#ifdef TEST_WITH_USER_COPY
    ptest_assert_msg(trap_1_wlw(GEMDOS_FOPEN32, 0, 0) == EIMBA, "native open accepted a null path");
    ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, 0, 1, 0) == EIMBA, "native read accepted a null buffer");
    ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, 0, -1, (long)&out) == ERANGE,
                     "native read accepted a negative count");
#endif
}

static void native_exact_fd(void)
{
    const long high = 0x7fffffffL;
    static const char path[] = "FDEXACT.TMP";
    unsigned short stamp[2];
    long fd = trap_1_wlw(GEMDOS_FCREATE32, (long)path, 0);
    char ch = 0;

    ptest_assert_msg(fd >= 6, "native create failed");
    if (fd < 0)
        return;
    ptest_assert_msg(trap_1_wll(GEMDOS_FFORCE32, high, fd) == 0, "could not force an exact high fd");
    ptest_assert_msg(trap_1_wlll(GEMDOS_FWRITE32, high, 1, (long)"H") == 1, "high fd write failed");
    ptest_assert_msg(trap_1_wllw(GEMDOS_FSEEK32, 0, high, 0) == 0, "high fd seek failed");
    ptest_assert_msg(trap_1_wllw(GEMDOS_FCNTL32, high, 0, F_GETFD) == 0, "high fd control failed");
    ptest_assert_msg(trap_1_wllw(GEMDOS_FDATIME32, (long)&stamp, high, 0) == 0, "high fd datime failed");
    ptest_assert_msg(Fread((short)fd, 1, &ch) == 1 && ch == 'H', "forced fd did not share its offset");
    ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, high) == 0 && Fclose((short)fd) == 0,
                     "could not close the independent rights");
    Fdelete(path);
}

#if defined(TEST_WITH_PROCESS_FILES) && defined(TEST_WITH_FPIPE)
#ifdef TEST_WITH_LOCAL_SOCKET_SUITE
static void native_high_socket_rights(long file)
{
    __ptos_fd_t sockets[2];
    struct iovec vec;
    struct msghdr msg = {0};
    union {
        struct cmsghdr align;
        unsigned char bytes[CMSG_SPACE(sizeof(__ptos_fd_t))];
    } control;
    struct cmsghdr *cmsg;
    __ptos_fd_t right = file, received = -1;
    char byte = 'S';

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) {
        ptest_assert_msg(0, "native socketpair could not allocate high descriptors");
        return;
    }
    ptest_assert_msg(sockets[0] >= 65536 && sockets[1] > sockets[0], "native socketpair narrowed its results");
    vec.iov_base = &byte;
    vec.iov_len = 1;
    msg.msg_iov = &vec;
    msg.msg_iovlen = 1;
    msg.msg_control = control.bytes;
    msg.msg_controllen = sizeof(control.bytes);
    cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_len = CMSG_LEN(sizeof(right));
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    memcpy(CMSG_DATA(cmsg), &right, sizeof(right));
    ptest_assert_msg(sendmsg(sockets[0], &msg, 0) == 1, "native SCM_RIGHTS send rejected a high fd");
    byte = 0;
    if (recvmsg(sockets[1], &msg, MSG_DONTWAIT) == 1 && byte == 'S') {
        cmsg = CMSG_FIRSTHDR(&msg);
        if (cmsg)
            memcpy(&received, CMSG_DATA(cmsg), sizeof(received));
    } else {
        ptest_assert_msg(0, "native SCM_RIGHTS receive failed in a full legacy namespace");
    }
    ptest_assert_msg(received >= 65536, "native SCM_RIGHTS receive narrowed its descriptor");
    if (received >= 0)
        close(received);
    close(sockets[0]);
    close(sockets[1]);
}
#endif

static void native_high_fds(void)
{
    static const char path[] = "FDHIGH.TMP";
    const unsigned limit = 0x10000UL;
    long *aliases = malloc(limit * sizeof(*aliases));
    unsigned count = 0;
    long fd = Fcreate(path, 0), console = -1, pair[2] = {-1, -1};
    short legacy_pair[2] = {-1, -1};
    char byte = 0;

    ptest_assert_msg(aliases && fd >= 0, "could not prepare high descriptor fixture");
    if (fd < 0 || !aliases)
        goto done;
    ptest_assert_msg(Fwrite((short)fd, 1, "H") == 1, "could not fill high descriptor fixture");
    Fclose((short)fd);
    fd = -1;
    /* Fill descriptor slots without allocating a separate devfs file for
     * each slot. This fixture measures the descriptor namespace boundary. */
    console = trap_1_wlw(GEMDOS_FOPEN32, (long)"CON:", 0);
    if (console < 0) {
        ptest_fail("could not open a console descriptor to duplicate");
        goto done;
    }
    while (count < limit) {
        long alias = trap_1_wl(GEMDOS_FDUP32, console);

        if (alias < 0)
            break;
        aliases[count++] = alias;
        if ((unsigned long)alias >= limit - 1)
            break;
    }
    ptest_assert_msg(count && aliases[count - 1] == (long)limit - 1, "could not fill the low fd range");
    ptest_assert_msg(Fpipe(legacy_pair) == -35L && legacy_pair[0] == -1 && legacy_pair[1] == -1,
                     "legacy pipe must fail without writing results when its fd range is full");
    {
        unsigned char record[PTOS_DENT_MAX];
        long dir = trap_1_wlw(GEMDOS_FOPEN32, (long)"C:\\", FO_DIRECTORY);

        ptest_assert_msg(dir >= (long)limit, "native directory open did not allocate a high descriptor");
        if (dir >= 0) {
            ptest_assert_msg(Dreadents(dir, record, sizeof(record), DENT_SINGLE) > 0,
                             "Dreadents rejected a high directory descriptor at its original opcode");
            trap_1_wl(GEMDOS_FCLOSE32, dir);
        }
    }
    fd = trap_1_wlw(GEMDOS_FOPEN32, (long)path, 0);
    ptest_assert_msg(fd >= (long)limit, "native open did not allocate a high file descriptor");
    if (fd >= 0)
        ptest_assert_msg(trap_1_wlll(GEMDOS_FREAD32, fd, 1, (long)&byte) == 1 && byte == 'H',
                         "native read of high file descriptor failed");
    if (fd >= (long)limit) {
        long duplicate = trap_1_wl(GEMDOS_FDUP32, fd);
        POLLFD checked = {fd, POLLOUT, 0};

        ptest_assert_msg(duplicate > fd, "native dup did not allocate a high descriptor");
        ptest_assert_msg(trap_1_wlll(0x15a, (long)&checked, 1, 0) == 1 && checked.revents == POLLNVAL,
                         "legacy poll accessed a high descriptor");
        if (duplicate >= 0)
            trap_1_wl(GEMDOS_FCLOSE32, duplicate);
#ifdef TEST_WITH_LOCAL_SOCKET_SUITE
        native_high_socket_rights(fd);
#endif
    }
#ifdef TEST_WITH_MMAP
    if (fd >= (long)limit) {
        long mapping = trap_1_wllllll(0x17e, 0, 4096, 1, 2, fd, 0);

        ptest_assert_msg(mapping > 0, "could not map a high file descriptor");
        if (mapping > 0) {
            ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd) == 0, "native mapped file close failed");
            fd = -1;
            ptest_assert_msg(*(volatile char *)mapping == 'H', "mapping lost its provider after close");
            ptest_assert_msg(trap_1_wll(0x17f, mapping, 4096) == 0, "could not release the high fd mapping");
        }
    }
#endif
    if (trap_1_wl(GEMDOS_FPIPE32, (long)pair) == 0) {
        POLLFD ready = {0};

        ready.fd = pair[1];
        ready.events = 4;
        ptest_assert_msg(pair[0] >= (long)limit && pair[1] > pair[0], "native pipe did not allocate high fds");
        ptest_assert_msg(Fpoll_time64(&ready, 1, 0) == 1 && ready.revents == 4,
                         "poll could not resolve a high pipe descriptor");
        ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, pair[0]) == 0 &&
                         trap_1_wl(GEMDOS_FCLOSE32, pair[1]) == 0, "native high pipe close failed");
    } else {
        ptest_assert_msg(0, "could not create native high pipe");
    }

done:
    if (fd >= 0)
        ptest_assert_msg(trap_1_wl(GEMDOS_FCLOSE32, fd) == 0, "native high file close failed");
    while (count)
        trap_1_wl(GEMDOS_FCLOSE32, aliases[--count]);
    if (console >= 0)
        trap_1_wl(GEMDOS_FCLOSE32, console);
    free(aliases);
    Fdelete(path);
}
#endif
#endif

void test_gemdos_pointers(void);

void test_gemdos_pointers(void)
{
#ifdef TEST_WITH_USER_COPY
    char path[128];
    char buf[16];
#endif

    ptest_begin("gemdos_pointers");

#ifdef TEST_WITH_USER_COPY
    /* the pointer is the first argument */
    ptest_assert_msg(Fopen((const char *)0, 0) == EIMBA, "Fopen(NULL) was not refused");
    ptest_assert_msg(Dgetpath((char *)0, 0) == EIMBA, "Dgetpath(NULL) was not refused");
    ptest_assert_msg(Fdatime((_DOSTIME *)0, 0, 0) == EIMBA, "Fdatime(NULL) was not refused");

    /* ... after a word and a long: Fread(handle, count, buf), Fwrite() */
    ptest_assert_msg(Fread(0, 4L, (void *)0) == EIMBA, "Fread(buf NULL) was not refused");
    ptest_assert_msg(Fwrite(1, 4L, (void *)0) == EIMBA, "Fwrite(buf NULL) was not refused");
    ptest_assert_msg(Fread(0, -1L, buf) == ERANGE, "Fread(count -1) was not refused");
    ptest_assert_msg(Fwrite(1, -2L, buf) == ERANGE, "Fwrite(count -2) was not refused");

    /* two names, after a word: either one can be the null */
    ptest_assert_msg(Frename(0, (const char *)0, "X") == EIMBA, "Frename(old NULL) was not refused");
    ptest_assert_msg(Frename(0, "X", (const char *)0) == EIMBA, "Frename(new NULL) was not refused");

#endif

#ifdef TEST_NATIVE_ELF_ENTRY
    {
        const char *args[] = { 0 };
        const short modes[] = { 0, 3, 5, 100, 200 };
        unsigned i;
        for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
            ptest_assert_msg(trap_1_wwlll(0x4b, modes[i], 1, 1, 1) == -32L,
                             "raw Pexec must return EINVFN before inspecting pointers");
        ptest_assert_msg(trap_1_wwlll(0x193, 0, 0, (long)args, (long)args) == EIMBA,
                         "Pexecve(path NULL) was not refused");
#if defined(__arm__) && !defined(TEST_WITH_USER_ASPACE)
        ptest_assert_msg(trap_1_wwlll(0x193, 0, 1, (long)args, (long)args) == EIMBA,
                         "Pexecve(unmapped path) was not refused");
        ptest_assert_msg(trap_1_wwlll(0x193, 100, 1, 1, 1) == -32L &&
                         trap_1_wwlll(0x193, 200, 1, 1, 1) == -32L,
                         "unavailable Pexecve modes must fail before pointer capture");
#endif
    }
#elif defined(TEST_WITH_USER_COPY)
    /* Pexec(mode, path, tail, env): the path of mode 0, the tail of mode 5 */
    ptest_assert_msg(Pexec(0, (void *)0, "", (void *)0) == EIMBA, "Pexec(path NULL) was not refused");
#ifdef TEST_WITH_STAGED_PEXEC
    ptest_assert_msg(Pexec(5, (void *)0, (void *)0, (void *)0) == EIMBA, "Pexec(tail NULL) was not refused");
#else
    /* #1018: MMU ARM and x32 have no staged modes: refused before a pointer is read */
    ptest_assert_msg(Pexec(5, (void *)0, (void *)0, (void *)0) == -32L, "Pexec(5) was not refused with EINVFN");
#endif

#endif

#ifdef TEST_WITH_USER_COPY
    /* and a good pointer still works */
    ptest_assert_msg(Dgetpath(path, 0) == 0, "Dgetpath() with a buffer failed");
    ptest_assert_msg(Fread(0, 0L, buf) == 0, "Fread() of no bytes failed");
#endif

#if defined(TEST_WITH_USER_ASPACE) && defined(TEST_WITH_MULTITHREADING) && defined(TEST_WITH_XFS)
    native_fd_calls();
    native_exact_fd();
    native_file_owners();
#if defined(TEST_WITH_PROCESS_FILES) && defined(TEST_WITH_FPIPE)
    native_high_fds();
#endif
#endif
    ptest_pass();
}
