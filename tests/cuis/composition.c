/* Included by the host CUIS fixture. Model RAMFS and scanout while running
 * the production window ownership, stacking, sampling and compositor. */
struct cdis_image {
    ULONG revision, refs, color;
};
static CDIS_IMAGE test_images[3];
static ULONG test_scanout[10 * 72];
static unsigned long span_count;

void kaspace_sample_shared(ULONG budget) { (void)budget; }

const UBYTE *physbase(void) { return (const UBYTE *)test_scanout; }
void cuis_scanout_pointer(BOOL hide) { (void)hide; }
LONG cdis_image_acquire(ULONG fd, CDIS_IMAGE **result)
{
    if (fd >= 3) return EIHNDL;
    *result = &test_images[fd];
    (*result)->refs++;
    return E_OK;
}
void cdis_image_release(CDIS_IMAGE *image)
{
    if (image) image->refs--;
}
ULONG cdis_image_revision(CDIS_IMAGE *image) { return image->revision; }
ULONG cdis_image_coverage(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG n, BOOL *opaque)
{
    (void)image; (void)x; (void)y;
    *opaque = TRUE;
    return n;
}
void cdis_image_span(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG n, UBYTE *dst, UBYTE format)
{
    ULONG i;
    (void)format;
    for (i = 0; i < n; i++) {
        ULONG color = image->color + x + i + y * 16;
        memcpy(dst + i * 4, &color, 4);
    }
    span_count++;
}

static int composition_checks(void)
{
    LONG session, rear, front;
    unsigned long spans;
    ULONG i;
    display_width = 8; display_height = 5;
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
    spans = span_count;
    input_ticks += 4; cuis_compose_tick();
    CHECK(spans == span_count);
    test_images[1].color = 400;
    test_images[1].revision++;
    input_ticks += 4; cuis_compose_tick();
    CHECK(span_count > spans && test_scanout[11] == 418 && test_scanout[12] == 300);
    CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 4, 1, 4, 3) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[12] == 419 && test_scanout[14] == 300);

    /* Changes on consecutive ticks must still allow the scan to reach the
     * bottom strip, then repaint the earlier rows of the final scene. */
    display_height = 72;
    test_scanout[71 * 10] = 0;
    for (i = 0; i < 3; i++) {
        CHECK(cuis_window_service(CUIS_WINDOW_CONFIGURE, front, 2 + i, 1, 4, 3) == E_OK);
        input_ticks++; cuis_compose_tick();
    }
    CHECK(test_scanout[71 * 10] == 100 + 71 * 16);
    for (i = 0; i < 3; i++) {
        input_ticks++; cuis_compose_tick();
    }
    CHECK(test_scanout[12] == 419 && test_scanout[14] == 300);
    display_height = 5;
    CHECK(cuis_window_service(CUIS_WINDOW_DESTROY, front, 0, 0, 0, 0) == E_OK);
    input_ticks += 4; cuis_compose_tick();
    CHECK(test_scanout[14] == 120);
    cuis_process_exit(run);
    CHECK(!test_images[0].refs && !test_images[1].refs && !test_images[2].refs);
    display_width = 1024; display_height = 768;
    return 0;
}
