/* The scalar input state query remains available independently of file readiness. */
static int input_state_checks(void)
{
    LONG a, b, window;
    run = &first; a = cuis_service(CUIS_SESSION_START,0);
    run = &second; b = cuis_service(CUIS_SESSION_START,0);
    CHECK(a >= 0 && b >= 0);
    run = &first;
    input_pointer_source = TRUE;
    input_pointer_x = 401; input_pointer_y = 209; input_pointer_buttons = 3; input_modifiers = 15;
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c) == E_OK);
    CHECK(copied[0] == 401 && copied[1] == 209 && copied[2] == 3 && copied[3] == 15);
    {
        BOOL initialized = pointer_initialized;
        pointer_initialized = FALSE; input_pointer_source = FALSE;
        CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c) == E_OK);
        CHECK(copied[0] == 401 && copied[1] == 209 && copied[2] == 3);
        pointer_initialized = initialized;
    }
    CHECK(cuis_state_service(b, 0x1000, 0x1004, 0x1008, 0x100c) == EACCDN);
    CHECK(cuis_state_service(1ULL << 32, 0, 0, 0, 0) == EINVAL);
    CHECK(cuis_state_service(a, 0x1000, 0, 0x1008, 0x100c) == EIMBA);
    fail_copy_address = 0x1008;
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c) == EIMBA);
    fail_copy_address = 0; input_irqs = FALSE;
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c) == E_OK && !input_irqs);
    input_irqs = TRUE;
    window = cuis_window_service(CUIS_WINDOW_CREATE, 0, 0, 10, 10, 0);
    CHECK(window >= 0 && cuis_window_service(CUIS_WINDOW_SHOW, window, 0, 0, 0, 0) == E_OK);
    /* A custom vector leaves the backend's Line-A fields untouched when
     * CUIS consumes a packet. State queries must use its logical state. */
    (void)cuis_pointer_packet((WORD)(5 - pointer_x), (WORD)(5 - pointer_y), 0, NULL, NULL);
    CHECK(cuis_pointer_packet(1, 1, 1, NULL, NULL));
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c) == E_OK);
    CHECK(copied[0] == 6 && copied[1] == 6 && copied[2] == 1 && copied[3] == 15);
    CHECK(input_pointer_x == 401 && input_pointer_y == 209 && input_pointer_buttons == 3);
    input_pointer_source = TRUE; input_pointer_x = 17; input_pointer_y = 23; input_pointer_buttons = 2;
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c) == E_OK);
    CHECK(copied[0] == 17 && copied[1] == 23 && copied[2] == 2);
    input_pointer_source = FALSE;
    (void)cuis_pointer_packet(0, 0, 0, NULL, NULL);
    cuis_process_exit(&first); cuis_process_exit(&second);
    CHECK(allocations == frees && !input_bad_idle && input_irqs);
    return 0;
}
