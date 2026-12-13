/* Included by cuis_session.c. The endpoint owns publication progress and
 * pins the generic description before any process can bind it. */
typedef struct {
    PROCESS_FD_BINDING fd;
    UQUAD generation;
    ULONG launcher;
    BOOL notify;
} CUIS_PROCESS_SLOT;

#define CUIS_PROCESS_LAUNCH_SLOTS (CUIS_RECEIPT_SLOTS + 1)
struct cuis_process_receipts {
    /* A console-only launch has its own reservation. It consumes no
     * completion delivery capacity. */
    CUIS_PROCESS_SLOT slot[CUIS_PROCESS_LAUNCH_SLOTS];
};

static void cancel_console_reservation(const PROCESS_FD_BINDING *binding)
{
    PROCESS_FD_BINDING release = {0};
    UQUAD flags = cuis_input_lock();

    if (binding->description && binding->description == console_process.description &&
        !process_fd_observer(&console_process)) {
        release = console_process;
        memset(&console_process, 0, sizeof(console_process));
    }
    cuis_input_unlock(flags);
    if (release.file.owned) {
        process_fd_unpin(&release);
        fpoll_notify();
    }
}

static void release_process_receipts(struct cuis_process_receipts *table, PD *owner)
{
    ULONG i;

    if (!table)
        return;
    for (i = 0; i < CUIS_PROCESS_LAUNCH_SLOTS; i++) {
        cancel_console_reservation(&table->slot[i].fd);
        process_fd_close_exact(owner, &table->slot[i].fd);
        process_fd_unpin(&table->slot[i].fd);
    }
    kfree(table);
}

static BOOL process_receipt_ready(const CUIS_CLIENT *client)
{
    ULONG i;

    if (client->process_receipts)
        for (i = 0; i < CUIS_RECEIPT_SLOTS; i++)
            if (client->process_receipts->slot[i].notify &&
                process_observer_ready(process_fd_observer(&client->process_receipts->slot[i].fd)))
                return TRUE;
    return FALSE;
}

static LONG reserve_process_receipt(UQUAD session, UQUAD policy)
{
    PROCESS_FD_BINDING binding = {0};
    PROCESS_FD_BINDING console = {0};
    struct cuis_process_receipts *table = NULL;
    UBYTE *stream = NULL;
    CUIS_CLIENT *client;
    ULONG i, launcher = kthread_tid(ksched_exit_thread(run));
    LONG fd = -1, result = EACCDN;
    BOOL need_table, need_stream;
    UQUAD flags = cuis_input_lock();

    client = owned_client(session);
    if (!launcher || !client || !client_get(client)) {
        cuis_input_unlock(flags);
        return EACCDN;
    }
    need_table = !client->process_receipts;
    need_stream = (policy & CUIS_RECEIPT_OBSERVE) && !client->message_native && !client->stream_data;
    cuis_input_unlock(flags);
    if (need_table) {
        table = kalloc(sizeof(*table));
        if (!table) { result = ENSMEM; goto done; }
        memset(table, 0, sizeof(*table));
    }
    if (need_stream) {
        stream = kalloc(CUIS_STREAM_BYTES * (1 + sizeof(UWORD)));
        if (!stream) { result = ENSMEM; goto done; }
    }
    fd = xpfdopen();
    if (fd < 0) { result = fd; goto done; }
    binding.descriptor = fd;
    binding.generation = process_files_binding_generation(run, fd);
    result = process_fd_pin(fd, &binding);
    if (result)
        goto done;
    if (policy & CUIS_RECEIPT_CONSOLE) {
        result = process_fd_pin(fd, &console);
        if (result)
            goto done;
    }
    flags = cuis_input_lock();
    if (client->retired || owned_client(session) != client || ksched_cancellation_pending()) {
        result = EACCDN;
    } else if (console.file.owned && !console_launch_available(client)) {
        result = EAGAIN;
    } else {
        struct cuis_process_receipts *store = client->process_receipts ? client->process_receipts : table;
        ULONG limit = (policy & CUIS_RECEIPT_OBSERVE) ? CUIS_RECEIPT_SLOTS : CUIS_PROCESS_LAUNCH_SLOTS;
        i = (policy & CUIS_RECEIPT_OBSERVE) ? 0 : CUIS_RECEIPT_SLOTS;
        for (; i < limit && store->slot[i].fd.file.owned; i++) { }
        if (i == limit) {
            result = EAGAIN;
        } else if (client->process_receipt_generation == ~(UQUAD)0) {
            result = ERANGE;
        } else {
            if (!client->process_receipts) {
                client->process_receipts = table;
                table = NULL;
            }
            if (!client->stream_data && stream) {
                client->stream_data = stream;
                stream = NULL;
            }
            store->slot[i].fd = binding;
            store->slot[i].generation = ++client->process_receipt_generation;
            store->slot[i].launcher = launcher;
            store->slot[i].notify = (policy & CUIS_RECEIPT_OBSERVE) != 0;
            if (console.file.owned) {
                console_process = console;
                memset(&console, 0, sizeof(console));
            }
            result = fd;
            fd = -1;
            memset(&binding, 0, sizeof(binding));
        }
    }
    cuis_input_unlock(flags);
done:
    if (fd >= 0)
        process_fd_close_exact(run, &binding);
    process_fd_unpin(&binding);
    process_fd_unpin(&console);
    if (stream) kfree(stream);
    if (table) kfree(table);
    client_put(client);
    return result;
}

