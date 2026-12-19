/* Included by the host CUIS fixture. Model RAMFS and scanout while running
 * the production window ownership, stacking, sampling and compositor. */
struct cdis_image {
    ULONG revision, refs, color, width;
    BOOL invert, transparent_first_pixel;
};
static CDIS_IMAGE test_images[3];
static ULONG test_scanout[10 * 72], test_composition[10 * 72];
static unsigned long span_count;
static ULONG slice_checkpoints = UINT32_MAX;
static BOOL scanout_running;

BOOL cdis_scanout_running(void) { return scanout_running; }

void cdis_slice_start(CDIS_SLICE *slice, BOOL scheduled)
{
    (void)scheduled;
    slice->bytes_left = slice_checkpoints;
}

BOOL cdis_slice_continue(CDIS_SLICE *slice, ULONG bytes_written)
{
    (void)bytes_written;
    return --slice->bytes_left != 0;
}

void kaspace_sample_shared(ULONG budget) { (void)budget; }
BOOL cdis_image_covers(const CDIS_IMAGE *image, ULONG width, ULONG height)
{
    (void)height;
    return image && (!image->width || image->width >= width);
}
BOOL cdis_image_is_opaque(const CDIS_IMAGE *image) { return !image->invert && !image->transparent_first_pixel; }
BOOL cdis_image_is_invert(const CDIS_IMAGE *image) { return image->invert; }

const UBYTE *physbase(void) { return (const UBYTE *)test_scanout; }
uintptr_t kowner_irq_save(void) { return cuis_input_lock(); }
void kowner_irq_restore(uintptr_t flags) { cuis_input_unlock(flags); }
LONG cdis_image_acquire(ULONG fd, CDIS_IMAGE **result)
{
    if (fd >= 3) return EIHNDL;
    *result = &test_images[fd];
    (*result)->refs++;
    return E_OK;
}
void cdis_image_pin(CDIS_IMAGE *image)
{
    image->refs++;
}
void cdis_image_unpin(CDIS_IMAGE *image)
{
    image->refs--;
}
void cdis_image_release(CDIS_IMAGE *image)
{
    if (image) image->refs--;
}
void cdis_image_retire(CDIS_IMAGE *image)
{
    cdis_image_release(image);
}
void cdis_image_size(const CDIS_IMAGE *image, ULONG *width, ULONG *height)
{
    *width = image->width ? image->width : 72;
    *height = 10;
}
void cdis_reap_images(void) { }
ULONG cdis_image_revision(CDIS_IMAGE *image) { return image->revision; }
ULONG cdis_image_coverage(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG n, BOOL *opaque)
{
    (void)y;
    *opaque = !image->transparent_first_pixel || x != 0;
    if (!*opaque) return 1;
    return n;
}
void cdis_image_span(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG n, UBYTE *dst, UBYTE format)
{
    ULONG i;
    for (i = 0; i < n; i++) {
        ULONG color = image->color + x + i + y * 16;
        if (format == SCREEN_PIXEL_RGB565) {
            UWORD packed = ((color >> 8) & 0xf800) | ((color >> 5) & 0x07e0) | ((color >> 3) & 0x1f);
            memcpy(dst + i * 2, &packed, sizeof(packed));
        } else {
            memcpy(dst + i * 4, &color, sizeof(color));
        }
    }
    span_count++;
}

