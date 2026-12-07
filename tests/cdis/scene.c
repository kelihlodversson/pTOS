/* Native x32 visual regression. The QMP observer checks actual scanout. */
#include "../cuis/native_probe.h"
#include "cdisbind.h"
#include "pexecve.h"
#include "cuis_process_receipt.h"
#include "../include/mmapcall.h"
#include <stdio.h>

/* Leave empty page tables between the scanlines of the front surface. */
#define FRONT_STRIDE (4 * 1024 * 1024)

int paint_surface(int fd, short x, short y, short width, short height, uint32_t color);
int test_aes_redraw(void);
int test_independent_aes(int child);
int scene_pointer_position(short *x, short *y);
int scene_pointer_vectors(int install);
int scene_pointer_callbacks(int pressed);
int scene_scroll_callbacks(void);
int scene_legacy_input(void);

static volatile uint32_t *surface(ULONG window, short x, short y,
                                  short width, short height, ULONG stride, ULONG color)
{
    CDIS_LAYOUT layout = {CDIS_XRGB8888_LE, width, height, stride};
    LONG fd = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    LONG address;
    if (fd < 0 || !paint_surface(fd, x, y, width, height, color)) return NULL;
    address = sys6(GEMDOS_MMAP, 0, layout.stride * height,
                   PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (address <= 0 ||
        probe_call6(CUIS_WINDOW_SURFACE, window, fd, 0, 0, 0, 0) < 0 ||
        probe_gemdos(0x3e, fd, 0, 0, 0) < 0) return NULL;
    return (volatile uint32_t *)(uintptr_t)address;
}

static int launch_console(LONG session, const char *action)
{
    const char *args[] = { "C:\\EMUDESK.PRG", action, 0 };
    PEXECVE_LAUNCH launch = {0};
    LONG fd, pid, status;
    fd = probe_call6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_RESERVE_FD,
                     CUIS_RECEIPT_CONSOLE, 0, 0, 0);
    if (fd < 0) return 0;
    launch.path = (uintptr_t)args[0];
    launch.argv = (uintptr_t)args;
    launch.envp = (uintptr_t)(args + 2);
    launch.process_fd = fd;
    pid = probe_gemdos(GEMDOS_PEXECVE, PEXECVE_START_ATTRS, (uintptr_t)&launch, sizeof(launch), 0);
    probe_call6(CUIS_STREAM_RECEIPT, session, CUIS_RECEIPT_FINISH_LAUNCH, fd, 0, 0, 0);
    if (pid <= 0) return 0;
    status = probe_gemdos(0x13a, pid, 0, 0, 0); /* Pwaitpid */
    return status >= 0 && ((status & 0xffff) != 0) == (*action == 'f');
}

static int wait_for_scanout(const char *marker)
{
    short start_x, start_y, x, y;
    int i;
    if (!scene_pointer_position(&start_x,&start_y)) return 0;
    probe_gemdos(9,(uintptr_t)marker,0,0,0);
    for (i = 0; i < 500; i++) {
        if (!scene_pointer_position(&x,&y)) return 0;
        if (x != start_x || y != start_y) return 1;
        probe_gemdos(GEMDOS_FPOLL_TIME64,0,0,0,20);
    }
    return 0;
}

static int show_masked_surface(ULONG format, short x, short y, uint32_t color, LONG ordinary_window)
{
    CDIS_LAYOUT layout = {format, 16, 16, 64};
    CUIS_WINDOW_FRAME frame = {.flags = CUIS_WINDOW_OVERLAY};
    LONG window = probe_call5(CUIS_WINDOW_CREATE,x,y,16,16,(uintptr_t)&frame);
    LONG fd = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    if (fd < 0 || window < 0 || !paint_surface(fd,x,y,1,1,color)) return 0;
    if (format == CDIS_INVERT_MASK_LE &&
        probe_call6(CUIS_WINDOW_SURFACE,ordinary_window,fd,0,0,0,0) != EINVAL) return 0;
    return probe_call6(CUIS_WINDOW_SURFACE,window,fd,0,0,0,0) == 0 &&
           probe_gemdos(0x3e,fd,0,0,0) == 0 && probe_window_show(window) == 0;
}