/* Finish owns the original alias. A successfully installed observer remains
 * in the endpoint if the launcher never gets back to userspace. */
static void finish_process_receipt(PD *owner, PROCESS_FD_BINDING *binding, BOOL drop)
{
    cancel_console_reservation(binding);
    process_fd_close_exact(owner, binding);
    if (drop)
        process_fd_unpin(binding);
}

static BOOL take_launcher_receipt(CUIS_CLIENT *client, ULONG launcher, LONG fd,
                                  PROCESS_FD_BINDING *binding, BOOL *drop)
{
    ULONG i;

    if (!client->process_receipts)
        return FALSE;
    for (i = 0; i < CUIS_PROCESS_LAUNCH_SLOTS; i++) {
        CUIS_PROCESS_SLOT *slot = &client->process_receipts->slot[i];
        if (slot->launcher != launcher || (fd >= 0 && slot->fd.descriptor != fd))
            continue;
        *binding = slot->fd;
        *drop = !slot->notify || !process_fd_observer(binding);
        if (*drop)
            memset(slot, 0, sizeof(*slot));
        else
            slot->launcher = 0;
        return TRUE;
    }
    return FALSE;
}

static void retire_process_receipts_for_thread(ULONG tid)
{
    for (;;) {
        PROCESS_FD_BINDING binding;
        CUIS_CLIENT *client;
        BOOL drop;
        PD *owner;
        UQUAD flags = cuis_input_lock();

        for (client = clients; client && !take_launcher_receipt(client, tid, -1, &binding, &drop);
             client = client->next) { }
        owner = client ? client->owner : NULL;
        cuis_input_unlock(flags);
        if (!client)
            return;
        finish_process_receipt(owner, &binding, drop);
    }
}

static CUIS_PROCESS_SLOT *next_process_receipt(CUIS_CLIENT *client, CUIS_PROCESS_RECEIPT *record,
                                              PROCESS_FD_BINDING *abandoned)
{
    CUIS_PROCESS_SLOT *selected = NULL;
    UQUAD earliest = ~(UQUAD)0;
    ULONG i;

    if (!client->process_receipts)
        return NULL;
    for (i = 0; i < CUIS_RECEIPT_SLOTS; i++) {
        CUIS_PROCESS_SLOT *slot = &client->process_receipts->slot[i];
        PROCESS_OBSERVER *observer = process_fd_observer(&slot->fd);
        PROCESS_COMPLETION completion;
        UQUAD order;

        /* A vacant description cannot already have a completion. Pexecve
         * attaches the observer before runnable admission, even if its
         * caller is later stopped before it can finish the launch. */
        if (!slot->notify || !process_observer_ready(observer) || !process_observer_snapshot(observer, &completion))
            continue;
        if (completion.state == PROCESS_ABANDONED && abandoned && !abandoned->file.owned) {
            *abandoned = slot->fd;
            memset(slot, 0, sizeof(*slot));
            continue;
        }
        order = ((UQUAD)completion.order_high << 32) | completion.order_low;
        if (completion.state != PROCESS_COMPLETED || !order || (selected && order >= earliest))
            continue;
        selected = slot;
        earliest = order;
        record->slot = i;
        record->generation_low = (ULONG)slot->generation;
        record->generation_high = (ULONG)(slot->generation >> 32);
        record->completion = completion;
    }
    return selected;
}

static LONG prepare_message_socket(ULONG endpoint)
{
    unsigned i;

    for (i = 0; i < CUIS_RECEIPT_SLOTS; i++) {
        PROCESS_FD_BINDING binding = {0};
        CUIS_PROCESS_RECEIPT receipt;
        UBYTE frame[PTOS_AES_HEADER_SIZE + 12] = {0};
        UBYTE *payload = frame + PTOS_AES_HEADER_SIZE;
        UQUAD flags = cuis_input_lock();
        CUIS_CLIENT *client = find_handle(endpoint);
        PD *owner = client ? client->owner : NULL;
        CUIS_PROCESS_SLOT *slot;
        UWORD status;
        LONG result = E_OK;

        if (!client || !client->message_native) {
            cuis_input_unlock(flags);
            return client ? E_OK : EACCDN;
        }
        slot = next_process_receipt(client,&receipt,&binding);
        if (slot && !binding.file.owned) {
            /* CH_EXIT's payload is the six trailing GEM WORDs in network
             * order. PID and status come from the retained PROCESS record. */
            ptos_aes_message_header(frame,90);
            status = receipt.completion.kind == PROCESS_COMPLETION_SIGNAL ?
                (UWORD)receipt.completion.signal << 8 : receipt.completion.status;
            payload[2] = (UWORD)receipt.completion.pid >> 8;
            payload[3] = (UBYTE)receipt.completion.pid;
            payload[4] = status >> 8;
            payload[5] = (UBYTE)status;
            result = unix_socket_mailbox_publish(endpoint,0,PTOS_RECORD_CHILD_EXIT,frame,sizeof(frame));
            if (result >= 0) {
                binding = slot->fd;
                memset(slot,0,sizeof(*slot));
            }
        }
        cuis_input_unlock(flags);
        if (result < 0 || !binding.file.owned)
            return result;
        process_fd_close_exact(owner,&binding);
        process_fd_unpin(&binding);
    }
    return E_OK;
}

