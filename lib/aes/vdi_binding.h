/* Ordinary VDI bindings for the shared AES painter. */
#ifndef LIBAES_VDI_BINDING_H
#define LIBAES_VDI_BINDING_H

#include <stdint.h>
#include "cdis.h"

struct vdi_surface;
typedef struct vdi_surface VDI_SURFACE;
typedef struct vdi_render_context VDI_RENDER_CONTEXT;

short aes_vdi_open_context(VDI_RENDER_CONTEXT *context, short device[45], short sizes[12]);
short aes_vdi_open_child(short parent, short device[45], short sizes[12]);
VDI_RENDER_CONTEXT *vdi_context_create(void);
void vdi_context_release(VDI_RENDER_CONTEXT *context);
int32_t vdi_context_begin(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface,
                          int16_t x, int16_t y, const int16_t clip[4]);
int32_t vdi_context_end(VDI_RENDER_CONTEXT *context, int32_t token);
void vdi_context_revoke_surface(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface);
void vdi_context_reset(VDI_RENDER_CONTEXT *context);
int32_t aes_vdi_command(short handle, short opcode, short point_count, short int_count,
                        const short *points, const short *input, short *out, short *outpoints);
int32_t aes_vdi_command_sub(short handle, short opcode, short sub, short point_count,
                            short int_count, const short *points, const short *input,
                            short *out, short *outpoints);
int32_t aes_vdi_draw_text(VDI_RENDER_CONTEXT *context, short handle, short x, short y,
                         const short *text, short count, const short clip[4]);
int32_t aes_vdi_copy_region(short handle, const short points[8], const short clip[4]);
int32_t aes_vdi_surface_create(int16_t width, int16_t height, uint32_t format, int *fd, VDI_SURFACE **surface);
int32_t aes_vdi_prefill(short parent, VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface,
                        short width, short height, short pen, const short keep[4]);
void aes_vdi_surface_unmap(VDI_SURFACE *surface);
void aes_vdi_surface_close(int fd);
void vdi_surface_copy_overlap(VDI_SURFACE *dst, const VDI_SURFACE *src, int16_t dx, int16_t dy);

#endif
