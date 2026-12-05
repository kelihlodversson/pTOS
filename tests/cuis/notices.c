/* Kernel notices stay generic; only libaes builds AES message bytes. */
static CUIS_NOTICE_STATE notice_snapshot;
static LONG test_notice_peek(LONG session)
{
    LONG result = cuis_notice_service(CUIS_NOTICE_PEEK,session,0x20000,0,0,0,0);

    if (result > 0) memcpy(&notice_snapshot,stream_output,sizeof(notice_snapshot));
    return result;
}
#define NP(s) test_notice_peek(s)
#define PUB(s,w,k) cuis_notice_service(CUIS_NOTICE_PUBLISH,s,w,k,notice_snapshot.sequence,0x10000,16)
static int notice_checks(void)
{
    LONG a, b, sa, sb, result;
    ULONG before;
    CUIS_WINDOW *wa, *wb;
    CUIS_DISPLAY_STATE display;
    CUIS_WINDOW_STATE window;
    next_handle = next_window_handle = 0;
    run = &first; sa = cuis_service(CUIS_SESSION_START, 0);
    a = cuis_window_service(CUIS_WINDOW_CREATE, 0, 0, 100, 100, 0);
    CHECK(a >= 0 && cuis_window_service(CUIS_WINDOW_POLICY, a, 2, 0, 0, 0) == EINVAL);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY, a, 1, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW, a, 0, 0, 0, 0) == E_OK);
    wa = (*find_owner(run))->windows;
    CHECK(focus_window == wa && wa->notices == CUIS_NOTICE_REDRAW);
    run = &second; sb = cuis_service(CUIS_SESSION_START, 0);
    b = cuis_window_service(CUIS_WINDOW_CREATE, 50, 50, 100, 100, 0);
    CHECK(b >= 0 && cuis_window_service(CUIS_WINDOW_POLICY, b, 1, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW, b, 0, 0, 0, 0) == E_OK);
    wb = (*find_owner(run))->windows;
    CHECK(focus_window == wb && window_front == wb);
    CHECK(cuis_display_info(0x20000) == E_OK);
    memcpy(&display, stream_output, sizeof(display));
    CHECK(display.first_window == wb->identifier && display.first_owner == find_handle(sb)->aes_id &&
          display.next_window == wa->identifier && display.last_window == wa->identifier);
    CHECK(cuis_window_info(wa->identifier, 0x20000) == E_OK);
    memcpy(&window, stream_output, sizeof(window));
    CHECK(window.owner == find_handle(sa)->aes_id && window.visible == 1 && window.above == wb->identifier && !window.below);
    run = &first;
    CHECK(read_ready_events(sa,CUIS_READY_NOTICE|CUIS_READY_TIMER,0) ==
          (CUIS_READY_NOTICE | CUIS_READY_TIMER));
    CHECK(NP(sa) == CUIS_NOTICE_REDRAW && notice_snapshot.window == (ULONG)a && notice_snapshot.identifier == wa->identifier);
    fail_copy = TRUE;
    CHECK(NP(sa) == EIMBA && PUB(sa, a, CUIS_NOTICE_REDRAW) == EIMBA && wa->notices);
    fail_copy = FALSE;
    CHECK(PUB(sa, b, CUIS_NOTICE_REDRAW) == E_CHNG);
    before = allocations;
    fail_allocation = TRUE;
    CHECK(PUB(sa, a, CUIS_NOTICE_REDRAW) == ENSMEM && wa->notices);
    fail_allocation = FALSE;
    CHECK(allocations == before);
    stream_input[0] = 77;
    CHECK(PUB(sa, a, CUIS_NOTICE_REDRAW) == E_OK && !wa->notices);
    CHECK(cuis_stream_service(CUIS_STREAM_READ, sa, 0x20000, 16, 0, 0) == 16 && stream_output[0] == 77);
    CHECK(cuis_notice_service(CUIS_NOTICE_PEEK,sa,0,0,0,0,0) == 0);
    damage_windows();
    CHECK(NP(sa) == CUIS_NOTICE_REDRAW);
    copy_from_user_hook = damage_windows;
    CHECK(PUB(sa,a,CUIS_NOTICE_REDRAW) == E_CHNG && (wa->notices & CUIS_NOTICE_REDRAW));
    CHECK(NP(sa) == CUIS_NOTICE_REDRAW);
    notice_withdraw_on_copy = TRUE;
    CHECK(PUB(sa,a,CUIS_NOTICE_REDRAW) == E_CHNG && !input_bad_idle);
    CHECK(!(*find_owner(run))->stream_bytes && !wa->notices);
    /* Clicking a visible part of the background requests topping, not focus. */
    input_pointer_source = FALSE; wa->pointer_head = wa->pointer_count = 0;
    pointer_initialized = TRUE; pointer_seen = TRUE; pointer_width = pointer_height = 200;
    pointer_x = pointer_y = 10; pointer_buttons = 0;
    pointer_capture = pointer_hover = NULL; pointer_suppressed = pointer_legacy_drag = FALSE;
    CHECK(cuis_pointer_packet(0, 0, 1, NULL, NULL));
    CHECK(focus_window == wb && window_front == wb && wa->notices == CUIS_NOTICE_ACTIVATE && !wa->pointer_count);
    CHECK(cuis_pointer_packet(0, 0, 0, NULL, NULL) && !pointer_activation_drag && !pointer_capture);
    CHECK(cuis_keyboard_event(0x1234) && wb->key_count == 1 && !wa->key_count);
    damage_windows();
    CHECK(wa->notices == (CUIS_NOTICE_ACTIVATE | CUIS_NOTICE_REDRAW) && NP(sa) == CUIS_NOTICE_ACTIVATE);
    (*find_owner(run))->stream_bytes = CUIS_STREAM_BYTES;
    CHECK(PUB(sa, a, CUIS_NOTICE_ACTIVATE) == EAGAIN && wa->notices == (CUIS_NOTICE_ACTIVATE | CUIS_NOTICE_REDRAW));
    (*find_owner(run))->stream_bytes = 0;
    CHECK(PUB(sa, a, CUIS_NOTICE_ACTIVATE) == E_OK && wa->notices == CUIS_NOTICE_REDRAW);
    CHECK(NP(sa) == CUIS_NOTICE_REDRAW);
    CHECK(PUB(sa, a, CUIS_NOTICE_REDRAW) == E_OK && !wa->notices);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE, a, 0, 0, 0, 0) == E_OK && focus_window == wa && window_front == wa);
    CHECK(!wb->key_count && cuis_keyboard_event(0x5678) && wa->key_count == 1);
    CHECK(cuis_window_service(CUIS_WINDOW_LOWER, a, 0, 0, 0, 0) == E_OK && focus_window == wb && window_front == wb);
    run = &second;
    CHECK(cuis_display_lock(sb, 1, 1) == E_OK);
    run = &first;
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE, a, 0, 0, 0, 0) == EAGAIN);
    run = &second;
    CHECK(cuis_display_lock(sb, 0, 0) == E_OK);
    cuis_process_exit(&second);
    CHECK(focus_window == wa && window_front == wa);
    run = &first;
    CHECK(cuis_window_service(CUIS_WINDOW_HIDE, a, 0, 0, 0, 0) == E_OK && !wa->notices);
    CHECK(cuis_display_info(0x20000) == E_OK);
    memcpy(&display, stream_output, sizeof(display));
    CHECK(!display.first_window && !display.last_window);
    result = cuis_service(CUIS_SESSION_END, sa);
    CHECK(result == E_OK && allocations == frees && !pointer_activation_drag);
    return 0;
}
#undef NP
#undef PUB
