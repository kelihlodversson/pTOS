/* Host integration for classic big-endian GEM data. GPL-2.0-or-later. */
#ifndef PTOS_LIBAES_CLASSIC_H
#define PTOS_LIBAES_CLASSIC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if !defined(__m68k__)
/* Validate a readable guest span and return its identity-mapped address.
 * Returning NULL rejects the access. The caller keeps the mapping alive
 * until the operation returns. */
typedef const void *(*libaes_classic_read)(void *context, uint32_t address,
                                          uint32_t length);

/* Coordinates are host-endian. Failure leaves both outputs untouched. */
int16_t mt_objc_offset_68k(uint32_t tree, int16_t object, int16_t *x, int16_t *y,
                          libaes_classic_read read_span, void *context);
typedef void *(*libaes_classic_write)(void *context, uint32_t address,
                                      uint32_t length);

/* The caller supplies the input and output words for the AES opcode.
 * Return 1 when a GEM result was written, or 0 on invalid input. */
int16_t mt_objc_tree_68k(uint32_t tree, uint16_t opcode, const int16_t *input,
                         int16_t *output, libaes_classic_read read_span,
                         libaes_classic_write write_span, void *context);
typedef struct {
    int16_t width, height, cell_width, cell_height;
} libaes_classic_metrics;

/* index is zero for FORM_CENTER; output has five words for FORM_CENTER
 * and one word for RSRC_OBFIX. */
int16_t mt_objc_layout_68k(uint32_t tree, uint16_t opcode, int16_t index,
                           int16_t *output, const libaes_classic_metrics *metrics,
                           libaes_classic_read read_span,
                           libaes_classic_write write_span, void *context);
#endif

#ifdef __cplusplus
}
#endif
#endif