static int composition_checks(void)
{
    SCREEN_MODE_DESC mode;
    LONG session, rear, front, gap;
    CUIS_WINDOW *unbacked;
    unsigned long spans;
    ULONG i, notifications;
    MFORM pointer = {1, 0, 1, 0, 2, {0xe000}, {0x6000}};
    display_width = 8; display_height = 5;
    {
        const CDIS_RECT bounds = {0, 0, 5, 1};
        const CDIS_LAYER overlays[] = {
            { &test_images[0], 1, 0, 2, 1, FALSE },
            { &test_images[1], 2, 0, 2, 1, FALSE }
        };

        screen_get_current_mode_desc(&mode);
        test_images[0].invert = test_images[1].invert = TRUE;
        for (i = 0; i < 5; i++) test_scanout[i] = 0xa1123456;
        cdis_compose_rows(&mode, (UBYTE *)test_scanout, overlays, 2, &bounds);
        CHECK(test_scanout[0] == 0xa1123456 && test_scanout[1] == 0xa1edcba9 &&
              test_scanout[2] == 0xa1123456 && test_scanout[3] == 0xa1edcba9 &&
              test_scanout[4] == 0xa1123456);
        test_images[0].invert = test_images[1].invert = FALSE;
    }
    {
        const CDIS_RECT bounds = {0, 0, 2, 1};
        const CDIS_LAYER layers[] = {
            { &test_images[0], 0, 0, 1, 1, TRUE },
            { &test_images[1], 0, 0, 2, 1, FALSE }
        };
        UWORD pixels[2];

        mode.pixel_format = SCREEN_PIXEL_RGB565;
        test_images[0].color = 0xff0000;
        test_images[1].color = 0x00fffe;
        cdis_compose_rows(&mode, (UBYTE *)pixels, layers, 2, &bounds);
        CHECK(pixels[0] == ((22 << 11) | (19 << 5) | 9) && pixels[1] == 0x07ff);
    }
    /* A left-clipped form must save only real scanout pixels. Moving while
     * paused and repainting beneath it must preserve the newer pixels. */
    test_scanout[0] = 0x123456; test_scanout[1] = 0x654321;
    test_scanout[2] = 0x789abc;
    cdis_cursor_set(0,0,&pointer,FALSE);
    CHECK(test_scanout[0] == 0xff0000 && test_scanout[1] == 0xff0000 &&
          test_scanout[2] == 0x789abc);
    cdis_cursor_pause(TRUE); cdis_cursor_pause(TRUE);
    CHECK(test_scanout[0] == 0x123456 && test_scanout[1] == 0x654321);
    cdis_cursor_set(1,0,&pointer,FALSE);
    test_scanout[1] = 0xabcdef;
    cdis_cursor_pause(FALSE);
    CHECK(test_scanout[1] == 0xabcdef);
    cdis_cursor_pause(FALSE);
    CHECK(test_scanout[0] == 0xffffff && test_scanout[1] == 0xff0000);
    cdis_cursor_set(0,0,NULL,TRUE);
    CHECK(test_scanout[0] == 0x123456 && test_scanout[1] == 0xabcdef &&
          test_scanout[2] == 0x789abc);
    cdis_cursor_pause(TRUE);
    run = &first;
    next_handle = next_window_handle = 0;
    session = cuis_service(CUIS_SESSION_START, 0);
    CHECK(session >= 0);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, CUIS_REGION_BACKGROUND, 0, 0, 0, 0) == EACCDN);
    CHECK(console_scanout_visible);
    CHECK(cuis_display_lock(session, 1, 0) == E_OK && cuis_background(session, 1) == E_OK);
    CHECK(!console_scanout_visible && !background_front->background);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, CUIS_REGION_BACKGROUND, 0, 0, 0, 0) == E_OK);
    CHECK(cuis_display_lock(session, 0, 0) == E_OK);
    rear = cuis_window_service(CUIS_WINDOW_CREATE, -1LL, 0, 5, 4, 0);
    front = cuis_window_service(CUIS_WINDOW_CREATE, 2, 1, 4, 3, 0);
    CHECK(rear >= 0 && front >= 0);
    CHECK(cuis_window_service(CUIS_WINDOW_OUTSET, front, 1, 1, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, 1, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, front, 2, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, front, 9, 0, 0, 0) == EIHNDL);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW, rear, 0, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW, front, 0, 0, 0, 0) == E_OK);
    run = &second;
    CHECK(cuis_service(CUIS_SESSION_START, 0) >= 0);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, front, 0, 0, 0, 0) == EACCDN);
    cuis_process_exit(run);
    run = &first;
    test_images[0].color = 100; test_images[1].color = 200; test_images[2].color = 300;
    for (i = 0; i < 50; i++) test_scanout[i] = 0xabababab;
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[0] == 201 && test_scanout[11] == 218 && test_scanout[12] == 300);
    CHECK(test_scanout[17] == 123 && test_scanout[18] == 0xabababab);
