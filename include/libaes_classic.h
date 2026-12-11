/* Host integration for classic big-endian GEM data. GPL-2.0-or-later. */
#ifndef PTOS_LIBAES_CLASSIC_H
#define PTOS_LIBAES_CLASSIC_H

#include <stdint.h>
#include "aesglobal.h"
#include "aes_prg.h"
#include "obdefs.h"

#ifdef __cplusplus
extern "C" {
#endif

#if !defined(__m68k__)
/* The emulator owns a zero-initialized, native AESGLOBAL for each guest
 * image. Only the public scalar fields are copied into classic AESGLOBAL. */
int16_t mt_appl_init_68k(AESGLOBAL *host_global, const AES_PRG_LAUNCH *launch);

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
int16_t mt_objc_draw_68k(uint32_t tree, int16_t start, int16_t depth,
                          const GRECT *clip, AESGLOBAL *global,
                          libaes_classic_read read_span, void *context);

/* Prepare an ordinary classic resource in staging storage. Original,
 * staging and the byte-per-byte roles buffer must be disjoint. */
int16_t mt_rsrc_fix_68k(const void *source, void *staged, uint8_t *roles,
                        uint16_t length, uint32_t base, const libaes_classic_metrics *metrics);

/* Look up an entry in an already relocated classic image. With slot_only,
 * return only an address of an assignable pointer slot. */
int16_t mt_rsrc_addr_68k(const void *source, uint16_t length, uint32_t base,
                         int16_t type, int16_t index, uint32_t *value, int16_t slot_only);
#endif

#ifdef __cplusplus
}
#endif
#endif
