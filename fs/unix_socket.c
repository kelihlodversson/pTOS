/* Local sockets on XFS descriptions and the PROCESS descriptor table.
 * GPL version 2 or later. See doc/license.txt. */
#include "emutos.h"
#include "aes_message_abi.h"
#include "bdosstub.h"
#include "fpipe.h"
#include "fpoll_kernel.h"
#include "fs.h"
#include "gemerror.h"
#include "kheap.h"
#include "kproc.h"
#include "kthread.h"
#include "ksched.h"
#include "ksched_sequence.h"
#include "ksignal.h"
#include "process_files.h"
#include "string.h"
#include "unix_socket.h"
#include "user_callback.h"
#include "xfs.h"

#define SOCKET_CHUNK 4096U
#define SOCKET_CAPACITY (4U * SOCKET_CHUNK)
#define SOCKET_QUEUE_LIMIT 16U
#define SOCKET_BACKLOG 16U
#define SOCKET_MAILBOX_CAPACITY 65536U

typedef struct socket_message {
    struct socket_message *next;
    unsigned len, offset, nr;
    UQUAD serial;
    UWORD sender, provenance;
    ULONG tag, part;
    FS_FILE_REFERENCE rights[PTOS_SOCKET_RIGHTS_MAX];
    UBYTE data[];
} SOCKET_MESSAGE;

typedef struct {
    PTOS_SOCKADDR_UN value;
    ULONG length;
} LOCAL_ADDRESS;

typedef struct local_socket {
    XFS_FILE file;
    struct local_socket *peer, *bound_next, *pending_next;
    struct local_socket *pending_head, *pending_tail, *listener;
    SOCKET_MESSAGE *head, *tail;
    XFS_FILE *name_file;
    const void *name_key;
    LOCAL_ADDRESS local, remote;
    PTOS_SOCKET_CREDENTIALS credentials, peer_credentials;
    PROCESS_IDENTITY identity, peer_identity;
    unsigned type, queued, bytes, pending, backlog, receive_capacity, send_capacity;
    UQUAD last_serial;
    UWORD mailbox_id;
    ULONG mailbox_endpoint;
    ULONG mailbox_reader;
    LONG (*mailbox_prepare)(ULONG endpoint);
    UNIX_MAILBOX_CONSUMED mailbox_consumed;
    BOOL mailbox_writer;
    LONG connect_error;
    BOOL connected, connecting, read_closed, write_closed, listening, abstract_bound;
} LOCAL_SOCKET;

typedef struct {
    KPROC_USER_COPY *copies;
    const PTOS_SOCKET_IOV *iov;
    unsigned count, length, prepared;
} SOCKET_IO;

typedef struct {
    KPROC_USER_COPY name, size;
    ULONG capacity;
} SOCKET_ADDRESS_OUTPUT;

typedef struct {
    SOCKET_MESSAGE *consumed;
    FS_FILE_REFERENCE discarded[PTOS_SOCKET_RIGHTS_MAX];
    unsigned nr;
    LONG rights_bytes, flags;
    PTOS_SOCKET_RECORD *record;
} SOCKET_DELIVERY;

typedef struct {
    LOCAL_SOCKET *socket;
    unsigned minimum;
    PD *owner;
    PROCESS_FD fd;
    UQUAD generation;
    BOOL write, accept, connect;
} SOCKET_WAIT;

static const DEVDRV socket_device;
static const struct ptos_xfs_extensions socket_extensions;
static LOCAL_SOCKET *bound_sockets;
static LOCAL_SOCKET *socket_bound_name(const LOCAL_ADDRESS *name, const void *key);

static unsigned minimum(unsigned a, unsigned b)
{
    return a < b ? a : b;
}

static LONG socket_copy(ULONG address, void *data, ULONG bytes, BOOL write)
{
    KPROC_USER_COPY copy = {0};
    LONG rc = kproc_user_copy_begin(&copy, address, bytes, write);

    if (rc == E_OK && !kproc_user_copy_range(&copy, 0, data, bytes))
        rc = EIMBA;
    kproc_user_copy_end(&copy);
    return rc;
}

static void socket_changed(void)
{
    fpoll_notify();
}

static void socket_set_identity(LOCAL_SOCKET *socket)
{
    KPROC_CREDENTIALS credentials = { 0 };

    socket->identity = (PROCESS_IDENTITY){0};
    (void)kproc_identity_info(run,&socket->identity);
    socket->credentials.pid = kproc_pid(run);
    (void)kproc_credentials(run, &credentials);
    socket->credentials.uid = credentials.user.effective;
    socket->credentials.gid = credentials.group.effective;
}

static LOCAL_SOCKET *socket_alloc(unsigned type)
{
    LOCAL_SOCKET *socket = ptos_xfs_alloc(sizeof(*socket));

    if (!socket)
        return NULL;
    memset(socket, 0, sizeof(*socket));
    socket->file.fp.links = 1;
    socket->file.fp.flags = RW_MODE;
    socket->file.fp.dev = (DEVDRV *)&socket_device;
    socket->file.extensions = &socket_extensions;
    socket->type = type;
    socket->receive_capacity = socket->send_capacity = SOCKET_CAPACITY;
    socket->local.value.family = socket->remote.value.family = PTOS_AF_UNIX;
    socket_set_identity(socket);
    return socket;
}

static LOCAL_SOCKET *socket_of(const FILEPTR *fp)
{
    return (LOCAL_SOCKET *)(uintptr_t)fp;
}

static void socket_link(LOCAL_SOCKET *a, LOCAL_SOCKET *b)
{
    a->peer = b;
    b->peer = a;
    a->connected = b->connected = TRUE;
    a->remote = b->local;
    b->remote = a->local;
    a->peer_credentials = b->credentials;
    b->peer_credentials = a->credentials;
    a->peer_identity = b->identity;
    b->peer_identity = a->identity;
}

static void socket_dispose_message(SOCKET_MESSAGE *msg)
{
    unsigned i;

    for (i = 0; i < msg->nr; i++)
        if (msg->rights[i].owned)
            fs_reference_unpin(&msg->rights[i]);
    kfree(msg);
}

static void socket_finish_delivery(SOCKET_DELIVERY *delivery)
{
    unsigned i;

    if (delivery->consumed)
        socket_dispose_message(delivery->consumed);
    for (i = 0; i < delivery->nr; i++)
        if (delivery->discarded[i].owned)
            fs_reference_unpin(&delivery->discarded[i]);
}

static void socket_discard_queue(LOCAL_SOCKET *socket)
{
    SOCKET_MESSAGE *msg = socket->head;

    socket->head = socket->tail = NULL;
    socket->queued = socket->bytes = 0;
    while (msg) {
        SOCKET_MESSAGE *next = msg->next;

        socket_dispose_message(msg);
        msg = next;
    }
}

static void socket_dequeue(LOCAL_SOCKET *child)
{
    LOCAL_SOCKET *listener = child->listener;
    LOCAL_SOCKET *current = listener->pending_head, *previous = NULL;

    while (current != child) {
        previous = current;
        current = current->pending_next;
    }
    if (previous)
        previous->pending_next = child->pending_next;
    else
        listener->pending_head = child->pending_next;
    if (listener->pending_tail == child)
        listener->pending_tail = previous;
    listener->pending--;
    child->listener = child->pending_next = NULL;
}

static void socket_abort_connect(LOCAL_SOCKET *client)
{
    LOCAL_SOCKET *child = client->peer;

    socket_dequeue(child);
    client->connecting = client->connected = FALSE;
    client->peer = child->peer = NULL;
    socket_changed();
    xfs_close_file(&child->file);
}

