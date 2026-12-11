/* Private bridge to the native painter for decoded classic objects. */
#ifndef LIBAES_CLASSIC_PAINTER_H
#define LIBAES_CLASSIC_PAINTER_H
#include "libaes.h"
#include "libaes_classic.h"

struct painter;
struct vdi_surface;

#ifdef __cplusplus
extern "C" {
#endif
#if !defined(__m68k__)
typedef struct {
    void *menu, *desktop;
    libaes_classic_userdef userdef;
    void *userdef_context;
} AES_CLASSIC_TREES;
AES_CLASSIC_TREES *aes_classic_trees(AESGLOBAL *global);
const OBJECT *aes_classic_retained_tree(AESGLOBAL *global, WORD opcode);
BOOL aes_end_legacy_redraw(AESGLOBAL *global);
BOOL aes_classic_draw_begin(AESGLOBAL *global, const GRECT *clip);
void aes_classic_trees_reset(AESGLOBAL *global);
BOOL aes_classic_menu_registered(AESGLOBAL *global);
OBJECT *aes_classic_menu_begin(AESGLOBAL *global);
void aes_classic_menu_end(AESGLOBAL *global);
uint32_t aes_classic_menu_address(AESGLOBAL *global);
uint32_t aes_classic_desktop_address(AESGLOBAL *global);
WORD aes_classic_desktop_draw(AESGLOBAL *global, struct vdi_surface *target,
                              WORD root, const GRECT *clip);
void aes_classic_bind_menu(AESGLOBAL *global, OBJECT *tree);
void aes_classic_unbind_tree(AESGLOBAL *global, WORD opcode);
void *aes_temporary_alloc(LONG bytes, AESGLOBAL *global);
WORD aes_resource_discard(void *memory);
BOOL aes_validate_classic_tree(const OBJECT *tree, WORD opcode, const WORD *input, AESGLOBAL *global);
#endif
typedef void (*aes_classic_paint)(struct painter *painter, void *argument);
LONG aes_paint_begin(AESGLOBAL *global, struct vdi_surface *surface, WORD x, WORD y);
BOOL aes_paint_end(AESGLOBAL *global, LONG token);
WORD aes_render_classic(AESGLOBAL *global, const GRECT *clip, aes_classic_paint paint, void *argument);
BOOL aes_classic_paint_object(struct painter *painter, OBJECT *object, LONG x, LONG y);
void *aes_render_alloc(struct painter *painter, LONG bytes);
WORD aes_render_free(void *memory);
void aes_classic_paint_fail(struct painter *painter);
#ifdef __cplusplus
}
#endif
#endif
