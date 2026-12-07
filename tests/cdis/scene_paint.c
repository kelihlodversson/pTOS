/* Native VDI drawing for the scanout regression. SPDX-License-Identifier: GPL-2.0-or-later */
#include "libvdi_surface.h"
#include "libvdi_driver.h"
#include "gemerror.h"
#include "fpoll_abi.h"
#include "cuisbind.h"
#include "threadcalls.h"
#include "../include/mmapcall.h"

static VDI_RENDER_CONTEXT *context;
static short workstation;
static volatile int timer_calls;
static void (*previous_timer)(int);
static struct {
    long tid;
    short handle, x, y, colour;
    volatile int result;
} timer_redraw;
static volatile short pointer_x, pointer_y, motion_x, motion_y;
static volatile short pointer_buttons;
static volatile int pointer_moved, pointer_drawn, button_calls;
static volatile int scroll_up, scroll_down;
static void *pointer_previous[4];

short scene_workstation_pixel(short handle, short x, short y);

static void scene_timer(int interval)
{
    if (interval > 0) timer_calls++;
    if (timer_redraw.tid && !timer_redraw.result &&
        sys6(GEMDOS_PINFO,PINFO_CURRENT_TID,0,0,0,0,0) == timer_redraw.tid) {
        short colour = scene_workstation_pixel(timer_redraw.handle,timer_redraw.x,timer_redraw.y);
        long other = sys6(GEMDOS_PINFO,0,0,0,0,0,0);
        timer_redraw.result = colour == timer_redraw.colour && other == EACCDN ? 1 : -1;
    }
    if (previous_timer) previous_timer(interval);
}

static void track_button(short buttons)
{
    pointer_buttons = buttons;
    button_calls++;
}

static ULONG track_motion(short x, short y)
{
    motion_x = x;
    motion_y = y;
    pointer_moved++;
    return MAKE_ULONG(x+1,y+1);
}

static void track_cursor(short x, short y)
{
    pointer_x = x;
    pointer_y = y;
    pointer_drawn++;
}

static void track_wheel(short wheel, short amount)
{
    if (wheel != 0) return;
    if (amount < 0) scroll_up -= amount;
    if (amount > 0) scroll_down += amount;
}

int scene_scroll_callbacks(void) { return scroll_up == 1 && scroll_down == 1; }

int scene_pointer_position(short *x, short *y)
{
    short control[15] = {124, 0, 0, 0, 0, 0, workstation}, buttons, point[2];
    VDIPB pb = {control, 0, 0, &buttons, point};
    if (vdi_call(&pb) != E_OK || control[2] != 1) return 0;
    *x = point[0]; *y = point[1];
    return 1;
}

int scene_legacy_input(void)
{
    short c[15] = {30,0,0,0,0,0,workstation};
    short in[2] = {0,0}, start[2] = {19,23}, out[4], points[2];
    VDIPB pb = {c,in,start,out,points};
    if (vdi_call(&pb) || c[4] != 1 || out[0] != 1) return 0;
    c[0] = 28; c[1] = 1;
    if (vdi_call(&pb) || c[2] != 1 || c[4] != 1 || out[0] != 0x20 ||
        points[0] != start[0] || points[1] != start[1]) return 0;
    c[0] = 33; c[1] = 0; c[3] = 2; in[0] = 4; in[1] = 2;
    if (vdi_call(&pb)) return 0;
    c[0] = 31; c[3] = 2; in[0] = 4; in[1] = 0;
    if (vdi_call(&pb) || c[4]) return 0;
    c[0] = 33; in[0] = 4; in[1] = 1;
    if (vdi_call(&pb)) return 0;
    {
        static const char ready[] = "CDIS VDI string input ready\r\n";
        sys6(9,(uintptr_t)ready,0,0,0,0,0);
    }
    c[0] = 31; in[0] = -4; in[1] = 0;
    return !vdi_call(&pb) && c[4] == 1 && out[0] == 0x1e61;
}

int scene_pointer_vectors(int install)
{
    static void *const callbacks[] = {track_button, track_motion, track_cursor, track_wheel};
    int i;
    for (i = 0; i < 4; i++) {
        short control[15] = {i < 3 ? 125+i : 134, 0, 0, 0, 0, 0, workstation};
        VDIPB pb = {control, 0, 0, 0, 0};
        void *handler = install ? callbacks[i] : pointer_previous[i];
        void *old;
        __builtin_memcpy(control+7,&handler,sizeof(handler));
        if (vdi_call(&pb) != E_OK) return 0;
        __builtin_memcpy(&old,control+7+sizeof(handler)/sizeof(*control),sizeof(old));
        if (install) {
            if (!old || old == callbacks[i]) return 0;
            pointer_previous[i] = old;
        } else if (old != callbacks[i]) return 0;
    }
    return 1;
}

int scene_pointer_callbacks(int pressed)
{
    return pointer_moved && pointer_drawn && pointer_x == motion_x+1 && pointer_y == motion_y+1 &&
           button_calls >= (pressed ? 1 : 2) && !!(pointer_buttons & 1) == pressed;
}

