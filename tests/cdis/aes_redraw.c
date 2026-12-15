/* Two overlapping AES windows on a single native VDI workstation. */
#include "libaes.h"
#include <mint/osbind.h>
#include "fpoll_abi.h"
#include "pclone.h"
#include "pexecve.h"
#include "threadcalls.h"
#include "../include/mmapcall.h"

short scene_virtual_workstation(short handle, int open);
short scene_workstation_pixel(short handle, short x, short y);
int scene_timer_exchange(short handle);
int scene_timer_scope(short handle, short x, short y, short colour);
int scene_input_state(short handle);

#define VERIFY(condition) do { if (!(condition)) return __LINE__; } while (0)

static short userdef_handle, userdef_pixel;

static WORD check_userdef(PARMBLK *block)
{
    userdef_pixel = scene_workstation_pixel(userdef_handle,block->pb_xc,block->pb_yc);
    return 0;
}

static short paint_colour(AESGLOBAL *aes, const GRECT *rect, short colour)
{
    OBJECT box = {-1,-1,-1,G_BOX,LASTOB,0,{0},0,0,0,0};
    box.ob_spec.index = 0x70 | colour;
    box.ob_x = rect->g_x; box.ob_y = rect->g_y;
    box.ob_width = rect->g_w; box.ob_height = rect->g_h;
    return mt_objc_draw(&box,0,0,rect->g_x,rect->g_y,rect->g_w,rect->g_h,aes);
}

static int edit_occluded_window(AESGLOBAL *aes, short rear, short front)
{
    AES_WINDOW_SCOPE rear_scope = {0}, front_scope = {0};
    GRECT overlap = {170,120,5,5}, visible;
    short x = overlap.g_x+1, y = overlap.g_y+1;

    VERIFY(mt_wind_draw_begin(rear,&rear_scope,aes));
    VERIFY(paint_colour(aes,&overlap,GREEN));
    VERIFY(scene_workstation_pixel(userdef_handle,x,y) == GREEN);
    VERIFY(mt_wind_draw_begin(front,&front_scope,aes));
    VERIFY(scene_workstation_pixel(userdef_handle,x,y) == BLUE);
    VERIFY(!mt_wind_draw_end(&rear_scope,aes));
    VERIFY(mt_wind_draw_end(&front_scope,aes));
    VERIFY(scene_workstation_pixel(userdef_handle,x,y) == GREEN);
    VERIFY(mt_wind_get_grect(front,WF_FIRSTXYWH,&visible,aes));
    VERIFY(scene_workstation_pixel(userdef_handle,x,y) == BLUE);
    VERIFY(mt_wind_draw_end(&rear_scope,aes));
    VERIFY(scene_workstation_pixel(userdef_handle,x,y) == -1);
    return 0;
}

struct retired_redraw {
    AESGLOBAL *aes;
    short window;
    int fault;
    volatile int entered;
};

static void abandon_redraw(void *argument)
{
    struct retired_redraw *worker = argument;
    GRECT bounds;
    if (!mt_wind_update(BEG_UPDATE,worker->aes) ||
        !mt_wind_get_grect(worker->window,WF_FIRSTXYWH,&bounds,worker->aes) || bounds.g_w <= 0)
        Pterm(1);
    if (!worker->fault && !scene_timer_scope(userdef_handle,bounds.g_x+1,bounds.g_y+1,BLUE))
        Pterm(2);
    worker->entered = 1;
    if (worker->fault) __builtin_trap();
    Pterm(0);
}

static int retired_thread_redraw(AESGLOBAL *aes, short window, GRECT *region, int fault)
{
    enum { stack_bytes = 16384 };
    struct retired_redraw worker = {aes, window, fault, 0};
    struct ptos_clone_args clone = {0};
    int32_t status = -1;
    long tid, stack = Malloc(stack_bytes);
    VERIFY(stack > 0);
    clone.flags = CLONE_VM | CLONE_SAME_PROCESS;
    clone.entry = abandon_redraw;
    clone.argument = &worker;
    clone.stack_base = (void *)stack;
    clone.stack_size = stack_bytes;
    tid = sys6(GEMDOS_PCLONE,(long)&clone,sizeof(clone),0,0,0,0);
    VERIFY(tid > 0 && !sys6(GEMDOS_PTHJOIN,tid,(long)&status,0,0,0,0));
    VERIFY(worker.entered && ((status != 0) == fault) && !Mfree((void *)stack));
    VERIFY(mt_wind_update(BEG_UPDATE,aes));
    VERIFY(scene_workstation_pixel(userdef_handle,region->g_x+1,region->g_y+1) == -1);
    VERIFY(mt_wind_get_grect(window,WF_FIRSTXYWH,region,aes));
    VERIFY(scene_workstation_pixel(userdef_handle,region->g_x+1,region->g_y+1) == BLUE);
    VERIFY(mt_wind_update(END_UPDATE,aes));
    return 0;
}

