/* Generic top-strip ownership and input remain independent of GEM trees. */
static int surface_checks(void)
{
    LONG a, b, c, window, previous_ticket;
    CUIS_RECT rect;
    CUIS_CLIENT *previous, *next;
    next_handle = next_window_handle = 0;
    run = &first; a = cuis_service(CUIS_SESSION_START,0);
    run = &second; b = cuis_service(CUIS_SESSION_START,0);
    CHECK(test_surface_install(a,20) == EACCDN);
    CHECK(test_surface_install(b,display_height) == EINVAL);
    CHECK(test_surface_install(b,20) == E_OK);
    CHECK((test_surface_work(b,TRUE) & (CUIS_SURFACE_OWNED|CUIS_SURFACE_DIRTY)) == 3);
    CHECK(cuis_surface_service(CUIS_SURFACE_STATUS,b,CUIS_SURFACE_PEEK,0) == CUIS_SURFACE_OWNED);
    CHECK(!focus_window && cuis_keyboard_event(0x1e0061));
    CHECK(test_surface_install(b,20) == E_OK);
    CHECK(!check_key(b,0x1e0061));
    CHECK(cuis_surface_service(CUIS_SURFACE_STATUS,b,3,0) == EINVAL);
    run = &first;
    CHECK(cuis_display_lock(a,1,1) == E_OK);
    CHECK(cuis_vdi_clip(0,&rect) && rect.y == 20 && rect.height == display_height-20);
    run = &second;
    CHECK(test_surface_install(b,21) == EAGAIN);
    run = &first;
    CHECK(test_surface_install(a,19) == E_OK);
    CHECK(cuis_vdi_clip(0,&rect) && rect.y == 0 && rect.height == display_height);
    CHECK(cuis_display_lock(a,0,0) == E_OK);
    CHECK(read_ready_events(a,CUIS_READY_SURFACE,0) == CUIS_READY_SURFACE);
    CHECK(test_surface_work(a,TRUE) & CUIS_SURFACE_DIRTY);
    window = cuis_window_service(CUIS_WINDOW_CREATE,0,0,100,100,0);
    CHECK(window >= 0 && cuis_window_service(CUIS_WINDOW_SHOW,window,0,0,0,0) == E_OK);
    CHECK(read_region(window,0) == 1 && copied[1] == 19 && copied[3] == 81);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY,window,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,window,0,0,0,0) == E_OK);
    run = &second;
    CHECK(test_surface_install(b,20) == E_OK);
    run = &first;
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY,window,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,window,0,0,0,0) == E_OK);
    /* Raising an already focused window retains the explicit current
     * surface; an actual focus transition hands it back. */
    CHECK(cuis_window_service(CUIS_WINDOW_HIDE,window,0,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,window,0,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY,window,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,window,0,0,0,0) == E_OK);
    CHECK(cuis_surface_service(CUIS_SURFACE_STATUS,a,CUIS_SURFACE_PEEK,0) & CUIS_SURFACE_OWNED);
    refresh_pointer_bounds();
    pointer_suppressed = pointer_legacy_drag = FALSE;
    CHECK(cuis_pointer_packet((WORD)(5-pointer_x),(WORD)(5-pointer_y),0,NULL,NULL));
    CHECK(test_surface_work(a,FALSE) & CUIS_SURFACE_POINTER);
    CHECK(test_surface_work(a,TRUE) & CUIS_SURFACE_POINTER);
    CHECK(cuis_pointer_packet(0,0,1,NULL,NULL) && surface_capture == *find_owner(&first));
    CHECK(cuis_mouse_lock(a,1,1) == E_OK);
    CHECK(cuis_pointer_packet(0,0,0,NULL,NULL));
    CHECK(cuis_mouse_lock(a,0,0) == E_OK);
    cuis_process_exit(&first);
    run = &second;
    CHECK(cuis_surface_service(CUIS_SURFACE_STATUS,b,CUIS_SURFACE_PEEK,0) & CUIS_SURFACE_OWNED);
    CHECK(test_surface_install(b,0) == E_OK && !surface_owner);
    cuis_process_exit(&second);
    CHECK(!surface_owner && !surface_capture && allocations == frees);
    run = &first; a = cuis_service(CUIS_SESSION_START,0);
    run = &second; b = cuis_service(CUIS_SESSION_START,0);
    CHECK(test_surface_install(b,20) == E_OK);
    run = &first;
    CHECK(test_surface_install(a,19) == E_OK);
    run = &third; c = cuis_service(CUIS_SESSION_START,0);
    CHECK(test_surface_install(c,18) == E_OK);
    previous = surface_owner; next = surface_front->surface_next;
    run = &first;
    CHECK(cuis_surface_service(CUIS_SURFACE_BEGIN,a,25,0) == EACCDN);
    CHECK(cuis_display_lock(a,1,1) == E_OK);
    CHECK(cuis_surface_service(CUIS_SURFACE_BEGIN,a,25,0) > 0);
    CHECK(surface_owner == previous && surface_front == previous && surface_front->surface_next == next);
    CHECK((*find_owner(run))->surface_height == 19 && cuis_vdi_clip(0,&rect) && rect.y == 0);
    CHECK(test_surface_install(a,26) == EACCDN);
    run = &second;
    CHECK(cuis_surface_service(CUIS_SURFACE_END,b,surface_ticket,0) == EACCDN);
    run = &first;
    CHECK(cuis_surface_service(CUIS_SURFACE_END,a,surface_ticket,0) == E_OK);
    CHECK(surface_owner == previous && surface_front == previous && previous->surface_next == next);
    CHECK(cuis_vdi_clip(0,&rect) && rect.y == 18);
    previous_ticket = cuis_surface_service(CUIS_SURFACE_BEGIN,a,25,0);
    CHECK(previous_ticket > 0);
    CHECK(cuis_display_lock(a,0,0) == E_OK && !surface_painter);
    CHECK(surface_owner == previous && previous->surface_next == next);
    CHECK(cuis_display_lock(a,1,1) == E_OK);
    CHECK(cuis_surface_service(CUIS_SURFACE_BEGIN,a,25,0) > previous_ticket);
    CHECK(cuis_surface_service(CUIS_SURFACE_END,a,previous_ticket,1) == EACCDN);
    fixture_tid = 2;
    CHECK(cuis_surface_service(CUIS_SURFACE_END,a,surface_ticket,1) == EACCDN);
    cuis_thread_exit(1);
    CHECK(!surface_painter && !display_owner && surface_owner == previous);
    CHECK(cuis_display_lock(a,1,1) == E_OK);
    CHECK(cuis_surface_service(CUIS_SURFACE_BEGIN,a,25,0) > previous_ticket);
    run = &third;
    cuis_process_exit(&third);
    run = &first;
    CHECK(cuis_surface_service(CUIS_SURFACE_END,a,surface_ticket,0) == E_OK);
    CHECK((*find_owner(run))->surface_height == 19 && !surface_painter);
    CHECK(cuis_display_lock(a,0,0) == E_OK);
    fixture_tid = 1;
    run = &first;
    CHECK(cuis_surface_service(CUIS_SURFACE_STATUS,a,CUIS_SURFACE_PEEK,0) & CUIS_SURFACE_OWNED);
    cuis_process_exit(&first);
    run = &second;
    CHECK(cuis_surface_service(CUIS_SURFACE_STATUS,b,CUIS_SURFACE_PEEK,0) & CUIS_SURFACE_OWNED);
    cuis_process_exit(&second);
    CHECK(!surface_front && !surface_owner && allocations == frees);
    return 0;
}