static void socket_unlink_peer(LOCAL_SOCKET *socket)
{
    LOCAL_SOCKET *peer = socket->peer;

    if (!peer)
        return;
    peer->peer = NULL;
    socket->peer = NULL;
    if (peer->connecting) {
        peer->connecting = peer->connected = FALSE;
        peer->connect_error = ECONNREFUSED;
    }
}

static void socket_unbind(LOCAL_SOCKET *socket)
{
    LOCAL_SOCKET **bound = &bound_sockets;
    while (*bound && *bound != socket)
        bound = &(*bound)->bound_next;
    if (*bound) {
        *bound = socket->bound_next;
        socket->bound_next = NULL;
    }
}

static long _cdecl socket_close(FILEPTR *fp, int pid)
{
    LOCAL_SOCKET *socket = socket_of(fp);
    LOCAL_SOCKET *pending = socket->pending_head, *entry;

    UNUSED(pid);
    if (socket->connecting)
        socket_abort_connect(socket);
    socket_unlink_peer(socket);
    if (socket->name_file || socket->abstract_bound)
        socket_unbind(socket);
    /* Reject the entire queue before entering any close callback. A woken
     * connector can no longer dequeue an entry from this dying listener. */
    socket->pending_head = socket->pending_tail = NULL;
    socket->pending = 0;
    for (entry = pending; entry; entry = entry->pending_next) {
        entry->listener = NULL;
        socket_unlink_peer(entry);
    }
    socket_changed();
    socket_discard_queue(socket);
    while (pending) {
        LOCAL_SOCKET *next = pending->pending_next;

        pending->pending_next = NULL;
        xfs_close_file(&pending->file);
        pending = next;
    }
    if (socket->name_file)
        xfs_close_file(socket->name_file);
    return E_OK;
}

static BOOL socket_eof(const LOCAL_SOCKET *socket)
{
    return socket->read_closed || (!socket->mailbox_id && (!socket->peer || socket->peer->write_closed));
}

static BOOL socket_broken(const LOCAL_SOCKET *socket)
{
    return socket->write_closed || !socket->peer || socket->peer->read_closed;
}

static unsigned socket_capacity(const LOCAL_SOCKET *socket)
{
    return minimum(socket->send_capacity, socket->peer->receive_capacity);
}

static unsigned socket_space(const LOCAL_SOCKET *socket)
{
    const LOCAL_SOCKET *peer = socket->peer;
    unsigned capacity = socket_capacity(socket);

    if (peer->queued == SOCKET_QUEUE_LIMIT || peer->bytes >= capacity)
        return 0;
    return capacity - peer->bytes;
}

static BOOL socket_wait_condition(const SOCKET_WAIT *wait)
{
    const LOCAL_SOCKET *socket = wait->socket;

    if (wait->connect)
        return !socket->connecting;
    if (wait->accept)
        return socket->pending_head != NULL;
    if (wait->write)
        return socket_broken(socket) || wait->minimum > socket_capacity(socket) ||
            socket_space(socket) >= wait->minimum;
    return socket->head != NULL || socket_eof(socket);
}

static BOOL socket_wait_invalid(const SOCKET_WAIT *wait)
{
    return wait->generation &&
        process_files_binding_generation(wait->owner, wait->fd) != wait->generation;
}

static BOOL socket_wait_ready(void *argument)
{
    const SOCKET_WAIT *wait = argument;

    return socket_wait_invalid(wait) || (wait->socket->file.fp.flags & GEMDOS_O_NDELAY) ||
        socket_wait_condition(wait);
}

static LONG socket_wait(SOCKET_WAIT *wait, ULONG flags)
{
    KSCHED_WAIT_OBSERVATION observation;

    for (;;) {
        KSCHED_WAIT_RESULT status;

        fpoll_observe(&observation);
        if (ksched_cancellation_pending())
            return EACCDN;
        if (socket_wait_invalid(wait))
            return EIHNDL;
        if (socket_wait_condition(wait))
            return E_OK;
        if ((flags & PTOS_MSG_DONTWAIT) || (wait->socket->file.fp.flags & GEMDOS_O_NDELAY) ||
#if CONF_WITH_USER_CALLBACKS
            user_callback_active() ||
#endif
            !ksched_spawn_allowed() || !ksched_exit_thread(run))
            return EAGAIN;
        status = ksched_wait_signal_observed(socket_wait_ready, wait, &observation);
        if (status != KSCHED_WAIT_READY)
            return status == KSCHED_WAIT_SIGNAL ? EINTR :
                status == KSCHED_WAIT_CANCELLED ? EACCDN : EAGAIN;
    }
}

/* All ranges used by one delivery are made resident before queue inspection.
 * The pinned pages can be copied without invoking a pager or yielding. */
static LONG socket_prepare_io(SOCKET_IO *io, BOOL write)
{
    unsigned i, remaining = io->length;

    if (!remaining)
        return E_OK;
    io->copies = kalloc(io->count * sizeof(*io->copies));
    if (!io->copies)
        return ENSMEM;
    memset(io->copies, 0, io->count * sizeof(*io->copies));
    for (i = 0; remaining && i < io->count; i++) {
        unsigned len = minimum(remaining, io->iov[i].len);
        LONG rc;

        if (!len)
            continue;
        io->prepared = i + 1;
        rc = kproc_user_copy_begin(&io->copies[i], io->iov[i].base, len, write);
        if (rc < 0)
            return rc;
        remaining -= len;
    }
    return E_OK;
}

static void socket_release_io(SOCKET_IO *io)
{
    while (io->prepared)
        kproc_user_copy_end(&io->copies[--io->prepared]);
    if (io->copies)
        kfree(io->copies);
}

static BOOL socket_copy_io(SOCKET_IO *io, void *kernel, UBYTE *data, unsigned length, BOOL receive)
{
    unsigned i;

    if (kernel) {
        if (receive)
            memcpy(kernel, data, length);
        else
            memcpy(data, kernel, length);
        return TRUE;
    }
    for (i = 0; length && i < io->prepared; i++) {
        unsigned len = minimum(length, io->copies[i].bytes);

        if (len && !kproc_user_copy_range(&io->copies[i], 0, data, len))
            return FALSE;
        length -= len;
        data += len;
    }
    return length == 0;
}

static LONG socket_pin_rights(SOCKET_MESSAGE *msg, const PROCESS_FD *descriptors, unsigned count)
{
    FS_HANDLE handle;
    unsigned i;
    LONG rc;

    for (i = 0; i < count; i++) {
        rc = fs_handle_lookup(descriptors[i], &handle);
        if (rc < 0)
            return rc;
        /* Regular descriptions can outlive their sender. Restrict passes to
         * filesystem descriptions with regular-file backing, which excludes
         * sockets (cycles), process observers and private device endpoints. */
        if (handle.bios || !handle.slot->f_xfs || handle.slot->f_process_private ||
            handle.slot->f_xfs->fp.dev == &socket_device ||
            !xfs_has_backing_size(handle.slot->f_xfs))
            return EOPNOTSUPP;
        rc = fs_reference_pin(&handle, &msg->rights[msg->nr]);
        if (rc < 0)
            return rc;
        msg->nr++;
    }
    return E_OK;
}

static void socket_append(LOCAL_SOCKET *receiver, SOCKET_MESSAGE *msg)
{
    if (receiver->tail)
        receiver->tail->next = msg;
    else
        receiver->head = msg;
    receiver->tail = msg;
    receiver->queued++;
    receiver->bytes += msg->len - (receiver->mailbox_id ? PTOS_AES_HEADER_SIZE : 0);
    socket_changed();
}

