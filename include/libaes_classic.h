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

/* The classic dispatcher owns a zero-initialized, native AESGLOBAL for each
 * PRG image. Only the public scalar fields are copied into classic AESGLOBAL. */
int16_t mt_appl_init_68k(AESGLOBAL *host_global, const AES_PRG_LAUNCH *launch);
/* Release shared userspace state after the owning native PROCESS has exited.
 * The kernel has already released its endpoint and descriptors. */
int16_t mt_appl_abandon_68k(AESGLOBAL *host_global);
/* Return the next private descriptor above the cursor, or a negative error. */
int32_t mt_appl_private_fd_68k(AESGLOBAL *host_global, int32_t after);
int16_t mt_evnt_prepare_68k(AESGLOBAL *host_global);

/* Half-open ranges of identity-mapped, readable and writable guest RAM.
 * The caller keeps RAM mapped for the lifetime of the operation, or until a
 * retained tree is removed. Transient ranges are for synchronous operations
 * such as AES calls made from USERDEF, and are not retained with trees. */
typedef struct {
    uint32_t start, end;
} libaes_classic_span;

typedef struct {
    libaes_classic_span ram[2];
    libaes_classic_span transient[4];
#if defined(__m68k__)
    /* Native PRGs use process mappings instead of a fixed guest arena. */
    int (*access)(uint32_t address, uint32_t length, int write);
#endif
} libaes_classic_memory;

/* Called by adapters providing the full FSLX envelope and callback ABI. */
void mt_fslx_enable_68k(AESGLOBAL *host_global);

/* Reserve a distinct, even-addressed scratch span in guest memory for
 * each active dispatch with a filter. libaes writes the classic payloads.
 * The synchronous executor only calls routine(path,name,xattr) and sets
 * interrupted on guest exit or fault. No argument survives that call. */
#define LIBAES_FSLX_SCRATCH 1842u
typedef int16_t (*libaes_classic_filter)(void *context, uint32_t routine,
    uint32_t path, uint32_t name, uint32_t xattr, int16_t *interrupted);
int16_t mt_fslx_68k_direct(uint16_t opcode, const int16_t *in, int16_t *out,
    const uint32_t *addresses, uint32_t *results, AESGLOBAL *global,
    const libaes_classic_memory *memory, libaes_classic_span scratch,
    libaes_classic_filter filter, void *context);

/* FNTS display receives the 24 encoded argument bytes on the guest stack. */
#define LIBAES_FNTS_ARGS 24u
#define LIBAES_FNTS_SCRATCH 160u
typedef int16_t (*libaes_classic_font_display)(void *context, uint32_t routine, uint32_t args);
void mt_fnts_enable_68k(AESGLOBAL *host_global);
int16_t mt_fnts_68k_direct(uint16_t opcode, const int16_t *in, int16_t *out,
    const uint32_t *addresses, uint32_t *results, AESGLOBAL *global,
    const libaes_classic_memory *memory, libaes_classic_span scratch,
    libaes_classic_font_display display, void *context);

/* Invoke the emulated routine with an encoded 30-byte classic PARMBLK.
 * Set interrupted when the guest has exited or faulted during the callback. */
typedef int16_t (*libaes_classic_userdef)(void *context, uint32_t routine,
                                          const void *parmblock, int16_t state,
                                          int16_t *interrupted);
void mt_userdef_68k(libaes_classic_userdef routine, void *context, AESGLOBAL *global);

/* Coordinates are host-endian. Failure leaves both outputs untouched. */
int16_t mt_objc_offset_68k_direct(uint32_t tree, int16_t object, int16_t *x, int16_t *y,
                                 const libaes_classic_memory *memory);

/* The caller supplies the input and output words for the AES opcode.
 * Return 1 when a GEM result was written, or 0 on invalid input. */
int16_t mt_objc_tree_68k_direct(uint32_t tree, uint16_t opcode, const int16_t *input,
                               int16_t *output, const libaes_classic_memory *memory);
typedef struct {
    int16_t width, height, cell_width, cell_height;
} libaes_classic_metrics;

/* index is zero for FORM_CENTER; output has five words for FORM_CENTER
 * and one word for RSRC_OBFIX. */
int16_t mt_objc_layout_68k_direct(uint32_t tree, uint16_t opcode, int16_t index,
                                 int16_t *output, const libaes_classic_metrics *metrics,
                                 const libaes_classic_memory *memory);
int16_t mt_objc_draw_68k_direct(uint32_t tree, int16_t start, int16_t depth,
                               const GRECT *clip, AESGLOBAL *global,
                               const libaes_classic_memory *memory);

/* Run a native modal form, edit, or form input operation on a classic tree. */
int16_t mt_objc_form_68k_direct(uint32_t tree, uint16_t opcode,
                               const int16_t *input, int16_t *output, AESGLOBAL *global,
                               const libaes_classic_memory *memory);

/* Register a caller-owned classic menu bar or desktop until it is replaced. */
int16_t mt_tree_install_68k_direct(uint32_t tree, uint16_t opcode, int16_t value,
                                  AESGLOBAL *global, const libaes_classic_memory *memory);
uint32_t mt_tree_address_68k(uint16_t opcode, const OBJECT *objects, AESGLOBAL *global);
int16_t mt_menu_item_68k_direct(uint32_t tree, uint16_t opcode, int16_t item,
                               int16_t value, uint32_t text, AESGLOBAL *global,
                               const libaes_classic_memory *memory);

int16_t mt_menu_popup_68k_direct(uint32_t tree, const int16_t *menu, const int16_t *position,
                                int16_t *selection, AESGLOBAL *global,
                                const libaes_classic_memory *memory);

/* Prepare a classic resource in staging storage. Original,
 * staging and the byte-per-byte roles buffer must be disjoint. */
int16_t mt_rsrc_fix_68k(const void *source, void *staged, uint8_t *roles,
                        uint32_t length, uint32_t base, const libaes_classic_metrics *metrics);

/* Look up an entry in an already relocated classic image. With slot_only,
 * return only an address of an assignable pointer slot. */
int16_t mt_rsrc_addr_68k(const void *source, uint32_t length, uint32_t base,
                         int16_t type, int16_t index, uint32_t *value, int16_t slot_only);

#ifdef __cplusplus
}
#endif
#endif
