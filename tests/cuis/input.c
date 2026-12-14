/* A failed record copy preserves the focused FIFO. */
static int check_key(LONG session, ULONG key)
{
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;

    request.events = CUIS_READY_KEY|CUIS_READY_TIMER;
    CHECK(read_cuis_event(session,&request,&record) ==
          (LONG)(CUIS_READY_TIMER|(key ? CUIS_READY_KEY : 0)));
    CHECK(record.key == key);
    return 0;
}

static int input_checks(void)
{
    LONG a, b, session;
    ULONG i;
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;

    run = &first;
    CHECK(!cuis_keyboard_event(123));
    session = cuis_service(CUIS_SESSION_START,0);
    a = cuis_window_service(CUIS_WINDOW_CREATE,0,0,10,10,0);
    CHECK(a >= 0 && cuis_window_service(CUIS_WINDOW_POLICY,a,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,a,0,0,0,0) == E_OK);
    CHECK(read_ready_events(session,CUIS_READY_KEY,0) == EAGAIN);
    CHECK(cuis_keyboard_event(0));
    request.events = CUIS_READY_KEY;
    CHECK(read_cuis_event(session,&request,&record) == CUIS_READY_KEY && !record.key);

    input_irqs = FALSE;
    CHECK(cuis_keyboard_event(0xffffffffUL) && !input_irqs);
    input_irqs = TRUE;
    CHECK(!check_key(session,0xffffffffUL));
    for (i = 0; i < CUIS_KEY_CAPACITY+3; i++) CHECK(cuis_keyboard_event(i+1));
    fail_copy = TRUE;
    CHECK(read_ready_events(session,CUIS_READY_KEY,0) == EIMBA);
    fail_copy = FALSE;
    for (i = 0; i < CUIS_KEY_CAPACITY; i++) CHECK(!check_key(session,i+1));
    CHECK(!check_key(session,0));

    CHECK(cuis_input_interval(session,165,1,0,0,0) == 165);
    CHECK(cuis_keyboard_event(123));
    run = &second;
    b = cuis_service(CUIS_SESSION_START,0);
    CHECK(cuis_input_interval(b,0,0,0,0,0) == 165);
    CHECK(cuis_input_interval(b,450,1,0,0,0) == 450);
    CHECK(cuis_endpoint_fd(session,CUIS_FD_ACQUIRE,0) == EACCDN);
    a = cuis_window_service(CUIS_WINDOW_CREATE,0,0,10,10,0);
    CHECK(a >= 0 && cuis_window_service(CUIS_WINDOW_POLICY,a,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,a,0,0,0,0) == E_OK);
    run = &first; CHECK(cuis_keyboard_event(456)); /* Route by focus, not interrupted PROCESS. */
    run = &second; CHECK(!check_key(b,456));
    cuis_process_exit(&second); run = &first;
    CHECK(!check_key(session,0)); /* Focus loss discarded old keys. */
    cuis_process_exit(&first);
    CHECK(allocations == frees && !input_bad_idle);
    return 0;
}
