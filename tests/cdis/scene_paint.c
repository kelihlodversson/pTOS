/* Native VDI drawing for the scanout regression. SPDX-License-Identifier: GPL-2.0-or-later */
#include "libvdi_surface.h"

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

int paint_surface(int fd, short x, short y, short width, short height, uint32_t color)
{
    short control[15] = {0}, intin[11] = {1,1,1,1,1,1,1,1,1,1,2};
    short ptsin[4], intout[45], ptsout[12];
    VDIPB pb = { control, intin, ptsin, intout, ptsout };
    short bounds[4] = {x, y, x + width - 1, y + height - 1};
    VDI_SURFACE *target;
    short physical, virtual;
    int ok = 0;

    if (vdi_surface_map(fd, x, y, &target)) return 0;
    control[0] = 1;
    control[3] = 11;
    vdi_open_surface(&pb, target, bounds);
    vdi_surface_unmap(target);
    physical = control[6];
    if (!physical) return 0;
    control[0] = 100;
    vdi(&pb);
    virtual = control[6];
    control[0] = 2;
    control[6] = physical;
    vdi(&pb);
    if (virtual) {
        /* Disabling clipping restores the immutable target bounds. The
         * virtual handle retains its mapping after the physical close. */
        control[6] = virtual;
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
        control[0] = 101;
        vdi(&pb);
    }
    return ok;
}
