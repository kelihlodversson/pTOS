/* Native CUIS transport, pointer input and CDIS scanout fixture. */
#include <mint/mintbind.h>
#include <mint/osbind.h>
#include <stdio.h>
#include "cdisbind.h"
#include "cuisbind.h"
#include "libvdi_driver.h"
#include "libvdi_surface.h"
#include "../include/mmapcall.h"

#define REQUIRE(expr) do { if (!(expr)) { puts("CDIS native FAIL: " #expr); return 1; } } while (0)

int main(void)
{
    CDIS_DISPLAY display;
    CDIS_LAYOUT layout = {CDIS_XRGB8888_LE, 48, 48, 48 * 4};
    VDI_SURFACE *target;
    short c[15] = {1, 0, 0, 11}, in[11] = {1,1,1,1,1,1,1,1,1,1,2};
    short points[4], out[45], coords[12];
    VDIPB pb = {c,in,points,out,coords};
    LONG session, window, fd, address;
    volatile unsigned char *pixels;
    short x, y, handle;
    int step;

    REQUIRE(cdis_call(CDIS_DISPLAY_INFO,&display,sizeof(display),0) == 0);
    x = display.width / 2 - 24;
    y = display.height / 2 - 24;
    REQUIRE(x >= 0 && y >= 0);
    session = cuis_native_call(CUIS_SESSION_START,0,0,0,0,0,0);
    REQUIRE(session >= 0);
    fd = cdis_call(CDIS_SURFACE_CREATE,&layout,sizeof(layout),0);
    REQUIRE(fd >= 0);
    address = sys6(GEMDOS_MMAP,0,layout.stride * layout.height,PROT_READ | PROT_WRITE,MAP_SHARED,fd,0);
    REQUIRE(address > 0);
    pixels = (void *)(uintptr_t)address;
    window = cuis_native_call(CUIS_WINDOW_CREATE,x,y,layout.width,layout.height,0,0);
    REQUIRE(window >= 0);
    REQUIRE(cuis_native_call(CUIS_WINDOW_SURFACE,window,fd,0,0,0,0) == 0);
    REQUIRE(vdi_surface_map(fd,x,y,&target) == 0);
    vdi_open_surface(&pb,target,0);
    vdi_surface_unmap(target);
    REQUIRE(c[6] > 0);
    handle = c[6];

    c[0] = 14; c[3] = 4;
    in[0] = 1; in[1] = 1000; in[2] = in[3] = 0;
    REQUIRE(vdi_call(&pb) == 0);
    c[0] = 114; c[1] = 2; c[3] = 0;
    points[0] = x; points[1] = y;
    points[2] = x + layout.width - 1; points[3] = y + layout.height - 1;
    REQUIRE(vdi_call(&pb) == 0);
    REQUIRE(cuis_native_call(CUIS_WINDOW_SHOW,window,0,0,0,0,0) == 0);
    c[0] = 124; c[1] = 0;
    REQUIRE(vdi_call(&pb) == 0 && c[2] == 1 && c[4] == 1);
    REQUIRE(coords[0] == x + 24 && coords[1] == y + 24 && out[0] == 0);
    printf("CDIS native scene ready %d %d\n", x, y);
    fflush(stdout);
    for (step = 0; step < 300; step++) {
        REQUIRE(Fpoll(NULL,0,20) == 0);
        REQUIRE(vdi_call(&pb) == 0);
        if (coords[0] > x + 24 && (out[0] & 1)) break;
    }
    REQUIRE(step < 300);

    /* A mapped write alone must schedule a fresh scanout. */
    pixels[0] = 0xe0; pixels[1] = 0x80; pixels[2] = 0x20;
    puts("CDIS native pointer and direct write ready");
    fflush(stdout);
    for (step = 0; step < 300; step++) {
        REQUIRE(Fpoll(NULL,0,20) == 0);
        REQUIRE(vdi_call(&pb) == 0);
        if (!(out[0] & 1)) break;
    }
    REQUIRE(step < 300);
    c[0] = 33; c[3] = 2;
    in[0] = 4; in[1] = 2;  /* Sample the logical string device. */
    REQUIRE(vdi_call(&pb) == 0);
    c[0] = 31; c[3] = 1; in[0] = 1;
    for (step = 0; step < 300; step++) {
        REQUIRE(Fpoll(NULL,0,20) == 0);
        REQUIRE(vdi_call(&pb) == 0);
        if (c[4] != 0) break;
    }
    REQUIRE(step < 300 && c[4] == 1 && out[0] == 'a');
    REQUIRE(cuis_native_call(CUIS_WINDOW_DESTROY,window,0,0,0,0,0) == 0);
    c[0] = 2; c[6] = handle;
    REQUIRE(vdi_call(&pb) == 0);
    REQUIRE(Fclose(fd) == 0);
    REQUIRE(sys6(GEMDOS_MUNMAP,address,layout.stride * layout.height,0,0,0,0) == 0);
    REQUIRE(cuis_native_call(CUIS_SESSION_END,session,0,0,0,0,0) == 0);
    puts("CDIS native scene, routed input and mapping lifetime: PASS");
    fflush(stdout);
    /* Keep the shell alive while VBL restores the console scanout. */
    REQUIRE(Fpoll(NULL,0,3000) == 0);
    return 0;
}
