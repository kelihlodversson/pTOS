/* Keep the GEMlib and AES OBJECT declarations in separate translation units. */
#include "vdi_binding.h"
#include "libvdi_surface.h"
#include "libvdi_driver.h"
#include "cdisbind.h"
#include "gemerror.h"
#include <mint/osbind.h>

static short open_workstation(VDI_RENDER_CONTEXT *context,
                              short parent, short device[45], short sizes[12], short fill_pen)
{
    short control[15] = {parent ? 100 : 1, 0, 0, 11, 0, 0, parent};
    short input[11] = {1, 1, 1, 1, 1, 1, 1, fill_pen >= 0, 1, fill_pen >= 0 ? fill_pen : 1, 2};
    VDIPB pb = {control, input, 0, device, sizes};
    if (context) vdi_open_context(&pb, context);
    else vdi_dispatch(&pb);
    return control[6];
}

short aes_vdi_open_context(VDI_RENDER_CONTEXT *context, short device[45], short sizes[12])
{
    return open_workstation(context, 0, device, sizes, -1);
}

short aes_vdi_open_child(short parent, short device[45], short sizes[12])
{
    return open_workstation(0, parent, device, sizes, -1);
}

int32_t aes_vdi_command_sub(short handle, short opcode, short sub, short point_count,
                            short int_count, const short *points, const short *input,
                            short *out, short *outpoints)
{
    short control[15] = {opcode, point_count, 0, int_count, 0, sub, handle};
    VDIPB pb = {control, input, points, out, outpoints};
    return vdi_call(&pb);
}

int32_t aes_vdi_command(short handle, short opcode, short point_count, short int_count,
                        const short *points, const short *input, short *out, short *outpoints)
{
    return aes_vdi_command_sub(handle,opcode,0,point_count,int_count,points,input,out,outpoints);
}

int32_t aes_vdi_draw_text(VDI_RENDER_CONTEXT *context, short handle, short x, short y,
                         const short *text, short count, const short clip[4])
{
    short control[15] = {8,1,0,count,0,0,handle};
    short position[2] = {x,y};
    VDIPB pb = {control,text,position,0,0};
    return vdi_draw_context(&pb,context,clip);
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

int32_t aes_vdi_surface_create(int16_t width, int16_t height, uint32_t format, int *fd, VDI_SURFACE **surface)
{
    CDIS_LAYOUT layout = {format, width, height, (uint32_t)width * 4};
    int32_t result, backing;
    backing = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    if (backing < 0) return backing;
    result = vdi_surface_map(backing, 0, 0, surface);
    if (result) Fclose(backing);
    else *fd = backing;
    return result;
}

int32_t aes_vdi_prefill(short parent, VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface,
                        short width, short height, short pen, const short keep[4])
{
    /* Half-open strips around the retained work area, in backing coordinates. */
    const short strips[4][4] = {
        {0,0,width,keep[1]}, {0,keep[3],width,height},
        {0,keep[1],keep[0],keep[3]}, {keep[2],keep[1],width,keep[3]}
    };
    short device[45], sizes[12];
    short handle = open_workstation(0,parent,device,sizes,pen);
    int32_t x, y, result = E_OK;
    int i;
    if (!handle) return ENSMEM;

    /* The private workstation clips to the display. Tile larger backings
     * by placing each strip's next tile at the workstation origin. */
    for (i = 0; i < 4; i++) {
        const short *r = strips[i];
        for (y = r[1]; y < r[3]; y += device[1]+1L) {
            for (x = r[0]; x < r[2]; x += device[0]+1L) {
                short bounds[4] = {0,0,r[2]-x-1,r[3]-y-1};
                int32_t token = vdi_context_begin(context,surface,-x,-y,0);
                if (token < 0) { result = token; goto done; }
                result = aes_vdi_command(handle,114,2,0,bounds,0,0,0);
                if (vdi_context_end(context,token) != E_OK) result = EINVAL;
                if (result != E_OK) goto done;
            }
        }
    }
done:
    aes_vdi_command(handle,101,0,0,0,0,0,0);
    return result;
}

void aes_vdi_surface_unmap(VDI_SURFACE *surface) { vdi_surface_unmap(surface); }
void aes_vdi_surface_close(int fd) { Fclose(fd); }