#if CONF_WITH_AES_OPAQUE_MOVES
    CHECK(cuis_display_lock(session, 1, 0) == E_OK);
    pointer_capture = window_front;
    pointer_control_drag = TRUE;
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, CUIS_REGION_BACKGROUND, CUIS_SURFACE_DETACH, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_MOVE_PREVIEW, front, 1, 1, CUIS_MOVE_DRAG, 0) == EACCDN);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, CUIS_REGION_BACKGROUND, 0, 0, 0, CUIS_SURFACE_DRAWN) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_MOVE_PREVIEW, front, 1, 1, CUIS_MOVE_DRAG, 0) == EACCDN);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, front, 2, 0, 0, CUIS_SURFACE_DRAWN) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, 1, 0, 0, CUIS_SURFACE_DRAWN) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, 1, 0, 0, CUIS_SURFACE_PARTIAL) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_MOVE_PREVIEW, front, 1, 1, CUIS_MOVE_DRAG, 0) == EACCDN);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, 1, 0, 0, CUIS_SURFACE_DRAWN) == E_OK);
    test_images[1].width = 4;
    CHECK(cuis_window_service(CUIS_WINDOW_MOVE_PREVIEW, front, 1, 1, CUIS_MOVE_DRAG, 0) == EACCDN);
    test_images[1].width = 0;
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, 1, 1, 0, CUIS_SURFACE_DRAWN) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_MOVE_PREVIEW, front, 1, 1, CUIS_MOVE_DRAG, 0) == EACCDN);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, CUIS_SURFACE_DETACH, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_MOVE_PREVIEW, front, 1, 1, CUIS_MOVE_DRAG, 0) == EACCDN);
    CHECK(!move_preview && pointer_capture == window_front && pointer_control_drag);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, 1, 0, 0, CUIS_SURFACE_DRAWN) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_MOVE_PREVIEW, front, 1, 1, CUIS_MOVE_DRAG, 0) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    /* The preview's blue channel is 44 (300 & 255), over the rear's 218. */
    CHECK(test_scanout[11] == 352 && test_scanout[16] == 122);
    CHECK(window_front->x == 2 && window_front->y == 1);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, CUIS_SURFACE_DETACH, 0, 0, 0) == E_OK);
    spans = span_count;
    input_ticks += 4; cuis_compose_tick();
    CHECK(span_count == spans && test_scanout[11] == 352);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, 1, 0, 0, CUIS_SURFACE_DRAWN) == E_OK);

    pointer_capture = NULL;
    pointer_control_drag = FALSE;
    CHECK(cuis_window_service(CUIS_WINDOW_MOVE_PREVIEW, front, 0, 1, CUIS_MOVE_RELEASE, 0) == E_OK);
    CHECK(cuis_display_lock(session, 0, 0) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[10] == 300 && test_scanout[12] == 302 && window_front->x == 2);
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 0, 1, 4, 3) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(!move_preview && test_scanout[10] == 300 && test_scanout[12] == 302);

    CHECK(cuis_display_lock(session, 1, 0) == E_OK);
    set_move_preview(window_front, 2, 1, CUIS_MOVE_RELEASE);
    CHECK(cuis_display_lock(session, 0, 0) == E_OK);
    input_ticks += MOVE_PREVIEW_GRACE_TICKS; cuis_compose_tick();
    CHECK(!move_preview && test_scanout[10] == 300);

    set_move_preview(window_front, 2, 1, CUIS_MOVE_RELEASE);
    slice_checkpoints = 1;
    input_ticks++; cuis_compose_run();
    CHECK(frame_active() && frame.row == 2);
    scanout_running = TRUE;
    set_move_preview(window_front, 0, 0, CUIS_MOVE_CANCEL);
    CHECK(!move_preview && frame_active() && frame.row == 2);
    scanout_running = FALSE;
    slice_checkpoints = UINT32_MAX;
    input_ticks++; cuis_compose_run();
    input_ticks++; cuis_compose_run();
    CHECK(!frame_active() && test_scanout[10] == 300);

    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 2, 1, 4, 3) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[11] == 218 && test_scanout[12] == 300);
