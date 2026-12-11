/* Private bridge to the native painter for decoded classic objects. */
#ifndef LIBAES_CLASSIC_PAINTER_H
#define LIBAES_CLASSIC_PAINTER_H
#include "libaes.h"
#include "libaes_classic.h"

struct painter;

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
BOOL aes_classic_draw_begin(AESGLOBAL *global, const GRECT *clip);
void aes_classic_trees_reset(AESGLOBAL *global);
void *aes_temporary_alloc(LONG bytes, AESGLOBAL *global);
WORD aes_resource_discard(void *memory);
BOOL aes_validate_classic_tree(const OBJECT *tree, WORD opcode, const WORD *input, AESGLOBAL *global);
#endif
typedef void (*aes_classic_paint)(struct painter *painter, void *argument);
WORD aes_render_classic(AESGLOBAL *global, const GRECT *clip, aes_classic_paint paint, void *argument);
BOOL aes_classic_paint_object(struct painter *painter, OBJECT *object, LONG x, LONG y);
void *aes_render_alloc(struct painter *painter, LONG bytes);
WORD aes_render_free(void *memory);
void aes_classic_paint_fail(struct painter *painter);
#ifdef __cplusplus
}
#endif
#endif
