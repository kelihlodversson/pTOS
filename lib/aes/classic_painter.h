/* Private bridge to the native painter for decoded classic objects. */
#ifndef LIBAES_CLASSIC_PAINTER_H
#define LIBAES_CLASSIC_PAINTER_H
#include "libaes.h"

struct painter;

#ifdef __cplusplus
extern "C" {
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
