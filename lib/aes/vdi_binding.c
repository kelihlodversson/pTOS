/* Keep the GEMlib and AES OBJECT declarations in separate translation units. */
#include "vdi_binding.h"
#include "libvdi_surface.h"
#include "cdisbind.h"
#include "gemerror.h"
#include <mint/osbind.h>

short aes_vdi_open(VDI_SURFACE *surface, short device[45], short sizes[12])
{
    short control[15] = {1, 0, 0, 11};
    short input[11] = {1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 2};
    VDIPB pb = {control, input, 0, device, sizes};
    vdi_open_surface(&pb, surface, 0);
    return control[6];
}

void aes_vdi_command(short handle, short opcode, short point_count, short int_count,
                     const short *points, const short *input, short *out, short *outpoints)
{
    short control[15] = {opcode, point_count, 0, int_count, 0, 0, handle};
    VDIPB pb = {control, input, points, out, outpoints};
    vdi_dispatch(&pb);
}

int32_t aes_vdi_surface_create(int16_t width, int16_t height, int *fd, VDI_SURFACE **surface)
{
    CDIS_LAYOUT format = {CDIS_XRGB8888_LE, width, height, (uint32_t)width * 4};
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
