/* Native CUIS transport, pointer input and CDIS scanout fixture. */
#include <mint/mintbind.h>
#include <mint/osbind.h>
#include <stdio.h>
#include <string.h>
#include "cdisbind.h"
#include "cuisbind.h"
#include "gemerror.h"
#include "fpipe.h"
#include "kbd.h"
#include "libvdi_driver.h"
#include "libvdi_surface.h"
#include "pclone.h"
#include "threadcalls.h"
#include "user_callback.h"
#include "console_lease.h"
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

#ifdef TEST_WITH_TYPED_CALLBACKS
#ifdef __m68k__
volatile int timer_calls, timer_error, button_calls, motion_calls, cursor_calls, wheel_calls;
void timer_vector(void);
void button_vector(void);
void motion_vector(void);
void cursor_vector(void);
void wheel_vector(void);
void check_timer_syscall(void)
{
    if (Fopen("C:\\EMUCON.TOS",0) != EACCDN) timer_error = 1;
}
#else
static volatile int timer_calls, timer_error, button_calls, motion_calls, cursor_calls, wheel_calls;

static void timer_vector(int milliseconds)
{
    if (milliseconds <= 0 || Fopen("C:\\EMUCON.TOS",0) != EACCDN)
        timer_error = 1;
    timer_calls++;
}

static void button_vector(short buttons) { if (buttons & 1) button_calls++; }
static ULONG motion_vector(short x, short y)
{
    motion_calls++;
    return ((ULONG)(UWORD)x << 16) | (UWORD)y;
}
static void cursor_vector(short x, short y) { if (x >= 0 && y >= 0) cursor_calls++; }
static void wheel_vector(short wheel, short delta) { if (!wheel && delta) wheel_calls++; }
#endif

static uintptr_t exchange_vector(short handle, short opcode, uintptr_t target)
{
    short c[15] = {0}, out[1];
    VDIPB pb = {c,NULL,NULL,out,NULL};
    uintptr_t previous;

    c[0] = opcode;
    c[6] = handle;
    memcpy(c + 7,&target,sizeof(target));
    if (vdi_call(&pb)) return 0;
    memcpy(&previous,c + 9,sizeof(previous));
    return previous;
}

static int register_vectors(short handle)
{
    uintptr_t old_timer;
    volatile unsigned long spins;

    old_timer = exchange_vector(handle,118,(uintptr_t)timer_vector);
    REQUIRE(old_timer);
#ifdef __m68k__
    __asm__ volatile ("move.w #20,-(%%sp)\n\tjsr (%0)\n\taddq.l #2,%%sp"
                      : : "a"(old_timer) : "d0","d1","d2","a0","a1","cc","memory");
#else
    ((void (*)(int))old_timer)(20);
#endif
    REQUIRE(exchange_vector(handle,125,(uintptr_t)button_vector));
    REQUIRE(exchange_vector(handle,126,(uintptr_t)motion_vector));
    REQUIRE(exchange_vector(handle,127,(uintptr_t)cursor_vector));
    REQUIRE(exchange_vector(handle,134,(uintptr_t)wheel_vector));
    /* No GEMDOS call inside the loop. A device IRQ must enter the timer
     * handler and then resume the interrupted user instructions. */
    for (spins = 0; spins < 10000000UL && timer_calls < 2; spins++) { }
    REQUIRE(timer_calls >= 2 && !timer_error);
    return 0;
}

static void stall_timer_vector(void)
{
    for (;;) __asm__ volatile ("" ::: "memory");
}

static int callback_watchdog_child(void)
{
    USER_CALLBACK_TIMER_RESULT reply;
    volatile unsigned long spins;

    REQUIRE(user_callback_call(USER_CALLBACK_TIMER_EXCHANGE,(uintptr_t)stall_timer_vector,
                               (uintptr_t)&reply,0) == E_OK && reply.old_handler);
    for (spins = 0; spins < 10000000UL; spins++) { }
    return 17;
}

static int check_callback_watchdog(void)
{
    char *args[] = {"C:\\EMUCON.TOS", "callback-watchdog", NULL};

    REQUIRE(Pexecve(0,args[0],args,args + 2) == 0xffffL);
    puts("CDIS native callback watchdog and child cleanup: PASS");
    fflush(stdout);
    return 0;
}
#endif

static int check_keyboard_pointer(VDIPB *pb, short x, short y)
{
    KBD_STATE state;
    long fd = Fopen(KBD_PATH,GEMDOS_O_NDELAY);
    unsigned seen = 0;
    int step;

    REQUIRE(fd >= 0);
    puts("CDIS native keyboard pointer check ready");
    fflush(stdout);
    for (step = 0; step < 300; step++) {
        long bytes;

        REQUIRE(Fpoll(NULL,0,20) == 0);
        REQUIRE(vdi_call(pb) == 0 && pb->ptsout[0] == x && pb->ptsout[1] == y && !pb->intout[0]);
        while ((bytes = Fread(fd,sizeof(state),&state)) == sizeof(state)) {
            REQUIRE(!state.bytes[0]);
            if (kbd_down(&state,0x38)) {
                if (kbd_down(&state,0x4d)) seen |= 1;
                if (kbd_down(&state,0x52)) seen |= 2;
                if (kbd_down(&state,0x47)) seen |= 4;
                if (kbd_down(&state,0x68)) {
                    if (kbd_down(&state,0x48)) seen |= 8;
                    else if (seen & 8) seen |= 16;
                }
            } else if (seen == 31 && !kbd_has_keys(&state)) {
                REQUIRE(Fclose(fd) == 0);
                puts("CDIS native keyboard preserved pointer: PASS");
                fflush(stdout);
                return 0;
            }
        }
        REQUIRE(bytes == EAGAIN);
    }
    REQUIRE(Fclose(fd) == 0);
    REQUIRE(step < 300);
    return 0;
}