static LONG socket_send(SOCKET_WAIT *wait, SOCKET_IO *io, void *kernel, ULONG flags,
                         const PROCESS_FD *descriptors, unsigned rights)
{
    LOCAL_SOCKET *socket = wait->socket;
    LOCAL_SOCKET *peer;
    SOCKET_MESSAGE *msg;
    LONG rc;

    if (!socket->connected || socket->connecting)
        return ENOTCONN;
    if (!io->length && socket->type == PTOS_SOCK_STREAM)
        return rights ? EINVAL : E_OK;
    wait->write = TRUE;
    /* Retain the supplied descriptions, and snapshot the user data, before
     * blocking. Reusing the sender's fd while blocked cannot change a pass. */
    msg = kalloc(sizeof(*msg) + io->length);
    if (!msg)
        return ENSMEM;
    memset(msg, 0, sizeof(*msg));
    rc = socket_pin_rights(msg, descriptors, rights);
    if (rc == E_OK && !socket_copy_io(io, kernel, msg->data, io->length, FALSE))
        rc = EIMBA;
    wait->minimum = socket->type == PTOS_SOCK_SEQPACKET ? io->length : 1;
    if (!wait->minimum)
        wait->minimum = 1; /* a zero-length packet still uses a queue slot */
    if (rc == E_OK)
        rc = socket_wait(wait, flags);
    if (rc == E_OK && socket_broken(socket))
        rc = EPIPE;
    if (rc == E_OK && wait->minimum > socket_capacity(socket))
        rc = EMSGSIZE;
    if (rc < 0) {
        socket_dispose_message(msg);
#if CONF_WITH_SIGNALS
        if (rc == EPIPE && !(flags & PTOS_MSG_NOSIGNAL))
            ksignal_pipe();
#endif
        return rc;
    }

    peer = socket->peer;
    msg->len = minimum(io->length, socket_space(socket));
    socket_append(peer,msg);
    return msg->len;
}

static LONG mailbox_claim_reader(LOCAL_SOCKET *socket)
{
    ULONG tid = kthread_tid(ksched_exit_thread(run));

    if (!tid || (socket->mailbox_reader && socket->mailbox_reader != tid))
        return EACCDN;
    socket->mailbox_reader = tid;
    return E_OK;
}

static LONG socket_receive(SOCKET_WAIT *wait, SOCKET_IO *io, void *kernel, ULONG flags,
                           KPROC_USER_COPY *rights, SOCKET_DELIVERY *delivery,
                           const KPROC_USER_COPY *header, const SOCKET_ADDRESS_OUTPUT *address,
                           PROCESS_FD max_fd)
{
    LOCAL_SOCKET *socket = wait->socket;
    SOCKET_MESSAGE *msg;
    unsigned len, install;
    unsigned fd_bytes = max_fd > INT16_MAX ? sizeof(PROCESS_FD) : sizeof(WORD);
    BOOL packet = socket->type == PTOS_SOCK_SEQPACKET;
    LONG rc;

    if ((!socket->connected && !socket->mailbox_id) || socket->connecting)
        return ENOTCONN;
    if (socket->mailbox_id) {
        rc = mailbox_claim_reader(socket);
        if (rc < 0)
            return rc;
    }
    if (!io->length && !packet)
        return E_OK;
    if (socket->mailbox_prepare && !socket->read_closed) {
        rc = socket->mailbox_prepare(socket->mailbox_endpoint);
        if (rc < 0 && !socket->head)
            return rc;
    }
    rc = socket_wait(wait, flags);
    if (rc < 0)
        return rc;
    if ((header && header->active && !kproc_user_copy_valid(header)) ||
        (address && address->name.active && !kproc_user_copy_valid(&address->name)) ||
        (address && address->size.active && !kproc_user_copy_valid(&address->size)))
        return EIMBA;
    msg = socket->head;
    if (!msg)
        return E_OK;
    if (delivery->record) {
        PTOS_SOCKET_RECORD *record = delivery->record;
        UQUAD expected = ((UQUAD)record->serial_high << 32) | record->serial_low;

        if (expected && expected != msg->serial)
            return EAGAIN;
        record->serial_low = (ULONG)msg->serial;
        record->serial_high = msg->serial >> 32;
        record->sender = msg->sender;
        record->provenance = msg->provenance;
        record->tag = msg->tag;
        record->part = msg->part;
        record->tail_low = (ULONG)socket->last_serial;
        record->tail_high = socket->last_serial >> 32;
    }

    len = minimum(io->length, msg->len - msg->offset);
    install = flags & PTOS_MSG_PEEK ? 0 :
        minimum(msg->nr, rights->bytes / fd_bytes);
    if ((flags & PTOS_MSG_NODISCARD) && (len < msg->len || install < msg->nr))
        return EMSGSIZE;
    if (install < msg->nr)
        delivery->flags |= PTOS_MSG_CTRUNC;
    if (packet) {
        delivery->flags |= PTOS_MSG_EOR;
        if (len < msg->len)
            delivery->flags |= PTOS_MSG_TRUNC;
    }
    if (!socket_copy_io(io, kernel, msg->data + msg->offset, len, TRUE))
        return EIMBA;
    if (flags & PTOS_MSG_PEEK)
        return flags & PTOS_MSG_FULLLEN ? msg->len : len;
    if (install) {
        rc = process_files_receive(run, msg->rights, install, rights,
                  flags & PTOS_MSG_CMSG_CLOEXEC ? GEMDOS_FD_CLOEXEC : 0, max_fd);
        if (rc < 0)
            return rc;
        delivery->rights_bytes = install * fd_bytes;
    }
    if (packet || len == msg->len - msg->offset) {
        socket->head = msg->next;
        if (!socket->head)
            socket->tail = NULL;
        socket->bytes -= msg->len - msg->offset - (socket->mailbox_id ? PTOS_AES_HEADER_SIZE : 0);
        socket->queued--;
        delivery->consumed = msg;
        if (msg->tag && socket->mailbox_consumed)
            socket->mailbox_consumed(socket->mailbox_endpoint,msg->provenance,msg->tag,msg->part,
                                     msg->len - PTOS_AES_HEADER_SIZE);
    } else {
        delivery->nr = msg->nr;
        memcpy(delivery->discarded, msg->rights, msg->nr * sizeof(*delivery->discarded));
        msg->nr = 0;
        msg->offset += len;
        socket->bytes -= len;
    }
    socket_changed();
    return len;
}

static LONG socket_transfer(FILEPTR *fp, BOOL write, void *buffer, ULONG address, LONG len)
{
    LOCAL_SOCKET *socket = socket_of(fp);
    PTOS_SOCKET_IOV iov = { address, len };
    SOCKET_IO io = {0};
    SOCKET_WAIT wait = {0};
    KPROC_USER_COPY rights = {0};
    SOCKET_DELIVERY delivery = {0};
    unsigned limit = socket->type == PTOS_SOCK_SEQPACKET ? SOCKET_CAPACITY : SOCKET_CHUNK;
    LONG rc;

    if (len < 0)
        return EINVAL;
    if (socket->mailbox_id)
        return EOPNOTSUPP;
    if (!len && !write)
        return E_OK;
    if (write && socket->type == PTOS_SOCK_SEQPACKET && len > limit)
        return EMSGSIZE;
    io.iov = &iov;
    io.count = 1;
    io.length = minimum(len, limit);
    wait.socket = socket;
    rc = buffer ? E_OK : socket_prepare_io(&io, !write);
    if (rc == E_OK)
        rc = write ? socket_send(&wait, &io, buffer, 0, NULL, 0) :
            socket_receive(&wait, &io, buffer, 0, &rights, &delivery, NULL, NULL, INT32_MAX);
    socket_release_io(&io);
    socket_finish_delivery(&delivery);
    return rc;
}

static long _cdecl socket_read(FILEPTR *fp, char *buffer, long len)
{
    return socket_transfer(fp, FALSE, buffer, 0, len);
}

