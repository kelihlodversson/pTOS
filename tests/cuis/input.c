/* Exercise the real CUIS keyboard reader with pinned-copy fault injection. */
static BOOL tap_key(unsigned key)
{
    BOOL consumed = cuis_keyboard_physical(key,TRUE) == 1;
    (void)cuis_keyboard_physical(key,FALSE);
    return consumed;
}

static LONG read_key(FILEPTR *file, KBD_STATE *state)
{
    return cuis_keyboard_read(file,(uintptr_t)state,sizeof(*state));
}

static int input_checks(void)
{
    FILEPTR a = {.flags = GEMDOS_O_NDELAY}, extra = {.flags = GEMDOS_O_NDELAY};
    FILEPTR b = {.flags = GEMDOS_O_NDELAY};
    LONG wa, wb, sa, sb;
    ULONG notifications, sleeps;
    unsigned i;
    KBD_STATE record, chord = {0}, longer;

    run = &first;
    CHECK(keyboard_open(&a) == EACCDN);
    sa = cuis_service(CUIS_SESSION_START,0);
    wa = cuis_window_service(CUIS_WINDOW_CREATE,0,0,10,10,0);
    CHECK(wa >= 0 && cuis_window_service(CUIS_WINDOW_POLICY,wa,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,wa,0,0,0,0) == E_OK);
    CHECK(keyboard_open(&a) == E_OK && keyboard_open(&extra) == E_OK);
    CHECK(read_key(&a,&record) == 32 && !kbd_has_keys(&record));
    CHECK(read_key(&extra,&record) == 32 && !kbd_has_keys(&record));

    /* The scheduler's controller can evaluate the admitted wait, while
     * unrelated processes still cannot poll the reader themselves. */
    a.flags &= ~GEMDOS_O_NDELAY;
    run = &second;
    CHECK(!keyboard_readable(&a) && cuis_keyboard_ready(&a,FS_READY_READ) == FS_READY_ERROR);
    run = &first;
    cancel_on_wait = 1;
    CHECK(read_key(&a,&record) == EACCDN && !reader_of(&a)->reading);
    sleeps = input_sleeps;
    keyboard_key_before_wait = 0x4a;
    CHECK(read_key(&a,&record) == 32 && kbd_down(&record,0x4a));
    CHECK(read_key(&a,&record) == 32 && !kbd_has_keys(&record));
    CHECK(!keyboard_key_before_wait && input_sleeps == sleeps);
    idle_keyboard_key = 0x4a;
    CHECK(read_key(&a,&record) == 32 && kbd_down(&record,0x4a));
    CHECK(read_key(&a,&record) == 32 && !kbd_has_keys(&record));
    a.flags |= GEMDOS_O_NDELAY;
    CHECK(tap_key(0x4e));
    CHECK(read_key(&a,&record) == 32 && kbd_down(&record,0x4e));
    CHECK(read_key(&a,&record) == 32 && !kbd_has_keys(&record));
    for (i = 0; i < 6; i++) CHECK(read_key(&extra,&record) == 32);

    input_irqs = FALSE;
    CHECK(cuis_keyboard_physical(1,TRUE) == 1 && !input_irqs);
    CHECK(cuis_keyboard_physical(1,TRUE) == -1);
    input_irqs = TRUE;
    fail_copy = TRUE;
    CHECK(read_key(&a,&record) == EIMBA);
    fail_copy = FALSE;
    CHECK(read_key(&a,&record) == 32 && record.bytes[1] == 2);
    CHECK(read_key(&extra,&record) == 32 && record.bytes[1] == 2);

    run = &second;
    sb = cuis_service(CUIS_SESSION_START,0);
    CHECK(sb > sa && keyboard_open(&b) == E_OK);
    CHECK(read_key(&a,&record) == EACCDN);
    CHECK(read_key(&b,&record) == 32 && !kbd_has_keys(&record));
    wb = cuis_window_service(CUIS_WINDOW_CREATE,0,0,10,10,0);
    CHECK(wb >= 0 && cuis_window_service(CUIS_WINDOW_POLICY,wb,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,wb,0,0,0,0) == E_OK);
    CHECK(read_key(&b,&record) == 32 && !kbd_has_keys(&record));
    CHECK(cuis_keyboard_physical(0x1d,TRUE) == 1);
    CHECK(read_key(&b,&record) == 32 && !kbd_down(&record,1) && kbd_down(&record,0x1d));
    CHECK(cuis_keyboard_physical(1,FALSE) == 1 && read_key(&b,&record) == EAGAIN);
    CHECK(cuis_keyboard_physical(0x1d,FALSE) == 1);
    CHECK(read_key(&b,&record) == 32 && !record.bytes[0] && !kbd_has_keys(&record));
    run = &first;
    CHECK(read_key(&a,&record) == 32 && record.bytes[0] == KBD_CANCEL);
    CHECK(read_key(&a,&record) == EAGAIN);

    kbd_set(&chord,0x1d,TRUE);
    kbd_set(&chord,0x19,TRUE);
    longer = chord;
    kbd_set(&longer,0x2a,TRUE);
    CHECK(registration(reader_of(&a),KBD_REGISTER_GLOBAL,&chord) == E_OK);
    CHECK(registration(reader_of(&a),KBD_REGISTER_GLOBAL,&longer) == E_OK);
    CHECK(registration(reader_of(&extra),KBD_REGISTER_GLOBAL,&chord) == EACCDN);
    record = chord; record.bytes[0] = 4;
    CHECK(registration(reader_of(&extra),KBD_REGISTER_GLOBAL,&record) == EINVAL);

    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wa,0,0,0,0) == E_OK);
    CHECK(read_key(&a,&record) == 32 && !kbd_has_keys(&record));
    CHECK(cuis_keyboard_physical(0x1d,TRUE) == 1);
    CHECK(cuis_keyboard_physical(0x19,TRUE) == 1);
    CHECK(cuis_keyboard_physical(0x2a,TRUE) == 1);
    CHECK(cuis_keyboard_physical(0x2a,FALSE) == 1);
    CHECK(cuis_keyboard_physical(0x19,FALSE) == 1);
    CHECK(cuis_keyboard_physical(0x1d,FALSE) == 1);
    CHECK(read_key(&a,&record) == 32 && !record.bytes[0] && kbd_down(&record,0x1d));
    CHECK(read_key(&a,&record) == 32 && record.bytes[0] == KBD_CANCEL && !kbd_has_keys(&record));
    CHECK(read_key(&a,&record) == 32 && record.bytes[0] == KBD_GLOBAL && kbd_down(&record,0x19));
    CHECK(read_key(&a,&record) == 32 && record.bytes[0] == (KBD_GLOBAL|KBD_CANCEL));
    CHECK(read_key(&a,&record) == 32 && record.bytes[0] == KBD_GLOBAL && kbd_down(&record,0x2a));
    CHECK(read_key(&a,&record) == 32 && record.bytes[0] == KBD_GLOBAL && !kbd_has_keys(&record));
    CHECK(read_key(&a,&record) == EAGAIN);

    for (i = 0; i <= KBD_QUEUE_CAPACITY; i++) {
        CHECK(tap_key(7));
        CHECK(read_key(&a,&record) == 32 && kbd_down(&record,7));
        CHECK(read_key(&a,&record) == 32 && !kbd_has_keys(&record));
    }
    CHECK(cuis_keyboard_ready(&extra,0) == FS_READY_ERROR);
    CHECK(cuis_keyboard_ready(&extra,FS_READY_READ) == FS_READY_ERROR);
    CHECK(read_key(&extra,&record) == EOVERFLOW);
    CHECK(read_key(&extra,&record) == 32 && record.bytes[0] == KBD_CANCEL);
    for (i = 0; i <= KBD_QUEUE_CAPACITY; i++) CHECK(tap_key(7));
    CHECK(read_key(&extra,&record) == EOVERFLOW);
    CHECK(read_key(&extra,&record) == 32 && record.bytes[0] == KBD_CANCEL && !kbd_has_keys(&record));
    CHECK(read_key(&extra,&record) == 32 && record.bytes[0] == (KBD_GLOBAL|KBD_CANCEL) && !kbd_has_keys(&record));
    CHECK(read_key(&extra,&record) == 32 && !record.bytes[0] && !kbd_has_keys(&record));
    CHECK(read_key(&extra,&record) == 32 && record.bytes[0] == KBD_GLOBAL && !kbd_has_keys(&record));
    CHECK(read_key(&extra,&record) == EAGAIN);
    CHECK(keyboard_close(&a,0) == E_OK);
    CHECK(cuis_service(CUIS_SESSION_END,sa) == E_OK);
    CHECK(cuis_keyboard_ready(&extra,FS_READY_READ) == FS_READY_READ);
    CHECK(cuis_keyboard_ready(&extra,0) == 0);
    notifications = poll_notifications;
    CHECK(read_key(&extra,&record) == 32 && record.bytes[0] == KBD_CANCEL);
    CHECK(poll_notifications == notifications + 1);
    CHECK(cuis_keyboard_ready(&extra,0) == FS_READY_HANGUP);
    CHECK(read_key(&extra,&record) == 0 && keyboard_close(&extra,0) == E_OK);
    cuis_process_exit(&first);
    run = &second;
    cuis_process_exit(&second);
    CHECK(keyboard_close(&b,0) == E_OK);
    CHECK(allocations == frees && !input_bad_idle);
    return 0;
}
