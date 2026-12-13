/* Exercise the descriptor-backed receipt service with a modeled file table. */
static LONG next_receipt(LONG session, CUIS_PROCESS_RECEIPT *record)
{
    LONG result = cuis_child_receipt(session, CUIS_RECEIPT_NEXT_COMPLETION,
                                      0x20000, sizeof(*record), 0, 0);

    if (result == 1) memcpy(record, stream_output, sizeof(*record));
    return result;
}

static int process_receipt_checks(void)
{
    CUIS_PROCESS_RECEIPT first_ready, second_ready;
    struct process_file *first_file, *second_file;
    LONG session, other, a, b;
    ULONG i;
    FIXTURE_MAILBOX *box;

    CHECK(!clients && allocations == frees);
    run = &first;
    session = fixture_message_session();
    run = &second;
    other = cuis_service(CUIS_SESSION_START, 0);
    run = &first;
    CHECK(cuis_child_receipt(session, 0, 0, 0, 0, 0) == EINVFN);
    CHECK(cuis_child_receipt(other, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_OBSERVE, 0, 0, 0) == EACCDN);
    fail_allocation = TRUE;
    CHECK(cuis_child_receipt(session, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_OBSERVE, 0, 0, 0) == ENSMEM);
    fail_allocation = FALSE;
    a = cuis_child_receipt(session, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_OBSERVE, 0, 0, 0);
    b = cuis_child_receipt(session, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_OBSERVE, 0, 0, 0);
    CHECK(a >= 65536 && b >= 65536 && a != b);
    first_file = fixture_process_alias(a);
    second_file = fixture_process_alias(b);
    CHECK(first_file && second_file && first_file->pins == 1 && second_file->pins == 1);
    CHECK(read_ready_events(session, CUIS_READY_CHILD, 0) == EAGAIN);
    CHECK(next_receipt(session, &first_ready) == 0);

    second_file->completion.state = PROCESS_COMPLETED;
    second_file->completion.kind = PROCESS_COMPLETION_NORMAL;
    second_file->completion.order_low = 1;
    second_file->completion.pid = 12;
    second_file->completion.status = 0xffff;
    CHECK(read_ready_events(session, CUIS_READY_CHILD, 0) == CUIS_READY_CHILD);
    CHECK(next_receipt(session, &first_ready) == 1 && first_ready.completion.pid == 12);
    first_file->completion.state = PROCESS_COMPLETED;
    first_file->completion.kind = PROCESS_COMPLETION_NORMAL;
    first_file->completion.order_low = 2;
    first_file->completion.pid = 11;
    CHECK(cuis_child_receipt(session, CUIS_RECEIPT_FINISH_LAUNCH, b, 0, 0, 0) == E_OK);
    CHECK(!second_file->alias && second_file->pins == 1);

    cuis_thread_exit(fixture_tid);
    CHECK(!first_file->alias && first_file->pins == 1);
    fail_copy = TRUE;
    CHECK(next_receipt(session, &second_ready) == EIMBA);
    fail_copy = FALSE;
    CHECK(cuis_child_receipt(session, CUIS_RECEIPT_FLUSH, 0, 0, 0, 0) == E_OK);
    CHECK(!second_file->pins && !first_file->pins && next_receipt(session, &first_ready) == 0);
    box = fixture_mailbox(session);
    CHECK(box->count == 2 && box->message[0].provenance == PTOS_RECORD_CHILD_EXIT &&
          !box->message[0].sender && box->message[1].provenance == PTOS_RECORD_CHILD_EXIT &&
          box->message[0].frame[PTOS_AES_HEADER_SIZE + 3] == 12 &&
          box->message[1].frame[PTOS_AES_HEADER_SIZE + 3] == 11);
    CHECK(cuis_child_receipt(session, CUIS_RECEIPT_FLUSH, 0, 0, 0, 0) == E_OK && box->count == 2);

    /* A vacant console reservation is revoked on launcher retirement. */
    a = cuis_child_receipt(session, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_CONSOLE, 0, 0, 0);
    CHECK(a >= 0 && console_process.file.owned && !console_owner);
    first_file = fixture_process_alias(a);
    /* A binding generation is local to the descriptor in its file table. */
    fixture_process_generation = first_file->generation - 1;
    run = &second;
    b = cuis_child_receipt(other, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_OBSERVE, 0, 0, 0);
    second_file = b >= 0 ? fixture_process_alias(b) : NULL;
    CHECK(second_file && second_file->generation == first_file->generation);
    CHECK(cuis_child_receipt(other, CUIS_RECEIPT_FINISH_LAUNCH, b, 0, 0, 0) == E_OK &&
          console_process.file.owned);
    CHECK(cuis_child_receipt(other, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_CONSOLE, 0, 0, 0) == EAGAIN);
    run = &first;
    cuis_thread_exit(fixture_tid);
    CHECK(!fixture_process_alias(a) && !console_process.file.owned && !text_console_active);

    /* A live console child keeps its lease independently of the launcher. */
    CHECK(cuis_display_lock(session, 1, 0) == E_OK);
    a = cuis_child_receipt(session, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_CONSOLE, 0, 0, 0);
    CHECK(a >= 0);
    first_file = fixture_process_alias(a);
    CHECK(first_file && first_file->pins == 2);
    first_file->console = TRUE;
    first_file->completion.state = PROCESS_RUNNING;
    cuis_process_started(&third);
    CHECK(console_owner == &third && text_console_active);
    CHECK(cuis_display_lock(session, 0, 0) == E_OK);
    cuis_process_exit(run);
    CHECK(console_owner == &third && first_file->pins == 1 && !first_file->alias);
    cuis_process_exit(&third);
    CHECK(!console_owner && !console_process.file.owned && !text_console_active);
#if CONF_WITH_CDIS_SURFACES
    CHECK(console_scanout_visible);
#endif

    run = &second;
    for (i = 0; i < CUIS_RECEIPT_SLOTS; i++)
        CHECK(cuis_child_receipt(other, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_OBSERVE, 0, 0, 0) >= 0);
    CHECK(cuis_child_receipt(other, CUIS_RECEIPT_RESERVE_FD, CUIS_RECEIPT_OBSERVE, 0, 0, 0) == EAGAIN);
    CHECK(cuis_service(CUIS_SESSION_END, other) == E_OK);
    for (i = 0; i < ARRAY_SIZE(fixture_process_files); i++)
        CHECK(!fixture_process_files[i].alias && !fixture_process_files[i].pins);
    run = &first;
    CHECK(!clients && allocations == frees && !cleanup_depth && input_irqs);
    return 0;
}
