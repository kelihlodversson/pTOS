/* Native VDI rendering on caller-authorized CDIS surfaces.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_LIBVDI_SURFACE_H
#define PTOS_LIBVDI_SURFACE_H

#include <stdint.h>
#include <mt_gem.h>

typedef struct vdi_surface VDI_SURFACE;

#ifdef __cplusplus
extern "C" {
#endif
/* Map a CDIS surface owned by the caller. The mapping holds the backing
 * after the descriptor closes. The origin is in logical screen pixels. */
int32_t vdi_surface_map(int fd, int16_t x, int16_t y, VDI_SURFACE **result);
void vdi_surface_unmap(VDI_SURFACE *surface);

/* Open a physical screen workstation (opcode 1, device 1) on this surface.
 * As with v_opnwk, control[6] receives zero on failure. Subsequent vdi()
 * calls use this target and an optional immutable inclusive screen clip.
 * The workstation and its virtual children retain their own mapping
 * references until closed. Their reported size is the logical display. */
void vdi_open_surface(VDIPB *pb, VDI_SURFACE *surface, const int16_t clip[4]);

/* Ordinary VDI dispatch under an unambiguous ELF symbol. Callers wrapping
 * a legacy vdi symbol can use this entry during their migration. */
void vdi_dispatch(VDIPB *pb);

/* Draw with a screen workstation's attributes and clip, intersected with
 * an optional inclusive redraw rectangle. The caller retains the mapped
 * surface through the call. The target does not become workstation state. */
int32_t vdi_draw_surface(VDIPB *pb, const VDI_SURFACE *surface,
                         const int16_t clip[4]);
#ifdef __cplusplus
}
#endif
#endif