static long _cdecl socket_write(FILEPTR *fp, const char *buffer, long len)
{
    return socket_transfer(fp, TRUE, (void *)buffer, 0, len);
}

static long _cdecl socket_user_transfer(FILEPTR *fp, BOOL write, ULONG address, LONG len)
{
    return socket_transfer(fp, write, NULL, address, len);
}

static long _cdecl socket_seek(FILEPTR *fp, long offset, int whence)
{
    UNUSED(fp);
    UNUSED(offset);
    UNUSED(whence);
    return E_SEEK;
}

static long _cdecl socket_ready(const FILEPTR *fp, UWORD events)
{
    const LOCAL_SOCKET *socket = socket_of(fp);
    LONG ready = 0;

    if (socket->listening)
        return socket->pending_head ? events & FS_READY_READ : 0;
    if (socket->mailbox_id)
        return socket->read_closed ? FS_READY_HANGUP : socket->head ? events & FS_READY_READ : 0;
    if (socket->connecting)
        return 0;
    if (!socket->connected)
        return socket->connect_error ? FS_READY_ERROR | (events & FS_READY_WRITE) : 0;
    if (socket->head || socket_eof(socket))
        ready |= events & FS_READY_READ;
    if (socket_broken(socket))
        ready |= FS_READY_ERROR;
    else if (socket_space(socket))
        ready |= events & FS_READY_WRITE;
    if (!socket->peer)
        ready |= FS_READY_HANGUP;
    return ready;
}

static long _cdecl socket_ioctl_spec(const FILEPTR *fp, UWORD command, XFS_IOCTL_SPEC *spec)
{
    UNUSED(fp);
    switch (command) {
    case GEMDOS_F_SETFL:
        spec->kind = XFS_IOCTL_SCALAR;
        spec->size = 0;
        return E_OK;
    case GEMDOS_FIONREAD:
    case GEMDOS_FIONWRITE:
    case GEMDOS_FIOEXCEPT:
        spec->kind = XFS_IOCTL_OUT;
        spec->size = sizeof(LONG);
        return E_OK;
    default:
        return EINVFN;
    }
}

static long _cdecl socket_ioctl(FILEPTR *fp, UWORD command, void *value, ULONG size)
{
    LOCAL_SOCKET *socket = socket_of(fp);
    LONG *out = value;

    if (size != sizeof(*out))
        return EINVAL;
    switch (command) {
    case GEMDOS_F_SETFL:
        fp->flags = (fp->flags & ~GEMDOS_O_NDELAY) | (*out & GEMDOS_O_NDELAY);
        socket_changed();
        return E_OK;
    case GEMDOS_FIONREAD:
        *out = socket->type == PTOS_SOCK_SEQPACKET && socket->head ?
               socket->head->len : socket->bytes;
        return E_OK;
    case GEMDOS_FIONWRITE:
        *out = socket_broken(socket) ? 0 : socket_space(socket);
        return E_OK;
    case GEMDOS_FIOEXCEPT:
        *out = 0;
        return E_OK;
    default:
        return EINVFN;
    }
}

static const DEVDRV socket_device = {
    .read = socket_read,
    .write = socket_write,
    .lseek = socket_seek,
    .close = socket_close
};

static const struct ptos_xfs_extensions socket_extensions = {
    .version = PTOS_XFS_EXT_VERSION,
    .size = sizeof(socket_extensions),
    .ready = socket_ready,
    .ioctl_spec = socket_ioctl_spec,
    .ioctl = socket_ioctl,
    .flags = PTOS_XFS_STREAM_IO | PTOS_XFS_CONCURRENT_IO,
    .user_transfer = socket_user_transfer,
    .device_mode = XFS_IFSOCK | 0600
};

static LONG socket_create(WORD fn, const ULONG args[6], PROCESS_FD max_fd)
{
    LOCAL_SOCKET *first, *second;
    KPROC_USER_COPY copy = {0};
    LONG rc;
    BOOL wide = max_fd > INT16_MAX;

    /* Additional protocol families can use the same trap numbers. */
    if (args[0] != PTOS_AF_UNIX)
        return EAFNOSUPPORT;
    if (args[1] != PTOS_SOCK_STREAM && args[1] != PTOS_SOCK_SEQPACKET)
        return ESOCKTNOSUPPORT;
    if (args[2])
        return EPROTONOSUPPORT;

    first = socket_alloc(args[1]);
    if (!first)
        return ENSMEM;
    if (fn == GEMDOS_FSOCKET) {
        rc = xfs_publish_file(&first->file, FALSE, GEMDOS_FD_CLOEXEC, max_fd);
        if (rc < 0)
            xfs_close_file(&first->file);
        return rc;
    }
    rc = kproc_user_copy_begin(&copy, args[3], 2 * (wide ? sizeof(PROCESS_FD) : sizeof(WORD)), TRUE);
    if (rc == E_OK) {
        second = socket_alloc(args[1]);
        if (second) {
            socket_link(first, second);
            rc = xfs_publish_device_pair(&first->file, &second->file, &copy, GEMDOS_FD_CLOEXEC, wide);
            first = NULL; /* xfs_publish_device_pair consumes both */
        } else {
            rc = ENSMEM;
        }
    }
    kproc_user_copy_end(&copy);
    if (first)
        xfs_close_file(&first->file);
    return rc;
}

static LONG socket_read_address(ULONG address, ULONG bytes, LOCAL_ADDRESS *name)
{
    LONG rc;

    if (bytes <= sizeof(name->value.family) || bytes > sizeof(name->value))
        return EINVAL;
    memset(name, 0, sizeof(*name));
    rc = socket_copy(address, &name->value, bytes, FALSE);
    if (rc < 0)
        return rc;
    if (name->value.family != PTOS_AF_UNIX)
        return EAFNOSUPPORT;
    if (name->value.path[0]) {
        name->value.path[PTOS_UN_PATH - 1] = 0;
        name->length = sizeof(name->value.family) + strlen(name->value.path) + 1;
    } else {
        if (bytes == sizeof(name->value.family) + 1)
            return EINVAL;
        name->length = bytes;
    }
    return E_OK;
}

static LONG socket_prepare_address(SOCKET_ADDRESS_OUTPUT *out, ULONG address, ULONG size)
{
    LONG rc;

    if (!address)
        return E_OK;
    rc = kproc_user_copy_begin(&out->size, size, sizeof(LONG), TRUE);
    if (rc == E_OK)
        rc = socket_copy(size, &out->capacity, sizeof(LONG), FALSE);
    if (rc == E_OK && (LONG)out->capacity < 0)
        rc = EINVAL;
    if (rc == E_OK && out->capacity)
        rc = kproc_user_copy_begin(&out->name, address,
                                   minimum(out->capacity, sizeof(PTOS_SOCKADDR_UN)), TRUE);
    return rc;
}

static LONG socket_write_address(SOCKET_ADDRESS_OUTPUT *out, const LOCAL_ADDRESS *name)
{
    LONG size = name->length;
    ULONG copied;

    if (!out->size.active)
        return E_OK;
    copied = minimum(size, out->capacity);
    if (copied && !kproc_user_copy_range(&out->name, 0, (void *)&name->value, copied))
        return EIMBA;
    return kproc_user_copy_write(&out->size, &size) ? E_OK : EIMBA;
}

static void socket_release_address(SOCKET_ADDRESS_OUTPUT *out)
{
    kproc_user_copy_end(&out->name);
    kproc_user_copy_end(&out->size);
}

static LOCAL_SOCKET *socket_bound_name(const LOCAL_ADDRESS *name, const void *key)
{
    LOCAL_SOCKET *socket;

    for (socket = bound_sockets; socket; socket = socket->bound_next) {
        if (name->value.path[0]) {
            if (key && socket->name_key == key)
                return socket;
        } else if (socket->abstract_bound && socket->local.length == name->length &&
                   !memcmp(&socket->local.value,&name->value,name->length)) {
            return socket;
        }
    }
    return NULL;
}

