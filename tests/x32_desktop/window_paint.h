/* Clip the same GEM object against every visible part of the window. */
#ifndef TEST_DESKTOP_WINDOW_PAINT_H
#define TEST_DESKTOP_WINDOW_PAINT_H
#include "autoconf.h"

static int select_workstation(void)
{
#if CONF_WITH_CDIS_SURFACES
    return mt_graf_surface_handle(&aes_global) > 0;
#else
    return graf_handle(NULL,NULL,NULL,NULL) > 0;
#endif
}

static int draw(short window)
{
    GRECT bounds, clip;
    OBJECT box = {-1,-1,-1,G_BOX,LASTOB,0,{0},0,0,0,0};
    int ok;
    if (!wind_update(BEG_UPDATE)) return 0;
    ok = wind_get_grect(window, WF_WORKXYWH, &bounds) && wind_get_grect(window, WF_FIRSTXYWH, &clip);
    if (ok) {
        box.ob_spec.index = 0x70;
        box.ob_x = bounds.g_x; box.ob_y = bounds.g_y;
        box.ob_width = bounds.g_w; box.ob_height = bounds.g_h;
        while (ok && clip.g_w && clip.g_h) {
            ok = objc_draw(&box,0,0,clip.g_x,clip.g_y,clip.g_w,clip.g_h) &&
                 wind_get_grect(window,WF_NEXTXYWH,&clip);
        }
    }
    return wind_update(END_UPDATE) && ok;
}
#endif