#endif
    spans = span_count;
    input_ticks += 4; cuis_compose_tick();
    CHECK(spans == span_count);
    test_images[1].color = 400;
    test_images[1].revision++;
    /* A timer IRQ during a scheduled slice must leave the frame alone.
     * The same IRQ path services damage between scheduler turns. */
    scanout_running = TRUE;
    input_ticks += 4; cuis_compose_tick();
    CHECK(spans == span_count && test_scanout[11] == 218);
    scanout_running = FALSE;
    cuis_compose_tick();
    CHECK(span_count > spans && test_scanout[11] == 418 && test_scanout[12] == 300);
    /* A retained move repaints both footprints, with no background redraw
     * request or scanout writes outside the affected area. */
    background_front->background_dirty = FALSE;
    test_scanout[0] = 0xabababab;
    CHECK(test_scanout[42] == 348 && test_scanout[44] == 350);
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 4, 1, 4, 3) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[12] == 419 && test_scanout[14] == 300);
    CHECK(test_scanout[42] == 166 && test_scanout[44] == 348);
    CHECK(test_scanout[0] == 0xabababab && !background_front->background_dirty);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, front, 2, 5, 0, 0) == EINVAL);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, front, 2, 1, 0, 0) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[14] == 120 && test_scanout[15] == 300);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, front, 2, 0, 0, 0) == E_OK);

    /* Continuing moves must not rewind the strip cursor or change which
     * geometry the current frame uses for its remaining rows. */
    display_height = 72;
    cuis_set_composition_buffer((UBYTE *)test_composition, sizeof(test_composition));
    test_scanout[71 * 10] = 0;
    test_scanout[103] = 0x123456;
    test_scanout[107] = 0x654321;
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 4, 50, 4, 3) == E_OK);
    test_images[0].revision++;
    slice_checkpoints = 32;
    input_ticks++; cuis_compose_run();
    CHECK(frame_active() && test_images[2].refs == 2);
    /* While the display lock suspends the frame, the software cursor can
     * still move on the completed scanout and restore its previous pixels. */
    CHECK(test_composition[103] == 263 && test_scanout[103] == 0x123456);
    CHECK(cuis_display_lock(session, 1, 0) == E_OK);
    cdis_cursor_pause(FALSE);
    cdis_cursor_set(3,10,&pointer,FALSE);
    CHECK(test_scanout[103] == 0xff0000);
    input_ticks++; cuis_compose_tick();
    CHECK(frame.row == 32);
    cdis_cursor_set(7,10,&pointer,FALSE);
    CHECK(test_scanout[103] == 0x123456 && test_scanout[107] == 0xff0000);
    cdis_cursor_set(0,0,NULL,TRUE);
    CHECK(test_scanout[107] == 0x654321);
    cdis_cursor_pause(TRUE);
    CHECK(cuis_display_lock(session, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 2, 1, 4, 3) == E_OK);
    input_ticks++; cuis_compose_tick();
    CHECK(frame_active());
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 3, 1, 4, 3) == E_OK);
    /* Expire the simulated time slice during scanout publication. Keep the
     * captured images pinned and suppress virtio transfers until it finishes. */
    slice_checkpoints = 13;
    input_ticks++; cuis_compose_run();
    CHECK(cuis_scanout_publishing() && test_images[2].refs == 2 && !test_scanout[71 * 10]);
    CHECK(!display_available(NULL) && cuis_display_lock(session, 1, 0) == EAGAIN);
    CHECK(cuis_mouse_lock(session, 1, 0) == E_OK);
    notifications = poll_notifications;
    slice_checkpoints = UINT32_MAX;
    input_sleeps = 0;
    display_idle_hook = cuis_compose_run;
    CHECK(cuis_display_lock(session, 1, 1) == E_OK && input_sleeps == 1);
    display_idle_hook = NULL;
    CHECK(!frame_active() && test_images[2].refs == 1);
    CHECK(cuis_display_lock(session, 0, 0) == E_OK);
    CHECK(display_available(NULL) && poll_notifications == notifications + 1);
    CHECK(cuis_mouse_lock(session, 0, 0) == E_OK);
    CHECK(test_scanout[14] == 120 && test_scanout[50 * 10 + 4] == 300);
    CHECK(test_scanout[71 * 10] == 100 + 71 * 16);
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 4, 1, 4, 3) == E_OK);
    slice_checkpoints = 32;
    input_ticks++; cuis_compose_tick();
    CHECK(frame_active());
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 2, 1, 4, 3) == E_OK);
    slice_checkpoints = UINT32_MAX;
    input_ticks++; cuis_compose_tick();
    CHECK(!frame_active() && test_scanout[14] == 300 && test_scanout[50 * 10 + 4] == 904);
    input_ticks++; cuis_compose_tick();
    CHECK(!frame_active() && test_scanout[12] == 300);
    /* Destroying a surface owner mid-frame must leave its sampled image
     * alive through the last strip. The next frame drops the old pixels. */
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 4, 50, 4, 3) == E_OK);
    slice_checkpoints = 32;
    input_ticks++; cuis_compose_tick();
    CHECK(cuis_window_service(CUIS_WINDOW_DESTROY, front, 0, 0, 0, 0) == E_OK);
    CHECK(frame_active() && test_images[2].refs == 1);
    slice_checkpoints = UINT32_MAX;
    input_ticks++; cuis_compose_tick();
    CHECK(!frame_active() && !test_images[2].refs && test_scanout[50 * 10 + 4] == 300);
    for (i = 0; i < 3; i++) {
        input_ticks++; cuis_compose_tick();
    }
    CHECK(!frame_active() && test_scanout[50 * 10 + 4] == 904);
    display_height = 5;
    cuis_set_composition_buffer(NULL, 0);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[14] == 120);

    /* Closing the last window over a masked desktop must restore the
     * console through the hole and retain the desktop's opaque pixels. */
    test_images[0].transparent_first_pixel = TRUE;
    test_images[0].revision++;
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, rear, 0, 0, 5, 4) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[0] == 400 && test_scanout[1] == 401);
    CHECK(cuis_window_service(CUIS_WINDOW_DESTROY, rear, 0, 0, 0, 0) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[0] == 0x00555555 && test_scanout[1] == 101);
    test_scanout[0] = test_scanout[1] = 0x00ee3322;
    screen_get_current_mode_desc(&mode);
    compose_menu_strip(&test_images[0], &mode, 1);
    CHECK(test_scanout[0] == 0x00555555 && test_scanout[1] == 101);
    test_images[0].transparent_first_pixel = FALSE;
    cuis_process_exit(run);
    CHECK(!test_images[0].refs && !test_images[1].refs && !test_images[2].refs);

    /* A console-backed standalone scene has two windows sharing scanlines.
     * Repainting one must preserve the other outside the damaged columns. */
    CHECK(cuis_service(CUIS_SESSION_START, 0) >= 0);
    rear = cuis_window_service(CUIS_WINDOW_CREATE, 0, 1, 3, 2, 0);
    front = cuis_window_service(CUIS_WINDOW_CREATE, 4, 1, 3, 2, 0);
    CHECK(rear >= 0 && front >= 0);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, rear, 1, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE, front, 2, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW, rear, 0, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW, front, 0, 0, 0, 0) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[10] == 400 && test_scanout[13] == 0x00555555 && test_scanout[14] == 300);
    test_images[1].color = 500;
    test_images[1].revision++;
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[10] == 500 && test_scanout[13] == 0x00555555 && test_scanout[14] == 300);

    /* The bounding rectangle of disjoint move footprints includes the
     * unbacked window between them, which must receive fresh redraw work. */
    gap = cuis_window_service(CUIS_WINDOW_CREATE, 3, 1, 1, 1, 0);
    CHECK(gap >= 0);
    CHECK(cuis_window_service(CUIS_WINDOW_POLICY, gap, 1, 0, 0, 0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW, gap, 0, 0, 0, 0) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    unbacked = window_front;
    CHECK(unbacked->handle == (UQUAD)gap);
    unbacked->redraw = FALSE;
    unbacked->notices = 0;
    test_scanout[13] = 0x123456;
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, rear, 6, 1, 3, 2) == E_OK);
    CHECK(!unbacked->redraw && !unbacked->notices);
    notifications = poll_notifications;
    input_ticks++; cuis_compose_tick();
    CHECK(unbacked->redraw && unbacked->notices == CUIS_NOTICE_REDRAW);
    CHECK(test_scanout[13] == 0x00555555);
    CHECK(poll_notifications == notifications + 1);

    /* A direct update can finish more than 32 rows in one scheduler turn. */
    display_height = 72;
    test_scanout[71 * 10] = 0;
    damage_windows();
    input_ticks++; cuis_compose_run();
    CHECK(!frame_active() && test_scanout[71 * 10] == 0x00555555);

    /* The final client may exit during copyout without another tick.
     * Abandoning publication must make the display available again. */
    cuis_set_composition_buffer((UBYTE *)test_composition, sizeof(test_composition));
    damage_windows();
    slice_checkpoints = 73;
    input_ticks++; cuis_compose_tick();
    CHECK(cuis_scanout_publishing() && test_images[1].refs == 2 && test_images[2].refs == 2);
    cuis_process_exit(run);
    CHECK(!frame_active() && display_available(NULL) && !test_images[1].refs && !test_images[2].refs);
    cuis_set_composition_buffer(NULL, 0);
    cdis_cursor_pause(FALSE);
    slice_checkpoints = UINT32_MAX;
    display_width = 1024; display_height = 768;
    return 0;
}

