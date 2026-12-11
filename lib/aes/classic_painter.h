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
    BOOL interrupted;
} AES_CLASSIC_TREES;
AES_CLASSIC_TREES *aes_classic_trees(AESGLOBAL *global);
BOOL aes_classic_draw_begin(AESGLOBAL *global, const GRECT *clip, WORD x, WORD y, AES_WINDOW_SCOPE *scope);
void aes_classic_trees_reset(AESGLOBAL *global);
BOOL aes_classic_menu_registered(AESGLOBAL *global);
typedef BOOL (*aes_classic_menu_change)(void *context, const GRECT *clip);
BOOL aes_classic_menu_repaint(AESGLOBAL *global, WORD item, aes_classic_menu_change change, void *context);
typedef BOOL (*aes_menu_source)(void *context, WORD index, OBJECT *object);
WORD aes_menu_bar_from(WORD count, AESGLOBAL *global, aes_menu_source read,
                       void *context, BOOL *installed);
void *aes_classic_desk_item(AESGLOBAL *global, WORD index, OBJECT *object);
void aes_classic_desk_release(void *item);
BOOL aes_classic_menu_read(AESGLOBAL *global, WORD index, OBJECT *object);
WORD aes_classic_menu_index(AESGLOBAL *global, void *entries, WORD capacity);
WORD aes_classic_menu_admit(AESGLOBAL *global, UBYTE *scratch, ULONG bytes);
BOOL aes_classic_menu_offset(AESGLOBAL *global, WORD index, WORD *x, WORD *y);
WORD aes_classic_menu_find(AESGLOBAL *global, WORD root, WORD depth, WORD x, WORD y);
BOOL aes_classic_menu_state(AESGLOBAL *global, WORD index, UWORD state, const GRECT *clip);
WORD aes_classic_menu_draw(AESGLOBAL *global, WORD start, WORD depth, const GRECT *clip);
BOOL aes_classic_menu_width(AESGLOBAL *global, WORD width);
uint32_t aes_classic_menu_address(AESGLOBAL *global);
uint32_t aes_classic_desktop_address(AESGLOBAL *global);
BOOL aes_classic_desktop_contains(AESGLOBAL *global, uint32_t tree, WORD object, WORD root);
WORD aes_classic_desktop_draw(AESGLOBAL *global, struct vdi_surface *target,
                              WORD root, const GRECT *clip);
void *aes_temporary_alloc(LONG bytes, AESGLOBAL *global);
WORD aes_resource_discard(void *memory);
#endif
typedef BOOL (*aes_popup_source)(void *context, WORD index, OBJECT *object);
WORD aes_menu_popup_from(MENU *menu, WORD x, WORD y, MENU *result, AESGLOBAL *global,
                         aes_popup_source load, void *context);
typedef void (*aes_classic_paint)(struct painter *painter, void *argument);
LONG aes_paint_begin(AESGLOBAL *global, struct vdi_surface *surface, WORD x, WORD y);
BOOL aes_paint_end(AESGLOBAL *global, LONG token);
WORD aes_render_classic(AESGLOBAL *global, const GRECT *clip, uint32_t tree, WORD start,
                        aes_classic_paint paint, void *argument);
WORD aes_edit_classic(OBJECT *operand, WORD key, WORD *cursor, WORD kind,
                      uint32_t tree, WORD start, AESGLOBAL *global);
WORD aes_change_classic(OBJECT *operand, const GRECT *clip, const GRECT *origin, WORD state,
                        uint32_t tree, WORD start, AESGLOBAL *global);
BOOL aes_classic_paint_object(struct painter *painter, OBJECT *object, LONG x, LONG y);
void *aes_render_alloc(struct painter *painter, LONG bytes);
WORD aes_render_free(void *memory);
void aes_classic_paint_fail(struct painter *painter);
#ifdef __cplusplus
}
#endif
#endif
