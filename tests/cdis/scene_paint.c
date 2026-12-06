/* Native VDI drawing for the scanout regression. SPDX-License-Identifier: GPL-2.0-or-later */
#include "libvdi_surface.h"

int paint_surface(int fd, short x, short y, short width, short height, uint32_t color)
{
    short control[15] = {0}, intin[11] = {1,1,1,1,1,1,1,1,1,1,2};
    short ptsin[4], intout[45], ptsout[12];
    VDIPB pb = { control, intin, ptsin, intout, ptsout };
    VDI_SURFACE *target;
    int result;

    control[0] = 1;
    control[3] = 11;
    vdi(&pb);
    if (!control[6]) return 0;
    result = vdi_surface_map(fd, x, y, &target);
    if (result == 0) {
        control[0] = 14; control[3] = 4;
        intin[0] = 1;
        intin[1] = (((color >> 16) & 255) * 1000 + 127) / 255;
        intin[2] = (((color >>  8) & 255) * 1000 + 127) / 255;
        intin[3] = ((color & 255) * 1000 + 127) / 255;
        vdi(&pb);
        control[0] = 114; control[1] = 2; control[3] = 0;
        ptsin[0] = x; ptsin[1] = y;
        ptsin[2] = x + width - 1; ptsin[3] = y + height - 1;
        result = vdi_draw_surface(&pb, target, 0);
        vdi_surface_unmap(target);
    }
    control[0] = 2;
    vdi(&pb);
    return result == 0;
}