static LOCAL_ADDRESS mailbox_address(ULONG endpoint)
{
    LOCAL_ADDRESS address = {0};
    ptos_aes_socket_name(&address.value,endpoint);
    address.length = PTOS_AES_SOCKET_ADDR_SIZE;
    return address;
}

LONG unix_socket_mailbox_open(ULONG endpoint, UWORD sender, LONG (*prepare)(ULONG endpoint),
                              UNIX_MAILBOX_CONSUMED consumed)
{
    LOCAL_ADDRESS address = mailbox_address(endpoint);
    LOCAL_SOCKET *socket;
    LONG fd;

    if (!sender || socket_bound_name(&address,NULL))
        return EACCDN;
    socket = socket_alloc(PTOS_SOCK_SEQPACKET);
    if (!socket)
        return ENSMEM;
    socket->local = address;
    socket->mailbox_id = sender;
    socket->mailbox_endpoint = endpoint;
    socket->mailbox_prepare = prepare;
    socket->mailbox_consumed = consumed;
    socket->receive_capacity = socket->send_capacity = SOCKET_MAILBOX_CAPACITY;
    fd = xfs_publish_file(&socket->file,TRUE,GEMDOS_FD_CLOEXEC,INT32_MAX);
    if (fd < 0) {
        xfs_close_file(&socket->file);
        return fd;
    }
    socket->abstract_bound = TRUE;
    socket->bound_next = bound_sockets;
    bound_sockets = socket;
    return fd;
}

void unix_socket_mailbox_retire(ULONG endpoint)
{
    LOCAL_ADDRESS address = mailbox_address(endpoint);
    LOCAL_SOCKET *socket = socket_bound_name(&address,NULL);

    if (!socket)
        return;
    socket_unbind(socket);
    socket->read_closed = TRUE;
    socket_changed();
    socket_discard_queue(socket);
}

void unix_socket_mailbox_thread_exit(ULONG tid)
{
    LOCAL_SOCKET *socket;

    for (socket = bound_sockets; socket; socket = socket->bound_next)
        if (socket->mailbox_reader == tid)
            socket->mailbox_reader = 0;
}

LONG unix_socket_mailbox_claim_reader(ULONG endpoint)
{
    LOCAL_ADDRESS address = mailbox_address(endpoint);
    LOCAL_SOCKET *socket = socket_bound_name(&address,NULL);

    return socket && socket->mailbox_id ? mailbox_claim_reader(socket) : EIHNDL;
}

BOOL unix_socket_mailbox_ready(ULONG endpoint)
{
    LOCAL_ADDRESS address = mailbox_address(endpoint);
    LOCAL_SOCKET *socket = socket_bound_name(&address,NULL);
    return socket && socket->mailbox_id && socket->head;
}

BOOL unix_socket_mailbox_head(ULONG endpoint, UQUAD serial, UWORD provenance, ULONG tag)
{
    LOCAL_ADDRESS address = mailbox_address(endpoint);
    const LOCAL_SOCKET *socket = socket_bound_name(&address,NULL);
    return socket && socket->head && socket->head->serial == serial &&
        socket->head->provenance == provenance && socket->head->tag == tag;
}

static BOOL mailbox_space(const LOCAL_SOCKET *socket, unsigned bytes, unsigned count)
{
    return socket && socket->mailbox_id && !socket->read_closed &&
        count <= SOCKET_QUEUE_LIMIT - socket->queued && bytes <= socket->receive_capacity - socket->bytes;
}

BOOL unix_socket_mailbox_space(ULONG endpoint, unsigned bytes, unsigned count)
{
    LOCAL_ADDRESS address = mailbox_address(endpoint);
    return mailbox_space(socket_bound_name(&address,NULL),bytes,count);
}

/* Destination lookup and append run together after all potentially blocking
 * user copies. The trusted kernel producer uses the very same queue. */
static LONG mailbox_append(const LOCAL_ADDRESS *address, SOCKET_MESSAGE *msg)
{
    LOCAL_SOCKET *socket = socket_bound_name(address,NULL);
    unsigned charge = msg->len - PTOS_AES_HEADER_SIZE;

    if (!socket || !socket->mailbox_id || socket->read_closed)
        return ECONNREFUSED;
    if (charge > socket->receive_capacity)
        return EMSGSIZE;
    if (socket->queued == SOCKET_QUEUE_LIMIT || charge > socket->receive_capacity - socket->bytes)
        return EAGAIN;
    if (socket->last_serial == ~(UQUAD)0)
        return ERANGE;
    msg->serial = ++socket->last_serial;
    socket_append(socket,msg);
    return msg->len;
}

LONG unix_socket_mailbox_publish(ULONG endpoint, UWORD sender, UWORD provenance,
                                 const void *data, unsigned length)
{
    LOCAL_ADDRESS address = mailbox_address(endpoint);
    SOCKET_MESSAGE *msg;
    LONG result;

    if (length < PTOS_AES_HEADER_SIZE || length > PTOS_AES_PACKET_MAX)
        return EMSGSIZE;
    msg = kalloc(sizeof(*msg) + length);
    if (!msg)
        return ENSMEM;
    memset(msg,0,sizeof(*msg));
    msg->len = length;
    msg->sender = sender;
    msg->provenance = provenance;
    memcpy(msg->data,data,length);
    result = mailbox_append(&address,msg);
    if (result < 0)
        socket_dispose_message(msg);
    return result;
}

/* Trusted cohorts publish all constituent records or none. No user copy
 * or wait occurs between checking capacity and linking the batch. */
LONG unix_socket_mailbox_batch(ULONG endpoint, UWORD sender, UWORD provenance, ULONG tag,
                               const UBYTE *frames, unsigned length, unsigned count)
{
    LOCAL_ADDRESS address = mailbox_address(endpoint);
    LOCAL_SOCKET *socket = socket_bound_name(&address,NULL);
    SOCKET_MESSAGE *head = NULL, **tail = &head, *msg;
    unsigned charge, i;

    if (!socket || !socket->mailbox_id || socket->read_closed)
        return ECONNREFUSED;
    if (length < PTOS_AES_HEADER_SIZE || length > PTOS_AES_PACKET_MAX || !count || count > SOCKET_QUEUE_LIMIT)
        return EINVAL;
    charge = length - PTOS_AES_HEADER_SIZE;
    if (!mailbox_space(socket,charge * count,count))
        return EAGAIN;
    if (count > ~(UQUAD)0 - socket->last_serial)
        return ERANGE;
    for (i = 0; i < count; i++) {
        msg = kalloc(sizeof(*msg) + length);
        if (!msg) {
            while (head) {
                msg = head;
                head = head->next;
                kfree(msg);
            }
            return ENSMEM;
        }
        memset(msg,0,sizeof(*msg));
        msg->len = length;
        msg->sender = sender;
        msg->provenance = provenance;
        msg->tag = tag;
        msg->part = i * charge;
        memcpy(msg->data,frames + i * length,length);
        *tail = msg;
        tail = &msg->next;
    }
    while (head) {
        msg = head;
        head = head->next;
        msg->next = NULL;
        msg->serial = ++socket->last_serial;
        socket_append(socket,msg);
    }
    return E_OK;
}

typedef struct {
    SOCKET_WAIT *source;
    const LOCAL_ADDRESS *address;
    unsigned need;
} MAILBOX_WAIT;

