/* Modal pointer ownership is session-wide and independent of draw/focus. */
#define ML(s,a,b) cuis_mouse_lock(s,a,b)
static int mouse_control_checks(void)
{
    LONG a, b, window, own;
    CUIS_CLIENT *ca, *cb;
    CUIS_WINDOW *wb;
    CUIS_POLL_REQUEST redraw_wait = {0};
    CUIS_POLL_RESULT redraw_result;
    ULONG before;
    run = &first; a = cuis_service(CUIS_SESSION_START,0); ca = *find_owner(run);
    run = &second; b = cuis_service(CUIS_SESSION_START,0); cb = *find_owner(run);
    window = cuis_window_service(CUIS_WINDOW_CREATE,200,200,100,100,0);
    CHECK(window >= 0 && cuis_window_service(CUIS_WINDOW_POLICY,window,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,window,0,0,0,0) == E_OK);
    wb = cb->windows;
    run = &first;
    CHECK(ML(1ULL<<32,1,0) == EINVAL && ML(a,3,0) == EINVAL && ML(a,1,2) == EINVAL && ML(a,0,1) == EINVAL);
    CHECK(ML(a,0,0) == EACCDN && ML(b,1,0) == EACCDN);
    CHECK(ML(a,1,1) == E_OK && ML(a,1,0) == E_OK && mouse_depth == 2 && focus_window == wb);
    CHECK(cuis_mouse_active() && !ca->windows);
    run = &second; clear_pointer_fixture(window); run = &first;
    CHECK(point_at(210,210,1) && focus_window == wb && !pointer_activation_drag);
    CHECK(ca->edge_count == 1 && !cb->edge_count && !wb->pointer_count);
    CHECK(cuis_keyboard_event(0x1234) && wb->key_count == 1);
    run = &second;
    CHECK(ML(b,1,0) == EAGAIN && ML(b,0,0) == EACCDN);
    input_sleeps = 0;
    CHECK(cuis_display_lock(b,1,0) == E_OK && cuis_display_redraw(b,0,0,20,20) == E_OK);
    run = &first;
    CHECK(cuis_display_redraw(a,0,0,20,20) == EACCDN); /* Grabs do not grant drawing permission. */
    /* A owns mouse control, B owns BEG_UPDATE and may be waiting for A's
     * mouse. A's redraw must fail before sleeping; use a fake display release
     * so the old blocking implementation fails the test rather than hangs. */
    display_release_owner = &second; input_sleeps = 0;
    CHECK(cuis_display_lock(a,1,1) == EACCDN && !input_sleeps);
    CHECK(mouse_owner == ca && mouse_depth == 2 && display_owner == cb && display_depth == 1);
    CHECK(cuis_display_lock(a,1,0) == EAGAIN);
    CHECK(cuis_display_lock(a,1,CUIS_DISPLAY_TRY_REDRAW) == EACCDN && !input_sleeps);
    /* An actual CUIS endpoint reports the lock conflict only to redraw
     * waiters. The wake leaves both ownership grants in place. */
    redraw_wait.events = CUIS_READY_DISPLAY|CUIS_READY_TIMER;
    CHECK(read_cuis_event(a,&redraw_wait,&redraw_result) == CUIS_READY_TIMER);
    redraw_wait.generation = redraw_wait.initial_events = 0;
    redraw_wait.flags = CUIS_POLL_REDRAW_DISPLAY;
    CHECK(read_cuis_event(a,&redraw_wait,&redraw_result) == (CUIS_READY_DISPLAY|CUIS_READY_TIMER));
    CHECK(mouse_owner == ca && mouse_depth == 2 && display_owner == cb && display_depth == 1);
    CHECK(!input_sleeps);
    display_release_owner = NULL;
    run = &second; CHECK(cuis_display_lock(b,0,0) == E_OK);
    run = &first;
    /* A windowless modal owner captures keyboard only when explicitly asked,
     * retaining the foreign focused window and its queued keys. */
    CHECK(cuis_keyboard_lock(a,1) == EACCDN);
    CHECK(cuis_display_lock(a,1,CUIS_DISPLAY_TRY_REDRAW) == E_OK);
    CHECK(cuis_display_lock(a,0,0) == E_OK);
    CHECK(cuis_display_lock(a,1,1) == E_OK);
    CHECK(cuis_keyboard_lock(1ULL<<32,1) == EINVAL && cuis_keyboard_lock(a,2) == EINVAL);
    CHECK(cuis_keyboard_lock(b,1) == EACCDN && cuis_keyboard_lock(a,0) == EACCDN);
    CHECK(cuis_keyboard_lock(a,1) == E_OK && cuis_keyboard_lock(a,1) == E_OK && keyboard_depth == 2);
    CHECK(cuis_keyboard_event(0x1e0061) && ca->key_count == 1 && wb->key_count == 1 && focus_window == wb);
    run = &second; CHECK(!check_key(b,0)); run = &first;
    CHECK(!check_key(a,0x1e0061) && !ca->key_count);
    CHECK(cuis_keyboard_lock(a,0) == E_OK && keyboard_depth == 1);
    for (before = 0; before < CUIS_KEY_CAPACITY+1; before++) CHECK(cuis_keyboard_event(before));
    CHECK(ca->key_count == CUIS_KEY_CAPACITY);
    CHECK(cuis_keyboard_lock(a,0) == E_OK && !keyboard_owner && !ca->key_count && wb->key_count == 1);
    CHECK(cuis_keyboard_lock(a,1) == E_OK && cuis_keyboard_event(0x2e0063));
    CHECK(cuis_display_lock(a,0,0) == E_OK && !keyboard_owner && !ca->key_count && mouse_depth == 2);
    CHECK(cuis_keyboard_lock(a,0) == EACCDN);
    own = cuis_window_service(CUIS_WINDOW_CREATE,0,0,100,100,0);
    CHECK(own >= 0 && cuis_window_service(CUIS_WINDOW_POLICY,own,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,own,0,0,0,0) == E_OK);
    input_sleeps = 0;
    CHECK(cuis_display_lock(a,1,1) == E_OK && cuis_display_lock(a,1,1) == E_OK && display_depth == 2);
    CHECK(cuis_display_lock(a,0,0) == E_OK && cuis_display_lock(a,0,0) == E_OK && mouse_depth == 2);

    CHECK(cuis_display_redraw(a,0,0,100,100) == EACCDN);
    CHECK(cuis_display_lock(a,1,0) == E_OK);
    ca->windows->redraw = wb->redraw = FALSE;
    CHECK(cuis_display_redraw(b,0,0,100,100) == EACCDN);
    CHECK(cuis_display_redraw(a,0,0,32768,1) == EINVAL);
    CHECK(cuis_display_redraw(a,(UQUAD)(QUAD)-10,(UQUAD)(QUAD)-10,20,20) == E_OK);
    CHECK(ca->windows->redraw && !wb->redraw);
    CHECK(cuis_display_lock(a,0,0) == E_OK);

    run = &second;
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,window,0,0,0,0) == E_OK && ca->edge_count == 1);
    run = &first;
    CHECK(cuis_window_service(CUIS_WINDOW_HIDE,own,0,0,0,0) == E_OK && !pointer_suppressed && ca->edge_count == 1);
    CHECK(point_at(210,210,0) && ca->edge_count == 2 && !cb->edge_count);
    CHECK(focus_window == wb);
    CHECK(point_at(900,700,1) && focus_window == wb && !cb->edge_count);
    CHECK(ML(a,0,0) == E_OK && mouse_depth == 1 && mouse_owner == ca);
    CHECK(ML(a,0,0) == E_OK && !mouse_owner && !keyboard_owner && pointer_suppressed);
    CHECK(point_at(210,210,0) && !pointer_suppressed && !cb->edge_count);
    CHECK(point_at(210,210,1) && cb->edge_count == 1 && focus_window == wb);
    run = &first; CHECK(ML(a,1,0) == EAGAIN); /* Never steal a foreign held drag. */
    release_held_pointer = TRUE; input_sleeps = 0;
    CHECK(ML(a,1,1) == E_OK && input_sleeps == 1 && !pointer_buttons);
    CHECK(ML(a,1,1) == E_OK && mouse_depth == 2);
    run = &second;
    mouse_release_owner = &first; mouse_release_steps = 2; input_sleeps = 0;
    CHECK(ML(b,1,1) == E_OK && input_sleeps == 2 && mouse_owner == cb);
    mouse_depth = 0xffffffffUL;
    CHECK(ML(b,1,0) == ERANGE && mouse_depth == 0xffffffffUL); mouse_depth = 2;
    mouse_release_owner = &second; mouse_release_exit = TRUE;
    run = &first; input_sleeps = 0;
    CHECK(ML(a,1,1) == E_OK && input_sleeps == 1 && !*find_owner(&second));
    CHECK(ML(a,0,0) == E_OK && !cuis_mouse_active());
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,own,0,0,0,0) == E_OK);
    CHECK(point_at(10,10,1) && pointer_capture == ca->windows);
    CHECK(ML(a,1,0) == E_OK); /* Acquiring one's own drag must not deadlock. */
    CHECK(ML(a,1,0) == E_OK);
    CHECK(cuis_display_lock(a,1,0) == E_OK && cuis_keyboard_lock(a,1) == E_OK);
    CHECK(cuis_keyboard_event(0x1e0061) && keyboard_owner == ca);
    before = frees;
    CHECK(cuis_service(CUIS_SESSION_END,a) == E_OK && frees > before && !mouse_owner && !keyboard_owner && pointer_suppressed);
    CHECK(point_at(900,700,0) && !pointer_suppressed); /* Consumed orphan release. */
    CHECK(allocations == frees && !input_bad_idle && input_irqs);
    return 0;
}
static int fresh_mouse_checks(void)
{
    LONG session, window;
    CUIS_CLIENT *client;
    CUIS_POINTER history[CUIS_POINTER_CAPACITY];
    ULONG head, recent, buttons;
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;

    run = &first; session = cuis_service(CUIS_SESSION_START,0); client = *find_owner(run);
    window = cuis_window_service(CUIS_WINDOW_CREATE,0,20,200,150,0);
    CHECK(window >= 0 && cuis_window_service(CUIS_WINDOW_SHOW,window,0,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY,window,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,window,0,0,0,0) == E_OK);
    refresh_pointer_bounds(); pointer_suppressed = pointer_legacy_drag = FALSE;
    CHECK(point_at(40,60,0) && point_at(40,60,1) && point_at(40,60,0));
    CHECK(client->edge_count == 2);
    head = client->edge_head; recent = client->recent_count; buttons = client->recent_buttons;
    memcpy(history,client->button_edges,sizeof(history));
    CHECK(test_surface_install(session,19) == E_OK);
    CHECK(point_at(30,8,0) && client->edge_count == 2);
    CHECK(ML(session,CUIS_MOUSE_FRESH,1) == E_OK && !client->edge_count && client->isolated_mouse);
    CHECK(ML(session,CUIS_MOUSE_FRESH,0) == EACCDN);
    CHECK(ML(session,1,0) == E_OK && mouse_depth == 2);
    CHECK(ML(session,0,0) == E_OK && client->isolated_mouse);
    request.events = CUIS_READY_BUTTON|CUIS_READY_TIMER;
    request.button_mask = request.button_state = request.clicks = 1;
    CHECK(read_cuis_event(session,&request,&record) == CUIS_READY_TIMER); /* Old press is not a menu selection. */
    CHECK(point_at(40,60,1) && point_at(40,60,0));
    request.generation = request.initial_events = request.button_state = 0;
    CHECK(read_cuis_event(session,&request,&record) == (CUIS_READY_BUTTON|CUIS_READY_TIMER));
    CHECK(ML(session,0,0) == E_OK && !client->isolated_mouse && client->edge_count == 2);
    CHECK(client->edge_head == head && client->recent_count == recent && client->recent_buttons == buttons);
    CHECK(!memcmp(history,client->button_edges,sizeof(history)));
    request.generation = request.initial_events = 0;
    request.button_state = 1;
    CHECK(read_cuis_event(session,&request,&record) == (CUIS_READY_BUTTON|CUIS_READY_TIMER));
    CHECK(record.x == 40 && record.y == 60 && (record.buttons&1));
    request.generation = request.initial_events = request.button_state = 0;
    CHECK(read_cuis_event(session,&request,&record) == (CUIS_READY_BUTTON|CUIS_READY_TIMER));
    CHECK(record.x == 40 && record.y == 60 && !(record.buttons&1));
    CHECK(!client->edge_count);
    CHECK(ML(session,CUIS_MOUSE_FRESH,1) == E_OK);
    cuis_process_exit(&first);
    CHECK(!mouse_owner && allocations == frees);
    return 0;
}
#undef ML
