/* Native x32 visual regression. The QMP observer checks actual scanout. */
#include "../cuis/native_probe.h"
#include "cdisbind.h"
#include "pexecve.h"
#include "../include/mmapcall.h"

static volatile uint32_t *surface(ULONG window, ULONG width, ULONG height, ULONG color)
{
    CDIS_LAYOUT layout = {CDIS_XRGB8888_LE, width, height, (width + 3) * 4};
    LONG fd = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    volatile uint32_t *pixels;
    LONG address;
    ULONG x, y;
    if (fd < 0) return NULL;
    address = sys6(GEMDOS_MMAP, 0, layout.stride * height,
                   PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (address <= 0) return NULL;
    pixels = (volatile uint32_t *)(uintptr_t)address;
    for (y = 0; y < height; y++)
        for (x = 0; x < width; x++) pixels[y * (width + 3) + x] = color;
    if (probe_call6(CUIS_WINDOW_SURFACE, window, fd, 0, 0, 0, 0) < 0 ||
        probe_gemdos(0x3e, fd, 0, 0, 0) < 0) return NULL;
    return pixels;
}

int main(void)
{
    const char *args[] = { "C:\\MODTEST.TOS", 0 };
    LONG session, rear, front;
    volatile uint32_t *pixels;
    if (probe_gemdos(GEMDOS_PEXECVE, 0, (uintptr_t)args[0], (uintptr_t)args, (uintptr_t)(args + 1))) goto fail;
    session = probe_session_open();
    if (session < 0 || probe_display_lock(session, 1, 0) < 0 ||
        probe_call5(CUIS_BACKGROUND, session, 1, 0, 0, 0) < 0 ||
        !surface(CUIS_REGION_BACKGROUND, 96, 80, 0x00123456)) goto fail;
    rear = probe_window_create(8, 8, 56, 48);
    front = probe_window_create(32, 24, 48, 48);
    if (rear < 0 || front < 0 || !surface(rear, 56, 48, 0x00b07030)) goto fail;
    pixels = surface(front, 48, 48, 0x002080e0);
    if (!pixels || probe_window_show(rear) < 0 || probe_window_show(front) < 0 ||
        probe_display_lock(session, 0, 0) < 0) goto fail;
    probe_gemdos(9, (uintptr_t)"CDIS mapped scene ready\r\n", 0, 0, 0);
    probe_gemdos(GEMDOS_FPOLL_TIME64, 0, 0, 0, 3000);
    pixels[5 * 51 + 5] = 0x00e01090;
    /* A pure pixel write must eventually be visible while the app computes. */
    for (;;) __asm__ volatile ("pause" ::: "memory");
fail:
    probe_gemdos(9, (uintptr_t)"CDIS scene setup failed\r\n", 0, 0, 0);
    return 1;
}