static BOOL mailbox_write_ready(void *argument)
{
    const MAILBOX_WAIT *wait = argument;
    const LOCAL_SOCKET *target = socket_bound_name(wait->address,NULL);
    return socket_wait_invalid(wait->source) || wait->source->socket->read_closed || !target ||
        (wait->source->socket->file.fp.flags & GEMDOS_O_NDELAY) ||
        (target->queued < SOCKET_QUEUE_LIMIT && wait->need <= target->receive_capacity - target->bytes);
}

static LONG mailbox_send(SOCKET_WAIT *wait, const LOCAL_ADDRESS *address, SOCKET_IO *io,
                         const PROCESS_FD *rights, unsigned count, ULONG flags)
{
    MAILBOX_WAIT pending = {wait,address,0};
    SOCKET_MESSAGE *msg;
    BOOL block = !(flags & PTOS_MSG_DONTWAIT) && !(wait->socket->file.fp.flags & GEMDOS_O_NDELAY);
    LONG result;

    if (block && wait->socket->mailbox_writer)
        return EAGAIN;
    msg = kalloc(sizeof(*msg) + io->length);
    if (!msg)
        return ENSMEM;
    if (block)
        wait->socket->mailbox_writer = TRUE;
    memset(msg,0,sizeof(*msg));
    msg->sender = wait->socket->mailbox_id;
    msg->len = io->length;
    result = socket_pin_rights(msg,rights,count);
    if (result == E_OK && !socket_copy_io(io,NULL,msg->data,io->length,FALSE))
        result = EIMBA;
    if (result == E_OK && (msg->len < PTOS_AES_HEADER_SIZE || msg->data[0] != PTOS_AES_FRAME_VERSION ||
        msg->data[1] > PTOS_AES_FRAME_WORDS || msg->data[2] || msg->data[3] ||
        (msg->data[1] == PTOS_AES_FRAME_WORDS && msg->len != PTOS_AES_HEADER_SIZE + PTOS_AES_WORD_MESSAGE_SIZE)))
        result = EINVAL;
    while (result == E_OK) {
        KSCHED_WAIT_OBSERVATION observation;
        LOCAL_SOCKET *target = socket_bound_name(address,NULL);

        if (target && target->mailbox_prepare)
            result = target->mailbox_prepare(target->mailbox_endpoint);
        pending.need = msg->len - PTOS_AES_HEADER_SIZE;
        if (result == EAGAIN && pending.need < 12)
            pending.need = 12; /* A verified child completion precedes this write. */
        if (wait->socket->read_closed || socket_wait_invalid(wait) || ksched_cancellation_pending())
            result = EACCDN;
        if (result == E_OK)
            result = mailbox_append(address,msg);
        if (result != EAGAIN || !block || (wait->socket->file.fp.flags & GEMDOS_O_NDELAY) ||
            !ksched_spawn_allowed() || !ksched_exit_thread(run))
            break;
#if CONF_WITH_USER_CALLBACKS
        if (user_callback_active())
            break;
#endif
        fpoll_observe(&observation);
        switch (ksched_wait_signal_observed(mailbox_write_ready,&pending,&observation)) {
        case KSCHED_WAIT_READY: result = E_OK; break;
        case KSCHED_WAIT_SIGNAL: result = EINTR; break;
        default: result = EACCDN; break;
        }
    }
    if (block)
        wait->socket->mailbox_writer = FALSE;
    if (result < 0)
        socket_dispose_message(msg);
    return result;
}

static BOOL socket_bound(const LOCAL_SOCKET *socket)
{
    return socket->name_file || socket->abstract_bound;
}

static LONG socket_bind(LOCAL_SOCKET *socket, const LOCAL_ADDRESS *name)
{
    const void *key;
    XFS_FILE *file;
    UQUAD generation;
    LONG rc;

    if (socket->connected || socket_bound(socket))
        return EINVAL;
    if (!name->value.path[0]) {
        if (name->length >= sizeof(UWORD) + PTOS_AES_SOCKET_PREFIX &&
            !memcmp(name->value.path,PTOS_AES_SOCKET_NAME,PTOS_AES_SOCKET_PREFIX))
            return EACCDN;
        if (socket_bound_name(name,NULL))
            return EADDRINUSE;
        socket->abstract_bound = TRUE;
    } else {
        /* Hold the XFS object identity so unlink/recreate cannot alias it. */
        rc = xfs_open_socket_name(name->value.path, TRUE, &file);
        if (rc < 0)
            return rc == EEXIST ? EADDRINUSE : rc;
        xfs_backing_key(file, &key, &generation);
        if (!key || socket->connected || socket_bound(socket)) {
            xfs_close_file(file);
            return !key ? EOPNOTSUPP : EINVAL;
        }
        socket->name_file = file;
        socket->name_key = key;
    }
    socket->local = *name;
    socket->bound_next = bound_sockets;
    bound_sockets = socket;
    return E_OK;
}

static LONG socket_connect(SOCKET_WAIT *wait, const LOCAL_ADDRESS *name)
{
    LOCAL_SOCKET *socket = wait->socket;
    LOCAL_SOCKET *listener, *child;
    XFS_FILE *file = NULL;
    const void *key = NULL;
    UQUAD generation;
    LONG rc;

    if (socket->mailbox_id)
        return EOPNOTSUPP;
    if (socket->connecting)
        return EALREADY;
    if (socket->connected)
        return EISCONN;
    if (socket->listening)
        return EINVAL;
    if (name->value.path[0]) {
        rc = xfs_open_socket_name(name->value.path, FALSE, &file);
        if (rc < 0)
            return rc;
        xfs_backing_key(file, &key, &generation);
    }
    listener = socket_bound_name(name,key);
    rc = E_OK;
    if (socket_wait_invalid(wait))
        rc = EIHNDL;
    else if (socket->connecting)
        rc = EALREADY;
    else if (socket->connected || socket->listening)
        rc = EISCONN;
    else if (!listener || !listener->listening)
        rc = ECONNREFUSED;
    else if (listener->type != socket->type)
        rc = EPROTOTYPE;
    else if (listener->pending >= listener->backlog)
        rc = ETIMEDOUT;
    else {
        child = socket_alloc(socket->type);
        if (!child)
            rc = ENSMEM;
        else {
            child->credentials = listener->credentials;
            child->identity = listener->identity;
            child->local = listener->local;
            child->receive_capacity = listener->receive_capacity;
            child->send_capacity = listener->send_capacity;
            socket_set_identity(socket);
            socket_link(socket, child);
            socket->connect_error = 0;
            /* An admitted record connection can send to the retained child
             * before accept. The listener already owns the child's queue. */
            socket->connecting = socket->type == PTOS_SOCK_STREAM;
            child->listener = listener;
            if (listener->pending_tail)
                listener->pending_tail->pending_next = child;
            else
                listener->pending_head = child;
            listener->pending_tail = child;
            listener->pending++;
            socket_changed();
        }
    }
    if (file) xfs_close_file(file);
    if (rc < 0)
        return rc;
    wait->connect = TRUE;
    rc = socket_wait(wait, 0);
    if (rc == EAGAIN && (socket->file.fp.flags & GEMDOS_O_NDELAY))
        return EINPROGRESS;
    if (rc < 0) {
        if (socket->connecting)
            socket_abort_connect(socket);
        return rc;
    }
    return socket->connect_error;
}

static LONG socket_listen(LOCAL_SOCKET *socket, LONG backlog)
{
    if (!socket_bound(socket) || socket->connected)
        return EINVAL;
    if (backlog < 0)
        return EINVAL;
    socket->backlog = minimum(backlog ? (ULONG)backlog : 1, SOCKET_BACKLOG);
    socket_set_identity(socket);
    socket->listening = TRUE;
    return E_OK;
}

