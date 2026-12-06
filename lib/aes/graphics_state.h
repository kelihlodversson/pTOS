/* Retained workstation and cursor state for one userspace AES context. */
#ifndef LIBAES_GRAPHICS_STATE_H
#define LIBAES_GRAPHICS_STATE_H
#include "libaes.h"
#include "layout.h"
#include "style.h"
#include "vdi_binding.h"
typedef struct {
    WORD handle, wbox, mouse_depth;
    WORD surface_handle;
    VDI_RENDER_CONTEXT *render_context;
    LAYOUT_METRICS metrics;
    MFORM current, previous, saved;
    BOOL cursor_initialized;
    AES_3D_STYLE style;
} AES_GRAPHICS_STATE;
#endif
