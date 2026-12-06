/* Keep the GEMlib and AES OBJECT declarations in separate translation units. */
#include "vdi_binding.h"
#include "libvdi_surface.h"
#include "libvdi_driver.h"
#include "cdisbind.h"
#include "gemerror.h"
#include <mint/osbind.h>

static short open_workstation(VDI_SURFACE *surface, VDI_RENDER_CONTEXT *context,
                              short parent, short device[45], short sizes[12])
{
    short control[15] = {parent ? 100 : 1, 0, 0, 11, 0, 0, parent};
    short input[11] = {1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 2};
    VDIPB pb = {control, input, 0, device, sizes};
    if (surface) vdi_open_surface(&pb, surface, 0);
    else if (context) vdi_open_context(&pb, context);
    else vdi_dispatch(&pb);
    return control[6];
}

short aes_vdi_open(VDI_SURFACE *surface, short device[45], short sizes[12])
{
    return open_workstation(surface, 0, 0, device, sizes);
}

short aes_vdi_open_context(VDI_RENDER_CONTEXT *context, short device[45], short sizes[12])
{
    return open_workstation(0, context, 0, device, sizes);
}

short aes_vdi_open_child(short parent, short device[45], short sizes[12])
{
    return open_workstation(0, 0, parent, device, sizes);
}

int32_t aes_vdi_command(short handle, short opcode, short point_count, short int_count,
                        const short *points, const short *input, short *out, short *outpoints)
{
    short control[15] = {opcode, point_count, 0, int_count, 0, 0, handle};
    VDIPB pb = {control, input, points, out, outpoints};
    return vdi_call(&pb);
}

int32_t aes_vdi_copy_region(short parent, const short points[8], const short clip[4])
{
    MFDB screen = {0}, *form = &screen;
    short device[45], sizes[12], enabled = 1, mode = 3;
    short control[15] = {109, 4, 0, 1};
    VDIPB pb = {control, &mode, points, 0, 0};
    int32_t result;
    short handle = aes_vdi_open_child(parent,device,sizes);
    if (!handle) return ENSMEM;
    result = aes_vdi_command(handle,129,2,1,clip,&enabled,0,0);
    if (result == E_OK) {
        control[6] = handle;
        __builtin_memcpy(control+7,&form,sizeof(form));
        __builtin_memcpy(control+7+sizeof(form)/sizeof(short),&form,sizeof(form));
        result = vdi_call(&pb);
    }
    aes_vdi_command(handle,101,0,0,0,0,0,0);
    return result;
}

int32_t aes_vdi_surface_create(int16_t width, int16_t height, int masked, int *fd, VDI_SURFACE **surface)
{
    CDIS_LAYOUT format = {masked ? CDIS_MASKED_RGB8888_LE : CDIS_XRGB8888_LE,
                          width, height, (uint32_t)width * 4};
    int32_t result, backing;
    backing = cdis_call(CDIS_SURFACE_CREATE, &format, sizeof(format), 0);
    if (backing < 0) return backing;
    result = vdi_surface_map(backing, 0, 0, surface);
    if (result) Fclose(backing);
    else *fd = backing;
    return result;
}

void aes_vdi_surface_unmap(VDI_SURFACE *surface) { vdi_surface_unmap(surface); }
void aes_vdi_surface_close(int fd) { Fclose(fd); }
