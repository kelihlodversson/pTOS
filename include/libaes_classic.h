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
/* Release shared userspace state after the owning native PROCESS has exited.
 * The kernel has already released its endpoint and descriptors. */
int16_t mt_appl_abandon_68k(AESGLOBAL *host_global);
/* Return the next private descriptor above the cursor, or a negative error. */
int32_t mt_appl_private_fd_68k(AESGLOBAL *host_global, int32_t after);
int16_t mt_evnt_prepare_68k(AESGLOBAL *host_global);

/* Validate a readable guest span and return its identity-mapped address.
 * Returning NULL rejects the access. The caller keeps the mapping alive
 * until the operation returns. */
typedef const void *(*libaes_classic_read)(void *context, uint32_t address,
                                          uint32_t length);

/* Invoke the emulated routine with an encoded 30-byte classic PARMBLK.
 * Set interrupted when the guest has exited or faulted during the callback. */
typedef int16_t (*libaes_classic_userdef)(void *context, uint32_t routine,
                                          const void *parmblock, int16_t state,
                                          int16_t *interrupted);
void mt_userdef_68k(libaes_classic_userdef routine, void *context, AESGLOBAL *global);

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

/* Run a native modal form, edit, or form input operation on a classic tree. */
int16_t mt_objc_form_68k(uint32_t tree, uint16_t opcode,
                         const int16_t *input, int16_t *output, AESGLOBAL *global,
                         libaes_classic_read read_span,
                         libaes_classic_write write_span, void *context);

/* Register a caller-owned classic menu bar or desktop until it is replaced. */
int16_t mt_tree_install_68k(uint32_t tree, uint16_t opcode, int16_t value,
                             AESGLOBAL *global, libaes_classic_read read_span,
                             libaes_classic_write write_span, void *context);
uint32_t mt_tree_address_68k(uint16_t opcode, const OBJECT *objects, AESGLOBAL *global);
int16_t mt_menu_item_68k(uint32_t tree, uint16_t opcode, int16_t item,
                           int16_t value, uint32_t text, AESGLOBAL *global,
                           libaes_classic_read read_span,
                           libaes_classic_write write_span, void *context);

int16_t mt_menu_popup_68k(uint32_t tree, const int16_t *menu, const int16_t *position,
                            int16_t *selection, AESGLOBAL *global,
                            libaes_classic_read read_span,
                            libaes_classic_write write_span, void *context);

/* Prepare a classic resource in staging storage. Original,
 * staging and the byte-per-byte roles buffer must be disjoint. */
int16_t mt_rsrc_fix_68k(const void *source, void *staged, uint8_t *roles,
                        uint32_t length, uint32_t base, const libaes_classic_metrics *metrics);

/* Look up an entry in an already relocated classic image. With slot_only,
 * return only an address of an assignable pointer slot. */
int16_t mt_rsrc_addr_68k(const void *source, uint32_t length, uint32_t base,
                         int16_t type, int16_t index, uint32_t *value, int16_t slot_only);
#endif

#ifdef __cplusplus
}
#endif
#endif
