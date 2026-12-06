#include "gem.h"
#include "gemerror.h"
#include "native_probe.h"
#include "gem_draw_probe.h"

/* In a separate translation unit, the shared library uses GEMlib's VDIPB. */
LONG gem_probe_vdi(WORD control[15], const WORD *in, const WORD *points,
                   WORD *out, WORD *outpoints);

static WORD open_child(const WORD *input, WORD parent, WORD device[45], WORD sizes[12])
{
    WORD control[15] = {100,0,0,11,0,0,parent};
    return gem_probe_vdi(control,input,NULL,device,sizes) == E_OK ? control[6] : 0;
}

LONG gem_probe_open(WORD *handle, WORD *width, WORD *height)
{
    static const WORD input[11] = {1,1,1,1,1,1,1,0,1,1,2};
    WORD parent = graf_handle(NULL,NULL,NULL,NULL), device[45], sizes[12];
    if (parent <= 0) return EUNDEV;
    *handle = open_child(input,parent,device,sizes);
    if (!*handle) return EUNDEV;
    *width = device[0]+1;
    *height = device[1]+1;
    return E_OK;
}
LONG gem_probe_close(WORD handle)
{
    WORD control[15] = {101,0,0,0,0,0,handle};
    return gem_probe_vdi(control,NULL,NULL,NULL,NULL);
}
int gem_probe_pixel(WORD handle, WORD x, WORD y)
{
    const WORD point[2] = {x,y};
    WORD control[15] = {105,1,0,0,0,0,handle}, output[2];
    return gem_probe_vdi(control,NULL,point,output,NULL) == E_OK && control[4] == 2 ? output[1] : -1;
}

/* Raw display ownership probe, independent of the public GEM adapter. */
LONG gem_probe_display_begin(void)
{
    LONG session=probe_session_open();
    LONG result=probe_display_lock(session,1,0);
    return result < 0 ? result : session;
}
LONG gem_probe_display_end(LONG session)
{
    return probe_display_lock(session,0,0);
}

LONG gem_probe_cell(WORD handle, WORD *width, WORD *height)
{
    WORD control[15] = {38,0,0,0,0,0,handle}, output[6], sizes[4];
    LONG status = gem_probe_vdi(control,NULL,NULL,output,sizes);
    if (status == E_OK) { *width = sizes[2]; *height = sizes[3]; }
    return status;
}

void v_opnvwk(WORD *input, WORD *handle, WORD *output)
{
    *handle = open_child(input,*handle,output,output+45);
}
void v_clsvwk(WORD handle) { (void)gem_probe_close(handle); }

LONG gem_probe_swatch(WORD handle, WORD x, WORD y, WORD pen, WORD *pixel)
{
    OBJECT object = { 0 };
    BITBLK bits = { 0 };
    WORD data = -1;
    LONG result = EACCDN;
    if (!form_dial(FMD_START,0,0,0,0,x,y,16,1)) return EACCDN;
    object.ob_next = object.ob_head = object.ob_tail = -1; object.ob_type = G_IMAGE;
    object.ob_x = x; object.ob_y = y; object.ob_width = 16; object.ob_height = 1;
    object.ob_spec.bitblk = &bits; bits.bi_pdata = &data; bits.bi_wb = 2; bits.bi_hl = 1; bits.bi_color = pen;
    if (objc_draw(&object,0,0,x,y,16,1)) {
        *pixel = gem_probe_pixel(handle,x,y);
        if (*pixel >= 0) result = E_OK;
    }
    if (!form_dial(FMD_FINISH,0,0,0,0,x,y,16,1)) result = EACCDN;
    return result;
}
