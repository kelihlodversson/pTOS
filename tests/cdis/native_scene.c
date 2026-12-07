/* Native CUIS transport, pointer input and CDIS scanout fixture. */
#include <mint/mintbind.h>
#include <mint/osbind.h>
#include <stdio.h>
#include "cdisbind.h"
#include "cuisbind.h"
#include "gemerror.h"
#include "libvdi_driver.h"
#include "libvdi_surface.h"
#include "pclone.h"
#include "threadcalls.h"
#include "../include/mmapcall.h"
#include "../pclone/trap.h"
#ifdef __m68k__
#include <mint/linea.h>
#include "vdi_linea.h"
#endif

#define REQUIRE(expr) do { if (!(expr)) { puts("CDIS native FAIL: " #expr); return 1; } } while (0)

struct scope_peer {
    VDI_RENDER_CONTEXT *context;
    VDI_SURFACE *target;
    LONG owner_scope;
    volatile int passed;
};

#if defined(__m68k__) && defined(__FASTCALL__)
__attribute__((__cdecl__))
#endif
static void check_peer_scope(void *argument)
{
    struct scope_peer *peer = argument;
    LONG scope;

    if (vdi_context_end(peer->context,peer->owner_scope) != EINVAL) return;
    scope = vdi_context_begin(peer->context,peer->target,0,0,NULL);
    if (scope > 0 && vdi_context_end(peer->context,scope) == E_OK) peer->passed = 1;
}

static int check_context(VDI_RENDER_CONTEXT *context, VDI_SURFACE *target, LONG scope)
{
    struct ptos_clone_args clone = {0};
    struct scope_peer peer = {context,target,scope,0};
    long tid;
    int32_t status = -1;

    clone.flags = CLONE_VM | CLONE_SAME_PROCESS;
    clone.entry = check_peer_scope;
    clone.argument = &peer;
    clone.stack_size = 16384;
    clone.stack_base = (void *)Malloc(clone.stack_size);
    REQUIRE((intptr_t)clone.stack_base > 0);
    tid = pclone_trap(&clone,sizeof(clone));
    REQUIRE(tid > 0);
    REQUIRE(trap_1_wll(GEMDOS_PTHJOIN,tid,(long)&status) == E_OK && status == 0);
    REQUIRE(Mfree(clone.stack_base) == E_OK && peer.passed);
    return 0;
}

static int cursor(short handle, short opcode, short value)
{
    short data[37] = {0};
    unsigned int i;

    if (opcode == 111) {
        /* An opaque black square with its hot spot at the top left. */
        data[2] = 1;
        data[4] = 1;
        for (i = 5; i < 37; i++) data[i] = -1;
    } else data[0] = value;

#ifdef __m68k__
    {
        static void *linea;
        struct vdi_linea_regs regs = {0};
        __LINEA *table;

        (void)handle;
        vdi_linea(&linea,-1,0xa000,&regs,NULL);
        REQUIRE(linea && regs.a0 && regs.d0 == regs.a0);
        table = (void *)(uintptr_t)regs.a0;
        for (i = 0; i < 37; i++) table->_INTIN[i] = data[i];
        regs.d0 = 0x13572468;
        vdi_linea(&linea,-1,opcode == 111 ? 0xa00b : opcode == 122 ? 0xa009 : 0xa00a,&regs,NULL);
        REQUIRE(regs.d0 == 0x13572468);
    }
#else
    {
        short control[15] = {0};
        VDIPB pb = {control,data,NULL,NULL,NULL};
        control[0] = opcode;
        control[3] = opcode == 111 ? 37 : opcode == 122;
        control[6] = handle;
        REQUIRE(vdi_call(&pb) == 0);
    }
#endif
    return 0;
}

int main(void)
{
    CDIS_DISPLAY display;
    CDIS_LAYOUT layout = {CDIS_XRGB8888_LE, 48, 48, 48 * 4};
    VDI_SURFACE *target;
    VDI_RENDER_CONTEXT *context;
    short c[15] = {1, 0, 0, 11}, in[11] = {1,1,1,1,1,1,1,1,1,1,2};
    short points[4], out[45], coords[12];
    VDIPB pb = {c,in,points,out,coords};
    LONG session, window, fd, address, scope;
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
    context = vdi_context_create();
    REQUIRE(context);
    vdi_open_context(&pb,context);
    scope = vdi_context_begin(context,target,x,y,NULL);
    REQUIRE(scope > 0);
    REQUIRE(check_context(context,target,scope) == 0);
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
    REQUIRE(cursor(handle,111,0) == 0 && cursor(handle,123,0) == 0 &&
            cursor(handle,123,0) == 0 && cursor(handle,122,1) == 0);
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

    REQUIRE(cursor(handle,122,0) == 0);
    printf("CDIS native pointer and direct write ready %d %d\n", coords[0], coords[1]);
    fflush(stdout);
    /* A mapped write alone must schedule a fresh scanout. */
    pixels[0] = 0xe0; pixels[1] = 0x80; pixels[2] = 0x20;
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
    REQUIRE(vdi_context_end(context,scope) == 0);
    c[0] = 2; c[6] = handle;
    REQUIRE(vdi_call(&pb) == 0);
    vdi_context_release(context);
    REQUIRE(Fclose(fd) == 0);
    REQUIRE(sys6(GEMDOS_MUNMAP,address,layout.stride * layout.height,0,0,0,0) == 0);
    REQUIRE(cuis_native_call(CUIS_SESSION_END,session,0,0,0,0,0) == 0);
    puts("CDIS native scene, routed input and mapping lifetime: PASS");
    fflush(stdout);
    /* Keep the shell alive while VBL restores the console scanout. */
    REQUIRE(Fpoll(NULL,0,3000) == 0);
    return 0;
}