static int oversized_window(AESGLOBAL *aes)
{
    GRECT desktop, region, mark;
    short dx, window;
    VERIFY(mt_wind_get_grect(0,WF_WORKXYWH,&desktop,aes) && desktop.g_w >= 100);
    /* The backing stays two screens wide. The last two columns become
     * work pixels on growth and must use the newly selected fill pen. */
    dx = desktop.g_w;
    window = mt_wind_create(0,-dx,100,2*dx-1,140,aes);
    VERIFY(window > 0 && mt_wind_open(window,-dx,100,2*dx-1,140,aes));
    VERIFY(mt_wind_set(window,WF_COLOR,W_WORK,0x1172,0x1172,0,aes));
    VERIFY(mt_wind_set(window,WF_CURRXYWH,-dx,100,2*dx+1,140,aes));
    VERIFY(mt_wind_update(BEG_UPDATE,aes));
    VERIFY(mt_wind_get_grect(window,WF_FIRSTXYWH,&region,aes));
    VERIFY(scene_workstation_pixel(userdef_handle,dx-3,110) == WHITE);
    VERIFY(scene_workstation_pixel(userdef_handle,dx-2,110) == RED);
    VERIFY(scene_workstation_pixel(userdef_handle,dx-1,110) == RED);
    VERIFY(mt_wind_update(END_UPDATE,aes) && mt_wind_delete(window,aes));

    dx = desktop.g_w * 3 / 4;
    VERIFY(dx + 12 < desktop.g_w);
    window = mt_wind_create(0,-30000,100,32767,140,aes);
    VERIFY(window > 0 && mt_wind_open(window,-30000,100,32767,140,aes));
    VERIFY(mt_wind_update(BEG_UPDATE,aes));
    VERIFY(mt_wind_get_grect(window,WF_FIRSTXYWH,&region,aes));
    mark = (GRECT){dx+10,region.g_y+10,5,5};
    VERIFY(paint_colour(aes,&mark,GREEN));
    VERIFY(scene_workstation_pixel(userdef_handle,mark.g_x+1,mark.g_y+1) == GREEN);
    VERIFY(mt_wind_set(window,WF_CURRXYWH,-30000-dx,100,32767,140,aes));
    VERIFY(scene_workstation_pixel(userdef_handle,11,mark.g_y+1) == -1);
    VERIFY(mt_wind_get_grect(window,WF_FIRSTXYWH,&region,aes));
    VERIFY(scene_workstation_pixel(userdef_handle,11,mark.g_y+1) == GREEN);
    VERIFY(mt_wind_update(END_UPDATE,aes) && mt_wind_delete(window,aes));
    return 0;
}