static LONG socket_accept(SOCKET_WAIT *wait, SOCKET_ADDRESS_OUTPUT *out, PROCESS_FD max_fd)
{
    LOCAL_SOCKET *listener = wait->socket;
    LOCAL_SOCKET *child;
    LONG rc;

    if (!listener->listening)
        return EINVAL;
    wait->accept = TRUE;
    rc = socket_wait(wait, 0);
    if (rc < 0)
        return rc;
    child = listener->pending_head;
    rc = socket_write_address(out, &child->remote);
    if (rc == E_OK)
        rc = xfs_publish_file(&child->file, FALSE, GEMDOS_FD_CLOEXEC, max_fd);
    if (rc < 0)
        return rc;
    socket_dequeue(child);
    if (child->peer)
        child->peer->connecting = FALSE;
    socket_changed();
    return rc;
}

static LONG socket_shutdown(LOCAL_SOCKET *socket, LONG how)
{
    if (how < 0 || how > 2)
        return EINVAL;
    if (!socket->connected || socket->connecting)
        return ENOTCONN;
    if (how != 0)
        socket->write_closed = TRUE;
    if (how != 1)
        socket->read_closed = TRUE;
    socket_changed();
    if (socket->read_closed)
        socket_discard_queue(socket);
    return E_OK;
}

static LONG socket_option(LOCAL_SOCKET *socket, BOOL set, const ULONG args[6])
{
    KPROC_USER_COPY output = {0}, size = {0};
    void *data;
    LONG value, length, capacity, rc;

    if (args[1] != PTOS_SOL_SOCKET)
        return ENOPROTOOPT;
    if (set) {
        unsigned *limit;
        if (args[2] == PTOS_SO_SNDBUF)
            limit = &socket->send_capacity;
        else if (args[2] == PTOS_SO_RCVBUF)
            limit = &socket->receive_capacity;
        else
            return ENOPROTOOPT;
        if (socket->mailbox_id)
            return EOPNOTSUPP;
        if (args[4] != sizeof(value))
            return EINVAL;
        rc = socket_copy(args[3], &value, sizeof(value), FALSE);
        if (rc < 0)
            return rc;
        if (value <= 0)
            return EINVAL;
        *limit = value < SOCKET_CHUNK ? SOCKET_CHUNK : minimum(value, SOCKET_CAPACITY);
        socket_changed();
        return E_OK;
    }
    length = sizeof(value);
    data = &value;
    switch (args[2]) {
    case PTOS_SO_TYPE: value = socket->type; break;
    case PTOS_SO_ERROR: value = -socket->connect_error; break;
    case PTOS_SO_ACCEPTCONN: value = socket->listening; break;
    case PTOS_SO_SNDBUF: value = socket->send_capacity; break;
    case PTOS_SO_RCVBUF: value = socket->receive_capacity; break;
    case PTOS_SO_PEERCRED:
        if (!socket->connected)
            return ENOTCONN;
        data = &socket->peer_credentials;
        length = sizeof(socket->peer_credentials);
        break;
    case PTOS_SO_PEERIDENTITY:
        if (!socket->connected)
            return ENOTCONN;
        if (!(socket->peer_identity.number_low || socket->peer_identity.number_high))
            return ESRCH;
        data = &socket->peer_identity;
        length = sizeof(socket->peer_identity);
        break;
    default: return ENOPROTOOPT;
    }
    rc = socket_copy(args[4], &capacity, sizeof(capacity), FALSE);
    if (rc < 0)
        return rc;
    if (capacity < length)
        return EINVAL;
    rc = kproc_user_copy_begin(&size, args[4], sizeof(length), TRUE);
    if (rc == E_OK)
        rc = kproc_user_copy_begin(&output, args[3], length, TRUE);
    if (rc == E_OK && (!kproc_user_copy_write(&output, data) ||
                       !kproc_user_copy_write(&size, &length)))
        rc = EIMBA;
    if (rc == E_OK && args[2] == PTOS_SO_ERROR)
        socket->connect_error = 0;
    kproc_user_copy_end(&output);
    kproc_user_copy_end(&size);
    return rc;
}