int scene_input_state(short handle)
{
    short control[15] = {124, 0, 0, 0, 0, 0, handle}, state, point[2];
    VDIPB pb = {control, 0, 0, &state, point};
    MFORM form = {0};
    LONG x, y, session;
    short show = 0;
    ULONG buttons, modifiers;

    session = cuis_x32_call(CUIS_SESSION_START,0,0,0,0,0,0);
    if (session < 0 ||
        cuis_x32_call(CUIS_INPUT_STATE,session,(uintptr_t)&x,(uintptr_t)&y,
                      (uintptr_t)&buttons,(uintptr_t)&modifiers,0) != E_OK) return 0;
    if (vdi_call(&pb) != E_OK || control[2] != 1 || control[4] != 1 ||
        point[0] != x || point[1] != y || state != (short)buttons) return 0;
    control[0] = 128;
    if (vdi_call(&pb) != E_OK || control[4] != 1 || state != (short)modifiers) return 0;
    form.mf_nplanes = 1;
    form.mf_fg = 1;
    form.mf_mask[0] = 0x8000;
    control[0] = 111; control[3] = sizeof(form)/sizeof(short);
    pb.intin = (const short *)&form;
    if (vdi_call(&pb) != E_OK) return 0;
    control[0] = 123; control[3] = 0;
    if (vdi_call(&pb) != E_OK) return 0;
    control[0] = 122; control[3] = 1;
    pb.intin = &show;
    return vdi_call(&pb) == E_OK;
}

int scene_timer_exchange(short handle)
{
    short control[15] = {118, 0, 0, 0, 0, 0, handle}, cadence;
    VDIPB pb = {control, 0, 0, &cadence, 0};
    void (*next)(int) = scene_timer, (*replaced)(int);
    int before, i, called;

    before = timer_calls;
    __builtin_memcpy(control + 7, &next, sizeof(next));
    if (vdi_call(&pb) != E_OK || cadence <= 0 || control[4] != 1) return 0;
    __builtin_memcpy(&previous_timer, control + 7 + sizeof(next) / sizeof(*control), sizeof(next));
    if (!previous_timer || previous_timer == scene_timer) return 0;
    for (i = 0; i < 5; i++) {
        sys6(GEMDOS_FPOLL_TIME64,0,0,0,100,0,0);
        if (timer_redraw.tid ? timer_redraw.result != 0 : timer_calls > before) break;
    }
    called = timer_calls > before;
    __builtin_memcpy(control + 7, &previous_timer, sizeof(next));
    if (vdi_call(&pb) != E_OK) return 0;
    __builtin_memcpy(&replaced, control + 7 + sizeof(next) / sizeof(*control), sizeof(next));
    before = timer_calls;
    sys6(GEMDOS_FPOLL_TIME64,0,0,0,100,0,0);
    return called && replaced == scene_timer && timer_calls == before;
}

int scene_timer_scope(short handle, short x, short y, short colour)
{
    int exchanged;

    timer_redraw.tid = sys6(GEMDOS_PINFO,PINFO_CURRENT_TID,0,0,0,0,0);
    if (timer_redraw.tid <= 0) return 0;
    timer_redraw.handle = handle;
    timer_redraw.x = x;
    timer_redraw.y = y;
    timer_redraw.colour = colour;
    timer_redraw.result = 0;
    exchanged = scene_timer_exchange(handle);
    timer_redraw.tid = 0;
    return exchanged && timer_redraw.result == 1;
}

static short pixel(VDIPB *pb, short x, short y)
{
    short points[2] = {x, y};
    VDIPB query = *pb;
    pb->control[0] = 105;
    pb->control[1] = 1;
    pb->control[3] = 0;
    query.ptsin = points;
    vdi(&query);
    return pb->control[4] == 2 ? pb->intout[1] : -1;
}

short scene_virtual_workstation(short handle, int open)
{
    short control[15] = {open ? 100 : 101, 0, 0, open ? 11 : 0, 0, 0, handle};
    short intin[11] = {1,1,1,1,1,1,1,1,1,1,2}, intout[45], ptsout[12];
    VDIPB pb = {control, intin, 0, intout, ptsout};
    vdi(&pb);
    return control[6];
}

short scene_workstation_pixel(short handle, short x, short y)
{
    short control[15] = {0, 0, 0, 0, 0, 0, handle}, intout[2];
    VDIPB pb = {control, 0, 0, intout, 0};
    return pixel(&pb,x,y);
}

int paint_surface(int fd, short x, short y, short width, short height, uint32_t color)
{
    short control[15] = {0}, intin[11] = {1,1,1,1,1,1,1,1,1,1,2};
    short ptsin[4], intout[45], ptsout[12];
    VDIPB pb = { control, intin, ptsin, intout, ptsout };
    short bounds[4] = {x, y, x + width - 1, y + height - 1};
    VDI_SURFACE *target;
    int32_t scope;
    int ok;

    if (!workstation) {
        short physical;
        context = vdi_context_create();
        if (!context) return 0;
        control[0] = 1; control[3] = 11;
        vdi_open_context(&pb, context);
        physical = control[6];
        if (!physical) return 0;
        control[0] = 100;
        vdi(&pb);
        workstation = control[6];
        control[0] = 2; control[6] = physical;
        vdi(&pb);
        if (!workstation) return 0;
    }
    if (vdi_surface_map(fd, 0, 0, &target)) return 0;
    scope = vdi_context_begin(context, target, x, y, bounds);
    vdi_surface_unmap(target);
    if (scope < 0) return 0;

    /* A single workstation follows each independent surface scope. */
    control[6] = workstation;
    control[0] = 129; control[3] = 1;
    intin[0] = 0;
    vdi(&pb);
    control[0] = 14; control[3] = 4;
    intin[0] = 1;
    intin[1] = (((color >> 16) & 255) * 1000 + 127) / 255;
    intin[2] = (((color >>  8) & 255) * 1000 + 127) / 255;
    intin[3] = ((color & 255) * 1000 + 127) / 255;
    vdi(&pb);
    control[0] = 114; control[1] = 2; control[3] = 0;
    ptsin[0] = x; ptsin[1] = y;
    ptsin[2] = x + width - 1; ptsin[3] = y + height - 1;
    vdi(&pb);
    ok = pixel(&pb, x + width - 1, y + height - 1) == 1 &&
         pixel(&pb, x + width, y + height - 1) == -1;
    return !vdi_context_end(context, scope) && ok;
}