static int tracking_preview_checks(void)
{
    CUIS_POINTER_STATE event;
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT result;
    CUIS_WINDOW *tracked;
    CUIS_CLIENT *owner;
    LONG sa, sb, wa, wb;
    ULONG pass;
    UQUAD flags;

    display_width = 10; display_height = 5;
    pointer_initialized = TRUE;
    pointer_width = 10; pointer_height = 5;
    pointer_x = 1; pointer_y = 1; pointer_buttons = 0;
    pointer_suppressed = pointer_legacy_drag = FALSE;
    test_images[0].invert = TRUE;
    test_images[1].color = 0x102030;
    run = &first;
    sa = cuis_service(CUIS_SESSION_START,0);
    owner = find_handle(sa);
    wa = cuis_window_service(CUIS_WINDOW_CREATE,0,0,4,5,0);
    CHECK(wa >= 0);
    tracked = input_window(wa);
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,wa,0,0,0,0) == E_OK);
    CHECK(cuis_tracking_preview(sa,0,0,0) == EACCDN);
    run = &second;
    sb = cuis_service(CUIS_SESSION_START,0);
    wb = cuis_window_service(CUIS_WINDOW_CREATE,0,0,10,5,0);
    CHECK(wb >= 0 && cuis_window_service(CUIS_WINDOW_POLICY,wb,1,0,0,0) == E_OK);
    CHECK(cuis_window_service(CUIS_WINDOW_SURFACE,wb,1,0,0,0) == E_OK);
    run = &first;
    input_modifiers = 2;
    CHECK(cuis_pointer_packet(0,0,1,NULL,NULL) && pointer_capture == tracked);
    CHECK(cuis_tracking_preview(sa,1,0,0) == EINVAL);
    CHECK(cuis_tracking_preview(sa,0,6,0) == E_OK && tracking_preview.owner == owner);
    run = &second;
    CHECK(cuis_window_service(CUIS_WINDOW_SHOW,wb,0,0,0,0) == E_OK);
    CHECK(focus == find_handle(sb) && pointer_capture == tracked);
    CHECK(cuis_tracking_preview(sb,0,0,0) == EACCDN);
    CHECK(cuis_display_lock(sb,1,0) == E_OK);
    CHECK(cuis_display_redraw(sb,0,0,10,5) == E_OK);
    CHECK(cuis_display_lock(sb,0,0) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[6] == (0x00ffffffUL ^ (0x102030UL + 6)));

    run = &first;
    CHECK(cuis_tracking_preview(sa,0,8,0) == E_OK && test_images[0].refs == 1);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[6] == 0x102036 && test_scanout[8] == (0x00ffffffUL ^ 0x102038UL));
    input_modifiers = 6;
    CHECK(cuis_pointer_packet(5,0,1,NULL,NULL) && window_at(6,1)->client != owner);
    input_modifiers = 4;
    CHECK(cuis_state_service(sa,0x1000,0x1004,0x1008,0x100c,0) == E_OK && copied[3] == 4);
    CHECK(cuis_keyboard_physical(KBD_LEFT_META,TRUE) == 1);
    CHECK(cuis_state_service(sa,0x1000,0x1004,0x1008,0x100c,CUIS_INPUT_EXTENDED_MODIFIERS) == E_OK &&
          copied[3] == (4|CUIS_MOD_META));
    CHECK(cuis_keyboard_physical(KBD_LEFT_META,FALSE) == 1);
    CHECK(cuis_endpoint_fd(sa,CUIS_FD_ACQUIRE,0) >= 0);
    request.events = CUIS_READY_RECT1;
    request.flags = CUIS_POLL_EXTENDED_MODIFIERS;
    request.rect[0] = (CUIS_POLL_RECT){6,1,1,1,TRUE};
    CHECK(arm_endpoint(&request) == E_OK && !request.initial_events);
    CHECK(cuis_pointer_packet(1,0,1,NULL,NULL));
    input_modifiers = 2;
    CHECK(cuis_pointer_packet(0,0,0,NULL,NULL));
    CHECK(!tracking_preview.owner && !test_images[0].refs && !owner->capture_lost);
    CHECK(cuis_keyboard_physical(KBD_LEFT_META,TRUE) == 1);
    CHECK(cuis_state_service(sa,0x1000,0x1004,0x1008,0x100c,CUIS_INPUT_EXTENDED_MODIFIERS) == E_OK &&
          copied[3] == 2);
    CHECK(read_endpoint(&result) == CUIS_READY_RECT1 && result.modifiers == 2);
    CHECK(cuis_endpoint_fd(sa,CUIS_FD_RELEASE,0) == E_OK);
    CHECK(cuis_keyboard_physical(KBD_LEFT_META,FALSE) == 1);
    CHECK(cuis_tracking_preview(sa,0,0,0) == EACCDN);
    CHECK(!find_handle(sb)->edge_count);
    pass = 0;
    while (cuis_window_pointer_read(wa,(uintptr_t)&event) == 1) {
        if (event.flags & CUIS_POINTER_CHANGED) {
            if (event.buttons) { CHECK(!pass && event.modifiers == 2); pass = 1; }
            else { CHECK(pass == 3 && event.modifiers == 2); pass = 4; }
        } else if (pass == 1 && event.x == 6) {
            CHECK(event.modifiers == 6); pass = 2;
        } else if (pass == 2 && event.x == 7) {
            CHECK(event.modifiers == 4); pass = 3;
        }
    }
    CHECK(pass == 4 && focus == find_handle(sb));
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[8] == 0x102038);

    for (pass = 0; pass < 2; pass++) {
        run = &second;
        CHECK(cuis_window_service(CUIS_WINDOW_HIDE,wb,0,0,0,0) == E_OK);
        run = &first;
        CHECK(cuis_window_service(CUIS_WINDOW_SHOW,wa,0,0,0,0) == E_OK);
        CHECK(cuis_pointer_packet(-6,0,1,NULL,NULL) && pointer_capture == tracked);
        CHECK(cuis_tracking_preview(sa,0,0,0) == E_OK);
        if (!pass) {
            CHECK(cuis_endpoint_fd(sa,CUIS_FD_ACQUIRE,0) >= 0);
            request = (CUIS_POLL_REQUEST){0};
            request.events = CUIS_READY_BUTTON | CUIS_READY_CAPTURE_LOST;
            request.button_mask = 1; request.button_state = 1;
            request.clicks = request.invert = 1;
            CHECK(arm_endpoint(&request) == E_OK);
            CHECK(cuis_window_service(CUIS_WINDOW_HIDE,wa,0,0,0,0) == E_OK);
            CHECK(owner->capture_lost && !owner->edge_count);
        } else cuis_process_exit(&first);
        CHECK(!pointer_capture && !tracking_preview.owner && !test_images[0].refs && pointer_suppressed);
        CHECK(cuis_tracking_preview(sa,0,0,0) == EACCDN);
        CHECK(cuis_pointer_packet(0,0,0,NULL,NULL) && !pointer_suppressed);
        if (!pass) {
            CHECK(cuis_window_service(CUIS_WINDOW_SHOW,wa,0,0,0,0) == E_OK);
            CHECK(cuis_pointer_packet(0,0,1,NULL,NULL) && cuis_pointer_packet(0,0,0,NULL,NULL));
            CHECK(read_endpoint(&result) == CUIS_READY_CAPTURE_LOST && owner->edge_count == 2);
            request.generation = request.binding = request.initial_events = 0;
            request.button_state = 0;
            CHECK(arm_endpoint(&request) == E_OK);
            CHECK(read_endpoint(&result) == CUIS_READY_BUTTON && result.buttons == 1);

            CHECK(cuis_pointer_packet(0,0,1,NULL,NULL) && cuis_tracking_preview(sa,0,0,0) == E_OK);
            while (cuis_window_pointer_read(wa,(uintptr_t)&event) == 1) ;
            request = (CUIS_POLL_REQUEST){0};
            request.events = CUIS_READY_CONTROL | CUIS_READY_CAPTURE_LOST;
            request.window = wa;
            request.window_events = CUIS_EVENT_POINTER;
            CHECK(arm_endpoint(&request) == E_OK && !request.initial_events);
            flags = cuis_input_lock();
            enter_console(&third);
            cuis_input_unlock(flags);
            CHECK(read_endpoint(&result) == CUIS_READY_CAPTURE_LOST && tracked->visible && !tracking_preview.owner);
            CHECK(cuis_endpoint_fd(sa,CUIS_FD_RELEASE,0) == E_OK);
            cuis_process_exit(&third);
            CHECK(cuis_pointer_packet(0,0,0,NULL,NULL) && !pointer_suppressed);
        }
    }
    cuis_process_exit(&second);
    input_modifiers = 0;
    test_images[0].invert = FALSE;
    display_width = 1024; display_height = 768;
    CHECK(allocations == frees);
    return 0;
}
