/* Native VDI parameter block adapter for the AES regression clients. */
#include "libvdi_driver.h"
#include "portab.h"

LONG gem_probe_vdi(WORD control[15], const WORD *in, const WORD *points,
                   WORD *out, WORD *outpoints)
{
    VDIPB pb = {control,in,points,out,outpoints};
    return vdi_call(&pb);
}