LONG cuis_stream_receipt(UQUAD session, UQUAD action, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    KSCHED_CLEANUP_SCOPE scope = {0};
    CUIS_PROCESS_RECEIPT requested, ready = {0};
    PROCESS_FD_BINDING binding = {0};
    UBYTE packet[32];
    CUIS_PROCESS_SLOT *slot;
    CUIS_CLIENT *client;
    UQUAD flags;
    LONG result;
    BOOL words = action == CUIS_RECEIPT_PUBLISH_COMPLETION && (d & CUIS_STREAM_WORDS);

    if (action < CUIS_RECEIPT_RESERVE_FD || action > CUIS_RECEIPT_PUBLISH_COMPLETION)
        return EINVFN;
    if (session > 0x7fffffffULL)
        return EINVAL;
    ksched_cleanup_begin(&scope);
    if (action == CUIS_RECEIPT_RESERVE_FD) {
        result = !a || (a & ~(CUIS_RECEIPT_OBSERVE | CUIS_RECEIPT_CONSOLE)) || b || c || d ?
            EINVAL : reserve_process_receipt(session, a);
        goto done;
    }
    if (action == CUIS_RECEIPT_FINISH_LAUNCH) {
        ULONG launcher = kthread_tid(ksched_exit_thread(run));
        BOOL drop;
        if (!launcher || a > INT32_MAX || b || c || d) { result = EINVAL; goto done; }
        flags = cuis_input_lock();
        client = owned_client(session);
        result = client && take_launcher_receipt(client, launcher, (LONG)a, &binding, &drop) ? E_OK : EIHNDL;
        cuis_input_unlock(flags);
        if (!result)
            finish_process_receipt(run, &binding, drop);
        goto done;
    }
    if (b != sizeof(requested) || !a || a > 0x100000000ULL - b || (a & 3)) {
        result = EINVAL;
        goto done;
    }
    if (action == CUIS_RECEIPT_PUBLISH_COMPLETION) {
        if (words) d &= ~(UQUAD)CUIS_STREAM_WORDS;
        if (!c || !d || d > sizeof(packet) || c > 0x100000000ULL - d || (words && (d & 1))) {
            result = EINVAL; goto done;
        }
        result = kproc_copy_from_user_checked(&requested, a, sizeof(requested));
        if (!result)
            result = kproc_copy_from_user_checked(packet, c, (ULONG)d);
        if (result)
            goto done;
    } else if (action != CUIS_RECEIPT_NEXT_COMPLETION || c || d) {
        result = EINVAL;
        goto done;
    }
    flags = cuis_input_lock();
    client = owned_client(session);
    if (!client || ksched_cancellation_pending()) {
        result = EACCDN;
    } else if (client->message_native) {
        cuis_input_unlock(flags);
        result = action == CUIS_RECEIPT_NEXT_COMPLETION ?
            prepare_message_socket((ULONG)session) : EACCDN;
        if (result == EAGAIN) result = E_OK; /* The full socket already wakes the receiver. */
        goto done;
    } else {
        slot = next_process_receipt(client, &ready, action == CUIS_RECEIPT_NEXT_COMPLETION ? &binding : NULL);
        if (action == CUIS_RECEIPT_NEXT_COMPLETION)
            result = slot ? 1 : 0;
        else if (!slot || requested.slot != ready.slot || requested.generation_low != ready.generation_low ||
                 requested.generation_high != ready.generation_high || requested.reserved ||
                 CUIS_STREAM_BYTES - client->stream_bytes < d)
            result = EAGAIN;
        else {
            stream_append(client, packet, (ULONG)d, client->aes_id, TRUE, words);
            binding = slot->fd;
            memset(slot, 0, sizeof(*slot));
            result = E_OK;
        }
    }
    cuis_input_unlock(flags);
    if (result == 1 && action == CUIS_RECEIPT_NEXT_COMPLETION) {
        LONG copied = kproc_copy_to_user_checked(a, &ready, sizeof(ready));
        if (copied)
            result = copied;
    }
    process_fd_close_exact(run, &binding);
    process_fd_unpin(&binding);
done:
    ksched_cleanup_end(&scope);
    return result;
}