static LONG socket_message_call(SOCKET_WAIT *wait, BOOL receive, BOOL vector, const ULONG args[6],
                                PROCESS_FD max_fd)
{
    PTOS_SOCKET_MSG msg = {0};
    PTOS_SOCKET_RECORD record;
    LOCAL_ADDRESS destination;
    PTOS_SOCKET_IOV scalar, *vectors = NULL;
    SOCKET_ADDRESS_OUTPUT address = {0};
    SOCKET_IO io = {0};
    KPROC_USER_COPY header = {0}, control = {0};
    PROCESS_FD rights[PTOS_SOCKET_RIGHTS_MAX];
    BOOL wide = max_fd > INT16_MAX;
    unsigned fd_bytes = wide ? sizeof(PROCESS_FD) : sizeof(WORD);
    unsigned rights_capacity = PTOS_SOCKET_RIGHTS_MAX * fd_bytes;
    BOOL packet = wait->socket->type == PTOS_SOCK_SEQPACKET;
    BOOL mailbox = wait->socket->mailbox_id != 0;
    unsigned limit = mailbox ? PTOS_AES_PACKET_MAX : packet ? SOCKET_CAPACITY : SOCKET_CHUNK;
    SOCKET_DELIVERY delivery = {0};
    ULONG flags = args[vector ? 2 : 3];
    BOOL record_info = (flags & PTOS_MSG_RECORD) != 0;
    ULONG permitted = receive ? PTOS_MSG_PEEK | PTOS_MSG_CMSG_CLOEXEC | PTOS_MSG_RESULT :
                                 PTOS_MSG_NOSIGNAL;
    LONG rc;
    unsigned i;

    if (vector)
        permitted |= PTOS_MSG_RIGHTS;
    if (receive && packet)
        permitted |= flags & PTOS_MSG_PEEK ? PTOS_MSG_FULLLEN : PTOS_MSG_NODISCARD;
    if (mailbox) {
        if (!vector || (receive && (!record_info || !(flags & PTOS_MSG_RESULT))))
            return EOPNOTSUPP;
        if (receive)
            permitted |= PTOS_MSG_RECORD;
    }
    if (flags & ~(permitted | PTOS_MSG_DONTWAIT))
        return EOPNOTSUPP;
    if (vector) {
        rc = socket_copy(args[1], &msg, sizeof(msg), FALSE);
        if (rc < 0)
            return rc;
        if (!(flags & PTOS_MSG_RIGHTS))
            msg.rightslen = 0;
        if (msg.iovlen <= 0 || msg.iovlen > PTOS_SOCKET_IOV_MAX ||
            msg.namelen < 0 || msg.rightslen < 0 || msg.rightslen % fd_bytes ||
            (!msg.rights && msg.rightslen))
            return EINVAL;
        if (!receive && msg.rightslen > rights_capacity)
            return EMSGSIZE;
        if (mailbox) {
            if (receive && msg.name)
                return EINVAL;
            if (!receive) {
                rc = socket_read_address(msg.name,msg.namelen,&destination);
                if (rc < 0)
                    return rc;
            }
        } else if (!receive && msg.name) {
            return EISCONN;
        }

        if (receive) {
            unsigned bytes = record_info ? sizeof(record) :
                sizeof(msg) + (flags & PTOS_MSG_RESULT ? sizeof(LONG) : 0);

            if (record_info) {
                UQUAD binding;

                rc = socket_copy(args[1], &record, sizeof(record), FALSE);
                if (rc < 0)
                    return rc;
                binding = ((UQUAD)record.binding_high << 32) | record.binding_low;
                if ((binding && binding != wait->generation) || socket_wait_invalid(wait))
                    return EIHNDL;
                record.sender = record.provenance = 0;
                record.tag = record.part = record.tail_low = record.tail_high = 0;
                delivery.record = &record;
            }
            rc = kproc_user_copy_begin(&header, args[1], bytes, TRUE);
            if (rc < 0)
                goto done;
            if (msg.name && msg.namelen) {
                rc = kproc_user_copy_begin(&address.name, msg.name,
                         minimum(msg.namelen, sizeof(PTOS_SOCKADDR_UN)), TRUE);
                if (rc < 0)
                    goto done;
            }
            if (msg.rightslen) {
                rc = kproc_user_copy_begin(&control, msg.rights,
                        minimum(msg.rightslen, rights_capacity), TRUE);
                if (rc < 0)
                    goto done;
            }
        } else if (msg.rightslen) {
            if (wide) {
                rc = socket_copy(msg.rights, rights, msg.rightslen, FALSE);
            } else {
                WORD legacy[PTOS_SOCKET_RIGHTS_MAX];

                rc = socket_copy(msg.rights, legacy, msg.rightslen, FALSE);
                if (rc == E_OK)
                    for (i = 0; i < (unsigned)msg.rightslen / fd_bytes; i++)
                        rights[i] = legacy[i];
            }
            if (rc < 0)
                goto done;
        }
        vectors = kalloc(msg.iovlen * sizeof(*vectors));
        if (!vectors) {
            rc = ENSMEM;
            goto done;
        }
        rc = socket_copy(msg.iov, vectors, msg.iovlen * sizeof(*vectors), FALSE);
        if (rc < 0)
            goto done;
        io.iov = vectors;
        io.count = msg.iovlen;
    } else {
        if (!receive && args[4])
            return EISCONN;
        if (receive) {
            rc = socket_prepare_address(&address, args[4], args[5]);
            if (rc < 0)
                goto done;
        }
        scalar.base = args[1];
        scalar.len = args[2];
        io.iov = &scalar;
        io.count = 1;
    }

    for (i = 0; i < io.count; i++) {
        LONG len = io.iov[i].len;

        if (len < 0) {
            rc = EINVAL;
            goto done;
        }
        if (!receive && packet && len > limit - io.length) {
            rc = EMSGSIZE;
            goto done;
        }
        io.length += minimum(len, limit - io.length);
    }
    rc = socket_prepare_io(&io, receive);
    if (rc < 0)
        goto done;

    if (receive) {
        const LOCAL_ADDRESS *remote = &wait->socket->remote;
        LONG size = remote->length;
        ULONG copied = minimum(size, msg.namelen);

        rc = socket_receive(wait, &io, NULL, flags, &control, &delivery, &header, &address, max_fd);
        if (rc < 0)
            goto done;
        if (vector) {
            if (msg.name && copied && !kproc_user_copy_range(&address.name, 0, (void *)&remote->value, copied))
                rc = EIMBA;
            if (!msg.name)
                size = 0;
            if (!kproc_user_copy_range(&header, offsetof(PTOS_SOCKET_MSG, namelen), &size, sizeof(size)) ||
                !kproc_user_copy_range(&header, offsetof(PTOS_SOCKET_MSG, rightslen), &delivery.rights_bytes, sizeof(LONG)) ||
                ((flags & PTOS_MSG_RESULT) &&
                 !kproc_user_copy_range(&header, sizeof(msg), &delivery.flags, sizeof(LONG))))
                rc = EIMBA;
            if (record_info &&
                !kproc_user_copy_range(&header, offsetof(PTOS_SOCKET_RECORD, serial_low), &record.serial_low,
                                      sizeof(record) - offsetof(PTOS_SOCKET_RECORD, serial_low)))
                rc = EIMBA;
        } else if (socket_write_address(&address, remote) < 0) {
            rc = EIMBA;
        }
    } else if (mailbox) {
        rc = mailbox_send(wait,&destination,&io,rights,msg.rightslen / fd_bytes,flags);
    } else {
        rc = socket_send(wait, &io, NULL, flags, rights, msg.rightslen / fd_bytes);
    }

done:
    socket_release_io(&io);
    if (vectors)
        kfree(vectors);
    kproc_user_copy_end(&control);
    socket_release_address(&address);
    kproc_user_copy_end(&header);
    socket_finish_delivery(&delivery);
    return rc;
}

LONG unix_socket_call(WORD fn, const ULONG args[6], LONG max_fd)
{
    FS_FILE_REFERENCE pin = FS_FILE_REFERENCE_INIT;
    SOCKET_ADDRESS_OUTPUT out = {0};
    SOCKET_WAIT wait = {0};
    LOCAL_ADDRESS name;
    FS_HANDLE handle;
    LONG rc;
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    DISK_ERROR disk = {0};

    if (!process_files_managed(run))
        return EACCDN;
    if (fn == GEMDOS_FSOCKET || fn == GEMDOS_FSOCKETPAIR)
        return socket_create(fn, args, max_fd);
    if ((LONG)args[0] > max_fd)
        return EIHNDL;
    rc = fs_handle_lookup((LONG)args[0], &handle);
    if (rc < 0)
        return rc;
    if (handle.bios || !handle.slot->f_xfs || handle.slot->f_xfs->fp.dev != &socket_device)
        return ENOTSOCK;
    rc = fs_reference_pin(&handle, &pin);
    if (rc < 0)
        return rc;
    ksched_cleanup_begin(&cleanup);
    wait.socket = socket_of(&handle.slot->f_xfs->fp);
    wait.owner = run;
    wait.fd = (LONG)args[0];
    wait.generation = process_files_binding_generation(run, wait.fd);
    switch (fn) {
    case GEMDOS_FBIND:
    case GEMDOS_FCONNECT:
        rc = socket_read_address(args[1], args[2], &name);
        if (rc == E_OK)
            rc = DISK_CALL_ERROR(fn == GEMDOS_FBIND ? socket_bind(wait.socket, &name) :
                                 socket_connect(&wait, &name), &disk);
        break;
    case GEMDOS_FLISTEN:
        rc = wait.socket->mailbox_id ? EOPNOTSUPP : socket_listen(wait.socket, args[1]);
        break;
    case GEMDOS_FACCEPT:
    case GEMDOS_FGETPEERNAME:
    case GEMDOS_FGETSOCKNAME:
        rc = socket_prepare_address(&out, args[1], args[2]);
        if (rc == E_OK) {
            if (fn == GEMDOS_FACCEPT)
            rc = socket_accept(&wait, &out, max_fd);
            else if (fn == GEMDOS_FGETPEERNAME &&
                     (!wait.socket->connected || wait.socket->connecting))
                rc = ENOTCONN;
            else
                rc = socket_write_address(&out, fn == GEMDOS_FGETPEERNAME ?
                                          &wait.socket->remote : &wait.socket->local);
        }
        socket_release_address(&out);
        break;
    case GEMDOS_FRECVMSG:
    case GEMDOS_FRECVFROM:
    case GEMDOS_FSENDMSG:
    case GEMDOS_FSENDTO:
        rc = socket_message_call(&wait, fn == GEMDOS_FRECVMSG || fn == GEMDOS_FRECVFROM,
                                 fn == GEMDOS_FRECVMSG || fn == GEMDOS_FSENDMSG, args, max_fd);
        break;
    case GEMDOS_FGETSOCKOPT:
    case GEMDOS_FSETSOCKOPT:
        rc = socket_option(wait.socket, fn == GEMDOS_FSETSOCKOPT, args);
        break;
    case GEMDOS_FSHUTDOWN:
        rc = wait.socket->mailbox_id ? EOPNOTSUPP : socket_shutdown(wait.socket, args[1]);
        break;
    default:
        rc = EINVFN;
        break;
    }
    fs_reference_unpin(&pin);
    ksched_cleanup_end(&cleanup);
    return rc;
}