int test_aes_redraw(void)
{
    AESGLOBAL aes = {0};
    GRECT rear_region, front_region, ignored;
    short physical, rear, front;
    USERBLK user = {check_userdef,0};
    OBJECT box = {-1,-1,-1,G_USERDEF,LASTOB,0,{0},0,0,0,0};

    VERIFY(mt_appl_init(&aes) > 0);
    physical = mt_graf_surface_handle(&aes);
    VERIFY(physical > 0 && mt_graf_handle(0,0,0,0,&aes) == physical);
    userdef_handle = scene_virtual_workstation(physical,1);
    VERIFY(userdef_handle > 0);
    VERIFY(scene_input_state(userdef_handle));
    VERIFY(scene_timer_exchange(userdef_handle));
    rear = mt_wind_create(NAME|MOVER,30,50,180,180,&aes);
    front = mt_wind_create(NAME|MOVER,145,90,180,180,&aes);
    VERIFY(rear > 0 && front > 0 && rear != front);
    VERIFY(mt_wind_open(rear,30,50,180,180,&aes));
    VERIFY(mt_wind_open(front,145,90,180,180,&aes));

    VERIFY(mt_wind_get_grect(front,WF_FIRSTXYWH,&front_region,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x,front_region.g_y) == -1);
    VERIFY(mt_wind_update(BEG_UPDATE,&aes));
    VERIFY(mt_wind_get_grect(rear,WF_FIRSTXYWH,&rear_region,&aes) && rear_region.g_w > 2);
    VERIFY(scene_workstation_pixel(userdef_handle,rear_region.g_x+1,rear_region.g_y+1) == WHITE);
    VERIFY(paint_colour(&aes,&rear_region,RED));
    VERIFY(scene_workstation_pixel(userdef_handle,rear_region.g_x+1,rear_region.g_y+1) == RED);
    VERIFY(mt_wind_get_grect(front,WF_CURRXYWH,&ignored,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,rear_region.g_x+1,rear_region.g_y+1) == RED);

    VERIFY(mt_wind_update(BEG_UPDATE,&aes));
    VERIFY(mt_wind_get_grect(front,WF_FIRSTXYWH,&front_region,&aes) && front_region.g_w > 2);
    VERIFY(paint_colour(&aes,&front_region,BLUE));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == BLUE);
    VERIFY(scene_workstation_pixel(userdef_handle,rear_region.g_x+1,rear_region.g_y+1) == -1);
    box.ob_spec.userblk = &user;
    box.ob_x = front_region.g_x; box.ob_y = front_region.g_y;
    box.ob_width = front_region.g_w; box.ob_height = front_region.g_h;
    VERIFY(mt_objc_draw(&box,0,0,box.ob_x,box.ob_y,box.ob_width,box.ob_height,&aes));
    VERIFY(userdef_pixel == BLUE);
    VERIFY(mt_wind_update(END_UPDATE,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,rear_region.g_x+1,rear_region.g_y+1) == RED);
    VERIFY(mt_wind_update(END_UPDATE,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,rear_region.g_x+1,rear_region.g_y+1) == -1);
    VERIFY(!edit_occluded_window(&aes,rear,front));
    VERIFY(!retired_thread_redraw(&aes,front,&front_region,0));
    VERIFY(!retired_thread_redraw(&aes,front,&front_region,1));

    VERIFY(mt_wind_set(front,WF_CURRXYWH,400,110,180,180,&aes));
    VERIFY(mt_wind_update(BEG_UPDATE,&aes));
    VERIFY(mt_wind_get_grect(front,WF_FIRSTXYWH,&front_region,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == BLUE);
    VERIFY(mt_wind_set(front,WF_COLOR,W_WORK,0x1172,0x1172,0,&aes));
    VERIFY(mt_wind_set(front,WF_CURRXYWH,400,110,200,170,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == -1);
    VERIFY(mt_wind_get_grect(front,WF_FIRSTXYWH,&front_region,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == BLUE);
    VERIFY(scene_workstation_pixel(userdef_handle,579,160) == RED); /* old frame */
    VERIFY(scene_workstation_pixel(userdef_handle,590,160) == RED);
    VERIFY(paint_colour(&aes,&front_region,BLUE));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == BLUE);
    VERIFY(mt_wind_close(front,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == -1);
    VERIFY(mt_wind_update(END_UPDATE,&aes));
    VERIFY(mt_wind_delete(front,&aes));
    VERIFY(mt_wind_delete(rear,&aes));
    VERIFY(!oversized_window(&aes));
    (void)scene_virtual_workstation(userdef_handle,0);
    VERIFY(mt_appl_exit(&aes));
    return 0;
}

int test_independent_aes(int child)
{
    AESGLOBAL aes = {0};
    GRECT bounds = child ? (GRECT){32,24,48,48} : (GRECT){8,8,56,48};
    GRECT region;
    short window, workstation, initial;
    const char *args[] = { "C:\\EMUDESK.PRG", "window", NULL };
    VERIFY(mt_appl_init(&aes) > 0);
    workstation = scene_virtual_workstation(mt_graf_surface_handle(&aes),1);
    VERIFY(workstation > 0);
    window = mt_wind_create(0,bounds.g_x,bounds.g_y,bounds.g_w,bounds.g_h,&aes);
    VERIFY(window > 0 && mt_wind_open(window,bounds.g_x,bounds.g_y,bounds.g_w,bounds.g_h,&aes));
    VERIFY(mt_wind_update(BEG_UPDATE,&aes));
    VERIFY(mt_wind_get_grect(window,WF_FIRSTXYWH,&region,&aes) && region.g_w > 2);
    initial = scene_workstation_pixel(workstation,region.g_x+3,region.g_y+3);
    VERIFY(initial == WHITE);
    VERIFY(paint_colour(&aes,&region,child ? BLUE : RED));
    VERIFY(scene_workstation_pixel(workstation,region.g_x+3,region.g_y+3) == (child ? BLUE : RED));
    VERIFY(mt_wind_update(END_UPDATE,&aes));
    if (child) {
        (void)Cconws("CDIS independent GEM windows ready\r\n");
        (void)sys6(GEMDOS_FPOLL_TIME64,0,0,0,1800,0,0);
    } else {
        VERIFY(!sys6(GEMDOS_PEXECVE,0,(long)args[0],(long)args,(long)(args+2),0,0));
    }
    VERIFY(mt_wind_delete(window,&aes));
    (void)scene_virtual_workstation(workstation,0);
    VERIFY(mt_appl_exit(&aes));
    return 0;
}
