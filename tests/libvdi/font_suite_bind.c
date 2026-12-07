/* Native workstation binding for the existing GDOS pixel and metric suites. */
#include <mint/osbind.h>
#include "cdisbind.h"
#include "libvdi_driver.h"
#include "libvdi_surface.h"

void vs_native_dispatch(short *c, const short *in, const short *p, short *out, short *r)
{
    VDIPB pb = {c,in,p,out,r};
    vdi(&pb);
}

long vs_native_gdos(void) { return vdi_gdos(); }

short vs_native_open(short *out, short *points)
{
    short c[15] = {1,0,0,11}, in[11] = {1,1,1,1,1,1,1,1,1,1,2};
    VDIPB pb = {c,in,0,out,points};
    CDIS_DISPLAY display;
    CDIS_LAYOUT layout;
    VDI_SURFACE *target;
    long fd, result;
    short parent, child;

    if (cdis_call(CDIS_DISPLAY_INFO,&display,sizeof(display),0) < 0) return 0;
    layout = (CDIS_LAYOUT){CDIS_XRGB8888_LE,display.width,display.height,display.width*4};
    fd = cdis_call(CDIS_SURFACE_CREATE,&layout,sizeof(layout),0);
    if (fd < 0) return 0;
    result = vdi_surface_map(fd,0,0,&target);
    Fclose(fd);
    if (result) return 0;
    vdi_open_surface(&pb,target,0);
    vdi_surface_unmap(target);
    parent = c[6];
    if (!parent) return 0;
    c[0] = 100;
    child = vdi_call(&pb) ? 0 : c[6];
    c[0] = 2; c[6] = parent;
    vdi(&pb);
    return child;
}
