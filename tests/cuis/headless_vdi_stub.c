/* Shared hosted fixtures for libaes paths without a native display. */
#include "desktop.h"
#include "classic_painter.h"
#include "gemerror.h"
#include "overlay.h"

#ifndef TEST_WITH_AES_DRAW
void aes_classic_trees_reset(AESGLOBAL *global) { (void)global; }
uint32_t aes_classic_desktop_address(AESGLOBAL *global) { (void)global; return 0; }
WORD aes_classic_desktop_draw(AESGLOBAL *global, VDI_SURFACE *target, WORD root, const GRECT *clip)
{
    (void)global; (void)target; (void)root; (void)clip;
    __builtin_trap();
}

#ifndef TEST_WITH_WINDOW_BACKING
int32_t aes_vdi_surface_create(int16_t width, int16_t height, uint32_t format, int *fd, VDI_SURFACE **surface)
{
    (void)width; (void)height; (void)format; (void)fd; (void)surface;
    return EINVFN;
}
void aes_vdi_surface_close(int fd) { (void)fd; __builtin_trap(); }
void aes_vdi_surface_unmap(VDI_SURFACE *surface) { (void)surface; __builtin_trap(); }
#endif
short aes_vdi_open_child(short handle, short device[45], short sizes[12])
{
    (void)handle; (void)device; (void)sizes;
    __builtin_trap();
}
int32_t aes_vdi_command(short handle, short opcode, short point_count, short int_count,
                        const short *points, const short *input, short *out, short *outpoints)
{
    (void)handle; (void)opcode; (void)point_count; (void)int_count;
    (void)points; (void)input; (void)out; (void)outpoints;
    __builtin_trap();
}
int32_t aes_vdi_copy_region(short handle, const short points[8], const short clip[4])
{
    (void)handle; (void)points; (void)clip;
    __builtin_trap();
}
void vdi_context_release(VDI_RENDER_CONTEXT *context) { if (context) __builtin_trap(); }
void vdi_context_reset(VDI_RENDER_CONTEXT *context) { if (context) __builtin_trap(); }
#ifndef TEST_WITH_WINDOW_BACKING
void vdi_context_revoke_surface(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface)
{
    if (context || surface) __builtin_trap();
}
int32_t vdi_context_begin(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface,
                          int16_t x, int16_t y, const int16_t clip[4])
{
    (void)context; (void)surface; (void)x; (void)y; (void)clip;
    __builtin_trap();
}
int32_t vdi_context_end(VDI_RENDER_CONTEXT *context, int32_t token)
{
    (void)context; (void)token;
    __builtin_trap();
}
#endif

BOOL aes_overlay_open(AESGLOBAL *global, const GRECT *rect, AES_OVERLAY *overlay)
{
    (void)global; (void)rect; (void)overlay;
    return FALSE;
}
BOOL aes_overlay_show(const AES_OVERLAY *overlay) { (void)overlay; __builtin_trap(); }
BOOL aes_overlay_close(AESGLOBAL *global, AES_OVERLAY *overlay)
{
    (void)global;
    return !overlay->token;
}
#ifndef TEST_WITH_WINDOW_BACKING
WORD aes_objc_draw_surface(OBJECT *tree, WORD start, const GRECT *clip, AESGLOBAL *global,
                           VDI_SURFACE *target)
{
    (void)tree; (void)start; (void)clip; (void)global; (void)target;
    __builtin_trap();
}
#endif
WORD aes_objc_draw_window(OBJECT *tree, const GRECT *border, AESGLOBAL *global,
                          VDI_SURFACE *target)
{
    (void)tree; (void)border; (void)global; (void)target;
    __builtin_trap();
}
#endif
