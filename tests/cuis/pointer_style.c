/* Copied pointer styles follow authoritative focus/grab/lifetime state. */
static int pointer_style_checks(void)
{
    LONG a,b,wa,wb;
    CUIS_WINDOW *captured;
    MFORM *form = (MFORM *)stream_input;
    CHECK(sizeof(MFORM) == 74 && __builtin_offsetof(MFORM,mf_bg) == 6 && __builtin_offsetof(MFORM,mf_fg) == 8);
    run = &first; a = cuis_service(CUIS_SESSION_START,0);
    CHECK(!(*find_owner(run))->pointer_style_set && !(*find_owner(run))->pointer_hidden);
    CHECK(a >= 0 && cuis_pointer_style(a,0,0) == EIMBA);
    CHECK(cuis_pointer_style(a,0x10000,32768) == EINVAL);
    CHECK(cuis_pointer_style(1ULL << 32,0x10000,0) == EINVAL);
    memset(form,0,sizeof(*form)); form->mf_fg = 1; form->mf_mask[0] = 0xffff;
    CHECK(cuis_pointer_style(a,0x10000,2) == E_OK && displayed_style && displayed_hidden && displayed_pointer.mf_fg == 1);
    form->mf_fg = 99; cuis_pointer_sync();
    CHECK(displayed_pointer.mf_fg == 1); /* The kernel retained a copy. */
    fail_copy = TRUE;
    CHECK(cuis_pointer_style(a,0x10000,0) == EIMBA && displayed_hidden);
    fail_copy = FALSE;
    wa = cuis_window_service(CUIS_WINDOW_CREATE,20,30,100,80,0);
    CHECK(wa >= 0 && cuis_window_service(CUIS_WINDOW_SHOW,wa,0,0,0,0) == E_OK);
    run = &second; b = cuis_service(CUIS_SESSION_START,0);
    CHECK(cuis_pointer_style(a,0x10000,0) == EACCDN);
    form->mf_fg = 2;
    CHECK(cuis_pointer_style(b,0x10000,0) == E_OK && displayed_pointer.mf_fg == 1 && displayed_hidden);
    wb = cuis_window_service(CUIS_WINDOW_CREATE,140,30,100,80,0);
    CHECK(wb >= 0 && cuis_window_service(CUIS_WINDOW_SHOW,wb,0,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY,wb,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wb,0,0,0,0) == E_OK);
    CHECK(displayed_pointer.mf_fg == 2 && !displayed_hidden);
    CHECK(cuis_pointer_update(a,CUIS_POINTER_HIDE,0) == EACCDN);
    CHECK(cuis_pointer_update(b,CUIS_POINTER_HIDE,0) == E_OK && displayed_hidden);
    CHECK(cuis_pointer_update(b,CUIS_POINTER_HIDE,0) == E_OK && displayed_hidden);
    CHECK(cuis_pointer_update(b,CUIS_POINTER_SHOW,0) == E_OK && displayed_hidden);
    form->mf_fg = 3;
    CHECK(cuis_pointer_update(b,CUIS_POINTER_FORM,0x10000) == E_OK &&
          displayed_pointer.mf_fg == 3 && displayed_hidden);
    form->mf_fg = 2;
    CHECK(cuis_pointer_style(b,0x10000,1) == E_OK && displayed_hidden);
    CHECK(cuis_pointer_update(b,CUIS_POINTER_SHOW_RESET,0) == E_OK && displayed_hidden);
    CHECK(cuis_pointer_style(b,0x10000,0) == E_OK && displayed_pointer.mf_fg == 2 && !displayed_hidden);
#if CONF_WITH_USER_CALLBACKS
    {
        UQUAD packet;
        LONG x, y;
        pointer_legacy_drag = pointer_suppressed = FALSE;
        CHECK(point_at(200,60,0));
        packet = pointer_packet_generation;
        x = 201; y = 61;
        cuis_pointer_callback_result(&second,packet,&x,&y);
        CHECK(x == 201 && y == 61 && pointer_x == x && pointer_y == y);
        x = 45; y = 50;
        cuis_pointer_callback_result(&second,packet,&x,&y);
        CHECK(x == 201 && y == 61);
        x = 200; y = 60;
        cuis_pointer_callback_result(&first,packet,&x,&y);
        CHECK(x == -1 && y == -1);
        CHECK(point_at(203,63,0));
        x = 200; y = 60;
        cuis_pointer_callback_result(&second,packet,&x,&y);
        CHECK(x == -1 && y == -1 && pointer_x == 203 && pointer_y == 63);
    }
#endif
    run = &first;
    CHECK(test_surface_install(a,40) == E_OK);
    pointer_suppressed = pointer_legacy_drag = FALSE;
    CHECK(point_at(200,5,0) && displayed_pointer.mf_fg == 1 && displayed_hidden);
    CHECK(point_at(200,60,0) && displayed_pointer.mf_fg == 2 && !displayed_hidden);
    CHECK(point_at(200,60,1) && point_at(200,5,1) && displayed_pointer.mf_fg == 2 && !displayed_hidden);
    CHECK(point_at(200,5,0) && displayed_pointer.mf_fg == 1 && displayed_hidden);
    CHECK(point_at(200,5,1) && point_at(200,60,1) && displayed_pointer.mf_fg == 1 && displayed_hidden);
    CHECK(point_at(200,60,0) && displayed_pointer.mf_fg == 2 && !displayed_hidden);
    CHECK(test_surface_install(a,0) == E_OK);
    CHECK(cuis_mouse_lock(a,1,0) == E_OK && displayed_pointer.mf_fg == 1 && displayed_hidden);
    CHECK(cuis_mouse_lock(a,0,0) == E_OK && displayed_pointer.mf_fg == 2 && !displayed_hidden);
    CHECK(cuis_mouse_lock(a,CUIS_MOUSE_FRESH,0) == E_OK && displayed_pointer.mf_fg == 1);
    CHECK(cuis_mouse_lock(a,0,0) == E_OK && (*find_owner(run))->pointer_style_set);
    CHECK(displayed_pointer.mf_fg == 2 && !displayed_hidden);
    /* Content capture survives focus transfer, but hiding its window must
     * publish the focused owner's cursor without requiring another packet. */
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wa,0,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY,wa,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wa,0,0,0,0) == E_OK);
    pointer_suppressed = pointer_legacy_drag = FALSE;
    CHECK(point_at(60,60,1) && pointer_capture && pointer_capture->handle == (ULONG)wa);
    captured = pointer_capture;
    run = &second;
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wb,0,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY,wb,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wb,0,0,0,0) == E_OK);
    CHECK(displayed_pointer.mf_fg == 1 && displayed_hidden);
    run = &first;
    CHECK(cuis_window_service(CUIS_WINDOW_HIDE,wa,0,0,0,0) == E_OK);
    CHECK(!pointer_capture && displayed_pointer.mf_fg == 2 && !displayed_hidden);
    CHECK(point_at(60,60,0));
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,wa,0,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wa,0,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY,wa,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wa,0,0,0,0) == E_OK);
    pointer_capture = captured;
    pointer_control_drag = TRUE;
    run = &second;
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wb,0,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY,wb,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_RAISE,wb,0,0,0,0) == E_OK);
    /* Focus transfer may itself invalidate border capture. Force a stale
     * control capture to exercise cancellation independently of focus. */
    pointer_capture = captured;
    pointer_control_drag = TRUE;
    cuis_pointer_sync();
    CHECK(displayed_pointer.mf_fg == 1 && displayed_hidden);
    cancel_controls(pointer_capture);
    CHECK(!pointer_capture && displayed_pointer.mf_fg == 2 && !displayed_hidden);
    cuis_process_exit(&second);
    CHECK(displayed_pointer.mf_fg == 1 && displayed_hidden);
    cuis_process_exit(&first);
    CHECK(!displayed_style && !displayed_hidden && !pointer_fallback && allocations == frees);
    return 0;
}
