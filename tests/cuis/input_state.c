/* The scalar input state query remains available independently of file readiness. */
static int input_state_checks(void)
{
    LONG a, b, window;
    run = &first; a = cuis_service(CUIS_SESSION_START,0);
    run = &second; b = cuis_service(CUIS_SESSION_START,0);
    CHECK(a >= 0 && b >= 0);
    run = &first;
    input_modifiers = 15;
    refresh_pointer_bounds();
    pointer_suppressed = pointer_legacy_drag = FALSE;
    (void)point_at(401,209,3);
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c, 0) == E_OK);
    CHECK(copied[0] == 401 && copied[1] == 209 && copied[2] == 3 && copied[3] == 15);
    CHECK(cuis_state_service(b, 0x1000, 0x1004, 0x1008, 0x100c, 0) == EACCDN);
    CHECK(cuis_state_service(1ULL << 32, 0, 0, 0, 0, 0) == EINVAL);
    CHECK(cuis_state_service(a, 0x1000, 0, 0x1008, 0x100c, 0) == EIMBA);
    fail_copy_address = 0x1008;
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c, 0) == EIMBA);
    fail_copy_address = 0; input_irqs = FALSE;
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c, 0) == E_OK && !input_irqs);
    input_irqs = TRUE;
    window = cuis_window_service(CUIS_WINDOW_CREATE, 0, 0, 10, 10, 0);
    CHECK(window >= 0 && cuis_window_service(CUIS_WINDOW_SHOW, window, 0, 0, 0, 0) == E_OK);
    /* The scalar query observes both routed packets and unowned motion. */
    (void)cuis_pointer_packet((WORD)(5 - pointer_x), (WORD)(5 - pointer_y), 0, NULL, NULL);
    CHECK(cuis_pointer_packet(1, 1, 1, NULL, NULL));
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c, 0) == E_OK);
    CHECK(copied[0] == 6 && copied[1] == 6 && copied[2] == 1 && copied[3] == 15);
    (void)point_at(17,23,2);
    CHECK(cuis_state_service(a, 0x1000, 0x1004, 0x1008, 0x100c, 0) == E_OK);
    CHECK(copied[0] == 17 && copied[1] == 23 && copied[2] == 2);
    (void)cuis_pointer_packet(0, 0, 0, NULL, NULL);
    cuis_process_exit(&first); cuis_process_exit(&second);
    CHECK(allocations == frees && !input_bad_idle && input_irqs);
    return 0;
}
