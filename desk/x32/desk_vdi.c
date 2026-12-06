/* Canonical VDI parameter block for the desktop's native workstation. */
#include "libvdi_driver.h"
#include "desk_vdi.h"

int32_t desk_native_vdi(short *control, const short *input, const short *points,
                        short *output, short *outpoints)
{
    VDIPB pb = {control,input,points,output,outpoints};
    return vdi_call(&pb);
}