static int test_masked_background(LONG session)
{
    const char *console = "\033f\033c\001\033E\033Y0 ";
    CDIS_LAYOUT layout = {CDIS_MASKED_RGB8888_LE, 96, 80, 96 * 4};
    LONG fd = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    LONG window = probe_window_create(0,0,32,32);
    ULONG bytes = layout.stride * layout.height;
    LONG address;

    if (fd < 0 || window < 0) return 0;
    address = sys6(GEMDOS_MMAP,0,bytes,PROT_READ | PROT_WRITE,MAP_SHARED,fd,0);
    if (address <= 0) return 0;
    ((volatile uint32_t *)(uintptr_t)address)[12 * layout.width + 12] = 0xff60e080;
    if (probe_gemdos(GEMDOS_MUNMAP,address,bytes,0,0) < 0) return 0;
    probe_gemdos(9,(uintptr_t)console,0,0,0);
    if (probe_display_lock(session,1,0) < 0 || probe_call5(CUIS_BACKGROUND,session,1,0,0,0) < 0 ||
        probe_call6(CUIS_WINDOW_SURFACE,CUIS_REGION_BACKGROUND,fd,0,0,0,0) < 0 ||
        probe_gemdos(0x3e,fd,0,0,0) < 0 ||
        !surface(window,0,0,32,32,32 * 4,0x00203860) || probe_window_show(window) < 0 ||
        probe_display_lock(session,0,0) < 0 || !wait_for_scanout("CDIS masked background covered\r\n") ||
        probe_call5(CUIS_WINDOW_DESTROY,window,0,0,0,0) < 0 ||
        !wait_for_scanout("CDIS masked background revealed\r\n")) return 0;
    return 1;
}

static int test_pointer_callbacks(void)
{
    short x, y;
    LONG window;
    int i, step;

    if (!scene_pointer_position(&x,&y) || x < 32 || y < 32) return 0;
    window = probe_window_create(x-32,y-32,64,64);
    if (window < 0 || !surface(window,x-32,y-32,64,64,256,0x00203860) ||
        probe_window_show(window) < 0 || !scene_pointer_vectors(1)) return 0;
    for (step = 1; step >= 0; step--) {
        const char *ready = step ? "CDIS pointer callback ready\r\n" : "CDIS pointer callback down\r\n";
        probe_gemdos(9,(uintptr_t)ready,0,0,0);
        for (i = 0; i < 300 && !scene_pointer_callbacks(step); i++)
            probe_gemdos(GEMDOS_FPOLL_TIME64,0,0,0,20);
        if (i == 300) return 0;
    }
    probe_gemdos(9,(uintptr_t)"CDIS wheel callback ready\r\n",0,0,0);
    for (i = 0; i < 300 && !scene_scroll_callbacks(); i++)
        probe_gemdos(GEMDOS_FPOLL_TIME64,0,0,0,20);
    if (i == 300 || !scene_pointer_vectors(0) || !scene_legacy_input() ||
        probe_call5(CUIS_WINDOW_DESTROY,window,0,0,0,0) < 0) return 0;
    probe_gemdos(9,(uintptr_t)"CDIS VDI workstation input: PASS\r\n",0,0,0);
    probe_gemdos(9,(uintptr_t)"CDIS routed pointer callbacks: PASS\r\n",0,0,0);
    return 1;
}

static int report_aes_failure(const char *test, int line)
{
    char message[96];
    if (!line) return 0;
    snprintf(message,sizeof(message),"%s failure at line %d\r\n",test,line);
    probe_gemdos(9,(uintptr_t)message,0,0,0);
    return 1;
}