int main(int argc, char **argv)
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
    char *module_test[] = {"C:\\MODTEST.TOS", NULL};
    int fault;

    if (argc == 2 && !strncmp(argv[1],"console-",8))
        return scene_console_child(!strcmp(argv[1],"console-fault"));
#ifdef TEST_WITH_TYPED_CALLBACKS
    if (argc == 2 && !strcmp(argv[1],"callback-watchdog"))
        return callback_watchdog_child();
    REQUIRE(check_callback_watchdog() == 0);
#endif
    REQUIRE(Pexecve(0,module_test[0],module_test,module_test + 1) == 0);
    REQUIRE(cdis_call(CDIS_DISPLAY_INFO,&display,sizeof(display),0) == 0);
    x = display.width / 2 - 24;
    y = display.height / 2 - 24;
    REQUIRE(x >= 0 && y >= 0);
    REQUIRE(cuis_native_call(CUIS_SESSION_START,1ULL << 32,0,0,0,0,0) == EINVAL);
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
#ifdef TEST_WITH_TYPED_CALLBACKS
    REQUIRE(register_vectors(handle) == 0);
#endif
    c[0] = 124; c[1] = 0;
    REQUIRE(vdi_call(&pb) == 0 && c[2] == 1 && c[4] == 1);
    REQUIRE(coords[0] == x + 24 && coords[1] == y + 24 && out[0] == 0);
    printf("CDIS native scene ready %d %d\n", x, y);
    fflush(stdout);
    for (step = 0; step < 300; step++) {
        REQUIRE(Fpoll(NULL,0,20) == 0);
        REQUIRE(vdi_call(&pb) == 0);
        if (coords[0] <= x + 24) continue;
#ifdef TEST_WITH_TYPED_CALLBACKS
        /* CUIS updates the pointer before dispatching its user callbacks. */
        if (!motion_calls || !cursor_calls) continue;
#endif
        break;
    }
#ifdef TEST_WITH_TYPED_CALLBACKS
    REQUIRE(motion_calls && cursor_calls);
#endif
    REQUIRE(step < 300);
    puts("CDIS native motion ready");
    fflush(stdout);
    for (step = 0; step < 300; step++) {
        REQUIRE(Fpoll(NULL,0,20) == 0);
        REQUIRE(vdi_call(&pb) == 0);
        if (out[0] & 1) break;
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
    REQUIRE(check_keyboard_pointer(&pb,coords[0],coords[1]) == 0);
    c[0] = 33; c[3] = 2;
    in[0] = 4; in[1] = 2;  /* Sample the logical string device. */
    REQUIRE(vdi_call(&pb) == 0);
    c[0] = 31; c[3] = 1; in[0] = 1;
    REQUIRE(vdi_call(&pb) == 0 && !c[4]); /* Instantiate the keyboard reader before injection. */
    puts("CDIS native VDI string input ready");
    fflush(stdout);
    for (step = 0; step < 300; step++) {
        REQUIRE(Fpoll(NULL,0,20) == 0);
        REQUIRE(vdi_call(&pb) == 0);
        if (c[4] != 0) break;
    }
    REQUIRE(step < 300 && c[4] == 1 && out[0] == 'a');
#ifdef TEST_WITH_TYPED_CALLBACKS
    if (!button_calls || !motion_calls || !cursor_calls || !wheel_calls || timer_error)
        printf("CDIS native vector counts button=%d motion=%d cursor=%d wheel=%d timer=%d error=%d\n",
               button_calls,motion_calls,cursor_calls,wheel_calls,timer_calls,timer_error);
    REQUIRE(button_calls && motion_calls && cursor_calls && wheel_calls && !timer_error);
    REQUIRE(exchange_vector(handle,118,0));
    REQUIRE(exchange_vector(handle,125,0));
    REQUIRE(exchange_vector(handle,126,0));
    REQUIRE(exchange_vector(handle,127,0));
    REQUIRE(exchange_vector(handle,134,0));
    puts("CDIS native typed timer and pointer vectors: PASS");
#endif
    c[0] = 124; c[3] = 0;
    for (fault = 0; fault <= 1; fault++) {
        const char *role = fault ? "console-fault" : "console-normal";
        short before;

        REQUIRE(scene_launch_console(session,"C:\\EMUCON.TOS",role,fault));
        REQUIRE(vdi_call(&pb) == 0);
        before = coords[0];
        printf("CDIS native %s restored\n",role);
        fflush(stdout);
        for (step = 0; step < 300 && coords[0] == before; step++) {
            REQUIRE(Fpoll(NULL,0,20) == 0);
            REQUIRE(vdi_call(&pb) == 0);
        }
        REQUIRE(coords[0] != before);
    }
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