/* Deferred focus must run after capture cleanup and after exit-owned locks. */
static int surface_cleanup_checks(void)
{
    LONG a, b, c, wa, wb;
    int mode;
    for (mode = 0; mode < 2; mode++) {
        run = &first; a = cuis_service(CUIS_SESSION_START,0);
        wa = cuis_window_service(CUIS_WINDOW_CREATE,0,30,100,100,0);
        CHECK(wa >= 0 && cuis_window_service(CUIS_WINDOW_POLICY,wa,1,0,0,0) == E_OK);
        CHECK(cuis_window_service(CUIS_WINDOW_SHOW,wa,0,0,0,0) == E_OK);
        run = &second; b = cuis_service(CUIS_SESSION_START,0);
        wb = cuis_window_service(CUIS_WINDOW_CREATE,200,30,100,100,0);
        CHECK(wb >= 0 && cuis_window_service(CUIS_WINDOW_POLICY,wb,1,0,0,0) == E_OK);
        CHECK(cuis_window_service(CUIS_WINDOW_SHOW,wb,0,0,0,0) == E_OK);
        CHECK(test_surface_install(b,19) == E_OK);
        run = &third; c = cuis_service(CUIS_SESSION_START,0);
        CHECK(test_surface_install(c,19) == E_OK);
        run = &first;
        CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wa,0,0,0,0) == E_OK);
        if (!mode) {
            CHECK(test_surface_install(a,19) == E_OK);
            pointer_suppressed = pointer_legacy_drag = FALSE;
            CHECK(point_at(5,5,0) && point_at(5,5,1) && surface_capture);
            CHECK(cuis_mouse_lock(a,1,1) == E_OK);
            run = &second;
            CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wb,0,0,0,0) == E_OK);
            CHECK(surface_focus_pending && surface_owner == *find_owner(&first));
            run = &first;
            CHECK(cuis_mouse_lock(a,0,0) == E_OK);
            CHECK(surface_owner == *find_owner(&second) && !surface_focus_pending);
            CHECK(point_at(5,5,0));
        } else {
            CHECK(cuis_display_lock(a,1,1) == E_OK);
            CHECK(cuis_window_service(CUIS_WINDOW_HIDE,wa,0,0,0,0) == E_OK);
            CHECK(focus_window && focus_window->client == *find_owner(&second));
            CHECK(surface_focus_pending && surface_owner == *find_owner(&third));
        }
        cuis_process_exit(&first);
        CHECK(!display_owner && surface_owner == *find_owner(&second));
        cuis_process_exit(&second); cuis_process_exit(&third);
        CHECK(!surface_owner && !surface_front && allocations == frees);
    }
    return 0;
}
