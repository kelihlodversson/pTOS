/* Caller-local desktop tree, region iterator and compatibility buffer. */
#ifndef LIBAES_DESKTOP_H
#define LIBAES_DESKTOP_H
#include "libaes.h"
#include "vdi_binding.h"
BOOL aes_desktop_registered(AESGLOBAL *global);
void aes_desktop_reset(AESGLOBAL *global);
WORD aes_desktop_set(OBJECT *tree, WORD root, AESGLOBAL *global);
#if !defined(__m68k__)
VDI_SURFACE *aes_desktop_classic_target(AESGLOBAL *global, uint32_t tree, WORD start);
WORD aes_desktop_set_classic(void *classic, WORD root, AESGLOBAL *global);
#endif
WORD aes_desktop_get(OBJECT **tree, WORD *root, AESGLOBAL *global);
BOOL aes_desktop_geometry(GRECT *rect, BOOL work, AESGLOBAL *global);
WORD aes_desktop_region(BOOL first, GRECT *rect, AESGLOBAL *global);
LONG aes_desktop_dispatch(AESGLOBAL *global);
VDI_SURFACE *aes_desktop_target(AESGLOBAL *global, OBJECT *tree, WORD object);
BOOL aes_desktop_detach_surface(AESGLOBAL *global);
WORD aes_objc_draw_surface(OBJECT *tree, WORD start, const GRECT *clip, AESGLOBAL *global,
                           VDI_SURFACE *target);
WORD aes_objc_draw_window(OBJECT *tree, const GRECT *viewport, AESGLOBAL *global,
                          VDI_SURFACE *target);
void *aes_screen_buffer(LONG *bytes, AESGLOBAL *global);
#endif
