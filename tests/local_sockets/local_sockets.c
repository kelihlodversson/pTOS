/* Exercise the native socket ABI and its BSD pt/libc adapter. */
#define PTLIBC_LEGACY_GEMDOS_FDS
#include "test.h"
#include "launch.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <mint/mintbind.h>
#include <mint/osbind.h>
#include <mint/poll.h>
#include <mint/socket.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "../../include/process_identity.h"
#include "../../include/unix_socket_abi.h"

void test_local_sockets(void);
void local_sockets_run(void);

#define CHECK(expr) ptest_assert_msg((expr), #expr)
#define PAGE 4096L
#define MAP_SHARED 1L
#define PROT_READ_WRITE 3L

static void stream(void)
{
    short pair[2];
    POLLFD ready = {0};
    char byte = 0;
    long copy;

    CHECK(Fsocketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    CHECK(Fcntl(pair[0], 0, F_GETFD) & FD_CLOEXEC);
    ready.fd = pair[1];
    ready.events = 1;
    CHECK(Fpoll_time64(&ready, 1, 0) == 0);
    CHECK(Fcntl(pair[1], 0x100, F_SETFL) == 0);
    CHECK(Fread(pair[1], 1, &byte) == -EAGAIN);
    CHECK(Fwrite(pair[0], 1, "Q") == 1);
    CHECK(Fpoll_time64(&ready, 1, 0) == 1 && ready.revents == 1);
    CHECK(Frecvfrom(pair[1], &byte, 1, MSG_PEEK, 0, 0) == 1 && byte == 'Q');
    CHECK(Fread(pair[1], 1, &byte) == 1 && byte == 'Q');
    copy = Fdup(pair[0]);
    CHECK(copy >= 0);
    CHECK(Fclose(pair[0]) == 0);
    CHECK(Fshutdown(copy, SHUT_WR) == 0);
    CHECK(Fread(pair[1], 1, &byte) == 0);
    CHECK(Fsendto(copy, "X", 1, MSG_NOSIGNAL, 0, 0) == -EPIPE);
    CHECK(Fwrite(pair[1], 1, "R") == 1 && Fread(copy, 1, &byte) == 1 && byte == 'R');
    CHECK(Fclose(copy) == 0);
    CHECK(Fclose(pair[1]) == 0);
}

static void packets(void)
{
    int pair[2];
    long type = 0;
    socklen_t len = sizeof(type);
    char byte = 0, block[PAGE] = {0};
    struct iovec vec = { &byte, 1 };
    struct msghdr recvbuf = {0};
    unsigned i;

    CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0);
    CHECK(getsockopt(pair[1], SOL_SOCKET, SO_TYPE, &type, &len) == 0 && type == SOCK_SEQPACKET);
    CHECK(send(pair[0], "abc", 3, 0) == 3 && send(pair[0], "W", 1, 0) == 1);
    recvbuf.msg_iov = &vec;
    recvbuf.msg_iovlen = 1;
    CHECK(recvmsg(pair[1], &recvbuf, 0) == 1 && byte == 'a' &&
          recvbuf.msg_flags == (MSG_TRUNC | MSG_EOR));
    CHECK(recv(pair[1], &byte, 1, 0) == 1 && byte == 'W');
    for (i = 0; i < 4; i++)
        CHECK(send(pair[0], block, sizeof(block), 0) == sizeof(block));
    CHECK(send(pair[0], "!", 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    for (i = 0; i < 4; i++)
        CHECK(recv(pair[1], block, sizeof(block), 0) == sizeof(block));
    CHECK(close(pair[0]) == 0 && recv(pair[1], &byte, 1, 0) == 0 && close(pair[1]) == 0);
}

static void complete_packets(void)
{
    const long guarded = PTOS_MSG_NODISCARD | MSG_DONTWAIT;
    const long inspect = MSG_PEEK | PTOS_MSG_FULLLEN | MSG_DONTWAIT;
    short pair[2], file, received_fd = -1;
    char source[] = "xyz", data[3] = {0};
    struct iovec send_vec = { source, sizeof(data) }, recv_vec = { data, 1 };
    struct mint_msghdr sendbuf = {0}, recvbuf = {0};
    struct msghdr metadata = {0};

    CHECK(Fsocketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0);
    file = Fcreate("C:\\PKTSAFE.TMP", 0);
    CHECK(file >= 0);
    CHECK(Fwrite(file, 1, "Q") == 1 && Fseek(0, file, 0) == 0);
    sendbuf.msg_iov = &send_vec;
    sendbuf.msg_iovlen = 1;
    sendbuf.msg_accrights = &file;
    sendbuf.msg_accrightslen = sizeof(file);
    CHECK(Fsendmsg(pair[0], &sendbuf, MINT_MSG_RIGHTS) == sizeof(data));
    CHECK(Fclose(file) == 0);
    CHECK(Fsendto(pair[0], NULL, 0, 0, NULL, 0) == 0);
    metadata.msg_iov = &recv_vec;
    metadata.msg_iovlen = 1;
    CHECK(recvmsg(pair[1], &metadata, inspect) == sizeof(data) && data[0] == 'x');
    recv_vec.iov_len = 0;
    CHECK(recvmsg(pair[1], &metadata, inspect) == sizeof(data) &&
          metadata.msg_flags == (MSG_EOR | MSG_TRUNC | MSG_CTRUNC));

    data[0] = 0;
    recv_vec.iov_len = 1;
    recvbuf.msg_iov = &recv_vec;
    recvbuf.msg_iovlen = 1;
    recvbuf.msg_accrights = &received_fd;
    recvbuf.msg_accrightslen = sizeof(received_fd);
    CHECK(Frecvmsg(pair[1], &recvbuf, guarded | MINT_MSG_RIGHTS) == -EMSGSIZE);
    CHECK(data[0] == 0 && received_fd == -1);
    recv_vec.iov_len = sizeof(data);
    CHECK(Frecvmsg(pair[1], &recvbuf, guarded) == -EMSGSIZE && data[0] == 0);
    CHECK(Frecvmsg(pair[1], &recvbuf, guarded | MINT_MSG_RIGHTS) == sizeof(data));
    CHECK(memcmp(data, source, sizeof(data)) == 0);
    CHECK(received_fd >= 0 && Fread(received_fd, 1, data) == 1 && data[0] == 'Q');
    CHECK(Fclose(received_fd) == 0);

    recv_vec.iov_len = 0;
    CHECK(recvmsg(pair[1], &metadata, inspect) == 0 && metadata.msg_flags == MSG_EOR);
    CHECK(recvmsg(pair[1], &metadata, guarded) == 0 && metadata.msg_flags == MSG_EOR);
    CHECK(recvmsg(pair[1], &metadata, inspect) == -1 && errno == EAGAIN);
    CHECK(Fclose(pair[0]) == 0);
    CHECK(recvmsg(pair[1], &metadata, inspect) == 0 && !metadata.msg_flags);
    CHECK(Fclose(pair[1]) == 0 && Fdelete("C:\\PKTSAFE.TMP") == 0);
}

static void pathname(void)
{
    struct sockaddr_un path = { AF_UNIX, "C:\\REGSOCK.TMP" };
    struct sockaddr_un returned = {0};
    struct ucred peer = {0};
    socklen_t len;
    int a, b, client, server;
    const struct sockaddr *address = (const struct sockaddr *)&path;
    char byte = 0;

    (void)Fdelete(path.sun_path);
    a = socket(AF_UNIX, SOCK_STREAM, 0);
    b = socket(AF_UNIX, SOCK_STREAM, 0);
    client = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(a >= 0 && b >= 0 && client >= 0);
    CHECK(bind(a, address, sizeof(path)) == 0 && listen(a, 2) == 0);
    CHECK(bind(b, address, sizeof(path)) < 0 && errno == EADDRINUSE);
    CHECK(Fcntl(client, 0x100, F_SETFL) == 0);
    CHECK(connect(client, address, sizeof(path)) < 0 && errno == EINPROGRESS);
    server = accept(a, 0, 0);
    CHECK(server >= 0);
    len = sizeof(returned);
    CHECK(getpeername(client, (struct sockaddr *)&returned, &len) == 0 &&
          returned.sun_family == AF_UNIX && !strcmp(returned.sun_path, path.sun_path));
    len = sizeof(peer);
    CHECK(getsockopt(server, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 && peer.pid == Pgetpid());
    CHECK(Fdelete(path.sun_path) == 0 && bind(b, address, sizeof(path)) == 0);
    CHECK(send(client, "L", 1, 0) == 1 && recv(server, &byte, 1, 0) == 1 && byte == 'L');
    CHECK(Fdelete(path.sun_path) == 0);
    CHECK(close(server) == 0 && close(client) == 0 && close(a) == 0 && close(b) == 0);
}

static void queued_packets(void)
{
    static char sent[PAGE + 17], received[sizeof(sent)];
    struct sockaddr_un path = { AF_UNIX, "\0REG\0PACK" }, reported = {0};
    const struct sockaddr *address = (const struct sockaddr *)&path;
    const socklen_t address_size = sizeof(path.sun_family) + sizeof("\0REG\0PACK") - 1;
    socklen_t reported_size = sizeof(reported);
    struct iovec vec[2] = {{sent, PAGE}, {sent + PAGE, sizeof(sent) - PAGE}};
    struct msghdr message = {0};
    long capacity = PAGE;
    int listener, sender, receiver, other;
    unsigned i;

    for (i = 0; i < sizeof(sent); i++) sent[i] = (char)(i % 251);
    message.msg_iov = vec;
    message.msg_iovlen = 2;
    listener = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    sender = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    other = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    CHECK(listener >= 0 && sender >= 0 && other >= 0);
    CHECK(bind(listener, address, address_size) == 0 && listen(listener, 1) == 0);
    CHECK(bind(other, address, address_size) == -1 && errno == EADDRINUSE);
    CHECK(bind(other, address, address_size + 1) == 0);
    CHECK(Fcntl(sender, 0x100, F_SETFL) == 0);
    CHECK(connect(sender, address, address_size) == 0);
    CHECK(getpeername(sender, (struct sockaddr *)&reported, &reported_size) == 0);
    CHECK(reported_size == address_size && !memcmp(&reported,&path,address_size));
    CHECK(setsockopt(sender, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof(capacity)) == 0);
    CHECK(sendmsg(sender, &message, 0) == -1 && errno == EMSGSIZE);
    capacity = sizeof(sent);
    CHECK(setsockopt(sender, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof(capacity)) == 0);
    CHECK(sendmsg(sender, &message, 0) == sizeof(sent));
    CHECK(close(sender) == 0);

    receiver = accept(listener, NULL, NULL);
    CHECK(receiver >= 0);
    CHECK(recv(receiver, received, 1, MSG_PEEK) == 1 && received[0] == sent[0]);
    CHECK(Fread(receiver, sizeof(received), received) == sizeof(received));
    CHECK(memcmp(sent, received, sizeof(sent)) == 0);
    CHECK(recv(receiver, received, 1, 0) == 0);
    CHECK(close(receiver) == 0 && close(listener) == 0 && close(other) == 0);
    listener = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    CHECK(listener >= 0 && bind(listener, address, address_size) == 0 && close(listener) == 0);
}

static void publication_failures(void)
{
    const unsigned limit = 0x8000UL;
    short pair[2], sent[2], received[2] = {-1, -1}, pipe[2] = {0x1234, 0x5678};
    short *aliases = malloc(limit * sizeof(*aliases));
    unsigned count = 0;
    long file, fd, free_slot = -1;
    char byte = 'E';
    struct iovec vec = { &byte, 1 };
    struct mint_msghdr msg = {0};

    CHECK(aliases != NULL);
    if (!aliases)
        return;
    (void)Fdelete("C:\\RGTFAIL.TMP");
    file = Fcreate("C:\\RGTFAIL.TMP", 0);
    CHECK(file >= 0);
    CHECK(Fsocketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    msg.msg_iov = &vec;
    msg.msg_iovlen = 1;
    sent[0] = 0x7fff;
    sent[1] = file;
    msg.msg_accrights = sent;
    msg.msg_accrightslen = sizeof(sent);
    CHECK(Fsendmsg(pair[0], &msg, MINT_MSG_RIGHTS) == -EBADF);
    sent[0] = file;
    CHECK(Fsendmsg(pair[0], &msg, MINT_MSG_RIGHTS) == 1);

    msg.msg_accrights = (void *)1;
    CHECK(Frecvmsg(pair[1], &msg, MINT_MSG_RIGHTS | MSG_DONTWAIT) < 0);
    msg.msg_accrights = received;
    do {
        fd = Fdup(file);
        if (fd >= 0)
            aliases[count++] = fd;
    } while (fd >= 0 && count < limit);
    CHECK(fd == -EMFILE && count > 0 && aliases[count - 1] == (long)limit - 1);
    CHECK(Frecvmsg(pair[1], &msg, MINT_MSG_RIGHTS | MSG_DONTWAIT) == -EMFILE);
    if (count)
        free_slot = aliases[--count];
    CHECK(free_slot >= 0 && Fclose((short)free_slot) == 0);
    CHECK(Fpipe(pipe) == -EMFILE && pipe[0] == 0x1234 && pipe[1] == 0x5678);
    CHECK(Frecvmsg(pair[1], &msg, MINT_MSG_RIGHTS | MSG_DONTWAIT) == -EMFILE);
    CHECK(received[0] == -1 && received[1] == -1);
    fd = Fdup(file);
    CHECK(fd == free_slot && fd >= 0);
    if (fd >= 0)
        CHECK(Fclose((short)fd) == 0);
    CHECK(count > 0 && Fclose(aliases[--count]) == 0);
    byte = 0;
    CHECK(Frecvmsg(pair[1], &msg, MINT_MSG_RIGHTS | MSG_DONTWAIT) == 1 && byte == 'E');
    CHECK(received[0] >= 0 && received[1] > received[0]);
    CHECK(Fclose(received[0]) == 0 && Fclose(received[1]) == 0);
    while (count)
        CHECK(Fclose(aliases[--count]) == 0);
    free(aliases);

    msg.msg_accrights = sent;
    CHECK(Fsendmsg(pair[0], &msg, MINT_MSG_RIGHTS) == 1);
    {
        struct msghdr no_control = {0};

        no_control.msg_iov = &vec;
        no_control.msg_iovlen = 1;
        CHECK(recvmsg(pair[1], &no_control, MSG_DONTWAIT) == 1 && no_control.msg_flags == MSG_CTRUNC);
    }
    CHECK(Fsendmsg(pair[0], &msg, MINT_MSG_RIGHTS) == 1);
    CHECK(Fclose(file) == 0 && Fclose(pair[1]) == 0 && Fclose(pair[0]) == 0);
    CHECK(Fdelete("C:\\RGTFAIL.TMP") == 0);
}

#ifdef TEST_WITH_FORK
static void blocking_connect(int child_listens)
{
    struct sockaddr_un path = { AF_UNIX, "C:\\BLKSOCK.TMP" };
    const struct sockaddr *name = (const struct sockaddr *)&path;
    struct ucred peer;
    socklen_t len = sizeof(peer);
    PROCESS_IDENTITY expected = {0}, identity;
    int listener, client, connection;
    short ready[2];
    long child;
    char value = 0;

    (void)Fdelete(path.sun_path);
    listener = socket(AF_UNIX, SOCK_STREAM, 0);
    client = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(listener >= 0 && client >= 0 && bind(listener, name, sizeof(path)) == 0);
    CHECK(Fpipe(ready) == 0);
    if (!child_listens)
        CHECK(listen(listener, 1) == 0);
    child = Pfork();
    CHECK(child >= 0);
    if (!child) {
        if (Psetegid(921) != 921 || Pseteuid(920) != 920)
            Pterm(1);
        if (child_listens) {
            if (listen(listener, 1) || Pseteuid(0) || Psetegid(0) || write(ready[1], "L", 1) != 1)
                Pterm(1);
            connection = accept(listener, NULL, NULL);
            if (connection < 0 || write(connection, "B", 1) != 1)
                Pterm(1);
        } else if (connect(client, name, sizeof(path)) || Pseteuid(0) || Psetegid(0) ||
                   write(client, "B", 1) != 1) {
            Pterm(1);
        }
        Pterm(0);
    }
    CHECK(close(ready[1]) == 0);
    if (child_listens) {
        CHECK(read(ready[0], &value, 1) == 1 && value == 'L');
        CHECK(connect(client, name, sizeof(path)) == 0);
        connection = client;
    } else {
        connection = accept(listener, NULL, NULL);
        CHECK(connection >= 0);
    }
    CHECK(getsockopt(connection, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 &&
          peer.pid == child && peer.uid == 920 && peer.gid == 921);
    expected.selector = PROCESS_IDENTITY_PID;
    expected.pid = child;
    CHECK(Ssystem(-8,&expected,sizeof(expected)) == 0);
    CHECK(read(connection, &value, 1) == 1 && value == 'B');
    CHECK((Pwaitpid(child, 0, 0) & 0xffffL) == 0);
    len = sizeof(peer);
    CHECK(getsockopt(connection, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 &&
          peer.pid == child && peer.uid == 920 && peer.gid == 921);
    len = sizeof(identity);
    CHECK(getsockopt(connection, SOL_SOCKET, PTOS_SO_PEERIDENTITY, &identity, &len) == 0);
    CHECK(len == sizeof(identity) && !memcmp(&identity,&expected,sizeof(identity)));
    if (!child_listens)
        CHECK(close(connection) == 0);
    CHECK(close(client) == 0 && close(listener) == 0 && close(ready[0]) == 0 && Fdelete(path.sun_path) == 0);
}
#endif

#ifdef TEST_WITH_RAMFS
static void rights(void)
{
    int pair[2], received = -1;
    long fd;
    short invalid[1];
    char byte = 'D';
    struct iovec vec = { &byte, 1 };
    struct mint_msghdr raw = {0};
    struct msghdr message = {0};
    union { struct cmsghdr align; unsigned char data[CMSG_SPACE(sizeof(int))]; } control;
    struct cmsghdr *cmsg;
    const char *path = "V:\\RAM\\REGRIGHT.TMP";
#ifdef TEST_WITH_MMAP
    long original;
#endif

    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    (void)Fdelete(path);
    fd = Fcreate(path, 0);
    CHECK(fd >= 0);
    CHECK(Fwrite(fd, 3, "XYz") == 3 && Fseek(1, fd, 0) == 1);
    CHECK(Fdelete(path) == 0);
#ifdef TEST_WITH_MMAP
    original = trap_1_wllllll(0x17e, 0L, PAGE, PROT_READ_WRITE, MAP_SHARED, fd, 0L);
    CHECK(original > 0);
#endif
    raw.msg_iov = &vec;
    raw.msg_iovlen = 1;
    raw.msg_accrights = invalid;
    raw.msg_accrightslen = sizeof(invalid);
    invalid[0] = pair[0];
    CHECK(Fsendmsg(pair[0], &raw, MINT_MSG_RIGHTS) == -EOPNOTSUPP);

    message.msg_iov = &vec;
    message.msg_iovlen = 1;
    message.msg_control = control.data;
    message.msg_controllen = sizeof(control.data);
    cmsg = CMSG_FIRSTHDR(&message);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    received = fd;
    memcpy(CMSG_DATA(cmsg), &received, sizeof(received));

#ifdef TEST_WITH_FORK
    {
        long child = Pfork();

        CHECK(child >= 0);
        if (!child) {
            long status;

            (void)Fclose(pair[1]);
            status = sendmsg(pair[0], &message, 0);
            Pterm(status == 1 ? 0 : 1);
        }
        CHECK(Fclose(fd) == 0);
        CHECK(Fclose(pair[0]) == 0);
        CHECK((Pwaitpid(child, 0, 0) & 0xffffL) == 0);
    }
#else
    CHECK(sendmsg(pair[0], &message, 0) == 1);
    CHECK(Fclose(fd) == 0 && Fclose(pair[0]) == 0);
#endif
    CHECK(recvmsg(pair[1], &message, MSG_CMSG_CLOEXEC) == 1 && byte == 'D');
    cmsg = CMSG_FIRSTHDR(&message);
    CHECK(cmsg && cmsg->cmsg_type == SCM_RIGHTS && cmsg->cmsg_level == SOL_SOCKET &&
          cmsg->cmsg_len == CMSG_LEN(sizeof(int)) && message.msg_flags == 0);
    memcpy(&received, CMSG_DATA(cmsg), sizeof(received));
    CHECK(Fcntl(received, 0, F_GETFD) & FD_CLOEXEC);
    CHECK(Fread(received, 1, &byte) == 1 && byte == 'Y');
#ifdef TEST_WITH_MMAP
    {
        long mapped = trap_1_wllllll(0x17e, 0L, PAGE, PROT_READ_WRITE, MAP_SHARED, received, 0L);

        CHECK(mapped > 0);
        CHECK(close(received) == 0);
        CHECK(((volatile char *)mapped)[0] == 'X');
        ((volatile char *)mapped)[0] = 'Z';
        CHECK(((volatile char *)original)[0] == 'Z');
        CHECK(trap_1_wll(0x17f, mapped, PAGE) == 0);
        CHECK(trap_1_wll(0x17f, original, PAGE) == 0);
    }
#else
    CHECK(close(received) == 0);
#endif
    CHECK(close(pair[1]) == 0);
}

#endif

void local_sockets_run(void)
{
    ptest_begin("FreeMiNT local sockets");
    stream();
    packets();
    complete_packets();
    pathname();
    queued_packets();
    publication_failures();
#ifdef TEST_WITH_FORK
    blocking_connect(0);
    blocking_connect(1);
#endif
#ifdef TEST_WITH_RAMFS
    rights();
#endif
    ptest_pass();
}
void test_local_sockets(void)
{
#ifdef TEST_WITH_FORK
    /* Pfork leaves the caller's untouched COW mappings in place. Use a
     * disposable image so the later private-VM tests start with clean counts. */
    long child, result;

    ptest_log_flush();
    child = test_launch(100, "runtests.tos", "--local-sockets");
    result = child > 0 ? Pwaitpid(child, 0, 0) : child;
    ptest_begin("local socket test worker");
    ptest_assert_msg(child > 0 && result == (child << 16),
                     "isolated socket tests completed successfully");
    ptest_pass();
#else
    local_sockets_run();
#endif
}
