/* Native VDI rendering on caller-authorized CDIS surfaces.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_LIBVDI_SURFACE_H
#define PTOS_LIBVDI_SURFACE_H

#include <stdint.h>
#include <mt_gem.h>

typedef struct vdi_surface VDI_SURFACE;
typedef struct vdi_render_context VDI_RENDER_CONTEXT;

#ifdef __cplusplus
extern "C" {
#endif
/* Map a CDIS surface owned by the caller. The mapping holds the backing
 * after the descriptor closes. The origin is in logical screen pixels. */
int32_t vdi_surface_map(int fd, int16_t x, int16_t y, VDI_SURFACE **result);
void vdi_surface_unmap(VDI_SURFACE *surface);
/* Preserve the overlap when a viewport moves within a window. The
 * displacement is the new backing's origin relative to the old one. */
void vdi_surface_copy_overlap(VDI_SURFACE *dst, const VDI_SURFACE *src, int16_t dx, int16_t dy);

/* Open a physical screen workstation (opcode 1, device 1) on this surface.
 * As with v_opnwk, control[6] receives zero on failure. Subsequent vdi()
 * calls use this target and an optional immutable inclusive screen clip.
 * The workstation and its virtual children retain their own mapping
 * references until closed. Their reported size is the logical display.
 * Without a packed display, a surface at (0,0) supplies the size. */
void vdi_open_surface(VDIPB *pb, VDI_SURFACE *surface, const int16_t clip[4]);

/* A redraw owner creates a context and opens a screen workstation on it.
 * Virtual children keep the same context. Each independent redraw owner
 * uses a separate context. Draws borrow the current scope for one call. */
VDI_RENDER_CONTEXT *vdi_context_create(void);
void vdi_context_release(VDI_RENDER_CONTEXT *context);
void vdi_open_context(VDIPB *pb, VDI_RENDER_CONTEXT *context);

/* Select a surface at the given screen position for a nested update. The
 * optional inclusive clip is copied. A positive token must be used to end
 * the matching scope. The scope retains the mapping until it is ended. */
int32_t vdi_context_begin(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface,
                          int16_t x, int16_t y, const int16_t clip[4]);
int32_t vdi_context_end(VDI_RENDER_CONTEXT *context, int32_t token);
/* Invalidate redraws that refer to detached or repositioned backing.
 * Their tokens still end in stack order. */
void vdi_context_revoke_surface(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface);
void vdi_context_reset(VDI_RENDER_CONTEXT *context);

/* Ordinary VDI dispatch under an unambiguous ELF symbol. Callers wrapping
 * a legacy vdi symbol can use this entry during their migration. */
void vdi_dispatch(VDIPB *pb);

/* Draw with a screen workstation's attributes and clip, intersected with
 * an optional inclusive redraw rectangle. The caller retains the mapped
 * surface through the call. The target does not become workstation state. */
int32_t vdi_draw_surface(VDIPB *pb, const VDI_SURFACE *surface,
                         const int16_t clip[4]);
/* Draw with the supplied workstation into the current context scope. */
int32_t vdi_draw_context(VDIPB *pb, VDI_RENDER_CONTEXT *context, const int16_t bounds[4]);
#ifdef __cplusplus
}
#endif
#endif
