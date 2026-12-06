/* Two overlapping AES windows on a single native VDI workstation. */
#include "libaes.h"
#include <mint/osbind.h>

short scene_virtual_workstation(short handle, int open);
short scene_workstation_pixel(short handle, short x, short y);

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
    rear = mt_wind_create(NAME|MOVER,30,50,180,180,&aes);
    front = mt_wind_create(NAME|MOVER,145,90,180,180,&aes);
    VERIFY(rear > 0 && front > 0 && rear != front);
    VERIFY(mt_wind_open(rear,30,50,180,180,&aes));
    VERIFY(mt_wind_open(front,145,90,180,180,&aes));

    VERIFY(mt_wind_get_grect(front,WF_FIRSTXYWH,&front_region,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x,front_region.g_y) == -1);
    VERIFY(mt_wind_update(BEG_UPDATE,&aes));
    VERIFY(mt_wind_get_grect(rear,WF_FIRSTXYWH,&rear_region,&aes) && rear_region.g_w > 2);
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

    VERIFY(mt_wind_set(front,WF_CURRXYWH,400,110,180,180,&aes));
    VERIFY(mt_wind_update(BEG_UPDATE,&aes));
    VERIFY(mt_wind_get_grect(front,WF_FIRSTXYWH,&front_region,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == BLUE);
    VERIFY(mt_wind_set(front,WF_CURRXYWH,400,110,200,170,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == -1);
    VERIFY(mt_wind_get_grect(front,WF_FIRSTXYWH,&front_region,&aes));
    VERIFY(paint_colour(&aes,&front_region,BLUE));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == BLUE);
    VERIFY(mt_wind_close(front,&aes));
    VERIFY(scene_workstation_pixel(userdef_handle,front_region.g_x+1,front_region.g_y+1) == -1);
    VERIFY(mt_wind_update(END_UPDATE,&aes));
    VERIFY(mt_wind_delete(front,&aes));
    VERIFY(mt_wind_delete(rear,&aes));
    (void)scene_virtual_workstation(userdef_handle,0);
    VERIFY(mt_appl_exit(&aes));
    return 0;
}