int main(int argc, char **argv)
{
    const char *args[] = { "C:\\MODTEST.TOS", 0 };
    LONG session, rear, front, beside;
    volatile uint32_t *pixels;
    if (argc == 2) {
        if (argv[1][0] == 'w')
            return report_aes_failure("Child GEM window",test_independent_aes(1));
        const char *fill = argv[1][0] == 'f' ? "\033f\033c\002\033E" : "\033f\033c\001\033E";
        probe_gemdos(9, (uintptr_t)fill, 0, 0, 0);
        /* Hold the lease until QMP observes the actual fullscreen frame. */
        while ((probe_gemdos(7, 0, 0, 0, 0) & 0xff) != 'v') ; /* Crawcin */
        if (argv[1][0] == 'f') __builtin_trap();
        return 0;
    }
    if (probe_gemdos(GEMDOS_PEXECVE, 0, (uintptr_t)args[0], (uintptr_t)args, (uintptr_t)(args + 1))) goto fail;
    if (report_aes_failure("AES redraw",test_aes_redraw())) goto fail;
    probe_gemdos(9,(uintptr_t)"AES CDIS nested window redraws: PASS\r\n",0,0,0);
    session = probe_session_open();
    if (session < 0) goto fail;
    front = probe_window_create(8, 8, 56, 48);
    beside = probe_window_create(0, 0, 8, 48);
    if (front < 0 || beside < 0 || !surface(beside, 0, 0, 8, 48, 8 * 4, 0x00c58137)) goto fail;
    pixels = surface(front, 8, 8, 56, 48, 56 * 4, 0x00905610);
    if (!pixels || probe_window_show(beside) < 0 || probe_window_show(front) < 0) goto fail;
    if (!wait_for_scanout("CDIS standalone window ready\r\n")) goto fail;
    pixels[4 * 56 + 4] = 0x0016307a;
    if (!wait_for_scanout("CDIS standalone write ready\r\n")) goto fail;
    if (probe_call5(CUIS_WINDOW_DESTROY,front,0,0,0,0) < 0 ||
        probe_call5(CUIS_WINDOW_DESTROY,beside,0,0,0,0) < 0) goto fail;
    probe_gemdos(GEMDOS_FPOLL_TIME64, 0, 0, 0, 1800);
    if (!test_pointer_callbacks()) goto fail;
    if (report_aes_failure("Parent GEM window",test_independent_aes(0))) goto fail;
    probe_gemdos(9,(uintptr_t)"CDIS independent GEM windows: PASS\r\n",0,0,0);
    session = probe_session_open();
    if (session < 0 || !test_masked_background(session)) goto fail;
    if (probe_display_lock(session, 1, 0) < 0 ||
        probe_call5(CUIS_BACKGROUND, session, 1, 0, 0, 0) < 0 ||
        !surface(CUIS_REGION_BACKGROUND, 0, 0, 96, 80, (96 + 3) * 4, 0x00123456)) goto fail;
    rear = probe_window_create(8, 8, 56, 48);
    front = probe_window_create(32, 24, 48, 48);
    if (rear < 0 || front < 0 || !surface(rear, 8, 8, 56, 48, (56 + 3) * 4, 0x00b07030)) goto fail;
    pixels = surface(front, 32, 24, 48, 48, FRONT_STRIDE, 0x002080e0);
    if (!pixels || probe_window_show(rear) < 0 || probe_window_show(front) < 0 ||
        !show_masked_surface(CDIS_MASKED_RGB8888_LE,12,12,0x0060e080,rear) ||
        !show_masked_surface(CDIS_INVERT_MASK_LE,13,13,0x0060e080,rear)) goto fail;
    /* A modal overlay must present while its owner holds the display lock.
     * Releasing the lock also reclaims the temporary layer. */
    if (!wait_for_scanout("CDIS mapped scene ready\r\n")) goto fail;
    if (probe_display_lock(session, 0, 0) < 0) goto fail;
    if (!wait_for_scanout("CDIS overlays retired\r\n")) goto fail;
    if (!launch_console(session, "normal")) goto fail;
    if (!wait_for_scanout("CDIS normal console restored\r\n")) goto fail;
    if (!launch_console(session, "fault")) goto fail;
    probe_gemdos(9,(uintptr_t)"CDIS direct write imminent\r\n",0,0,0);
    pixels[5 * (FRONT_STRIDE / 4) + 5] = 0x00e01090;
    /* A pure pixel write must eventually be visible while the app computes. */
    for (;;) __asm__ volatile ("pause" ::: "memory");
fail:
    probe_gemdos(9, (uintptr_t)"CDIS scene setup failed\r\n", 0, 0, 0);
    return 1;
}
