/* Native caller-owned resource relocation, separate from disk decoding. */
#ifndef GEMRCFIX_H
#define GEMRCFIX_H
#include "portab.h"
#include "rsdefs.h"
#include "obdefs.h"
/* source stays unchanged. staged has the same size/layout, and receives
 * relocated pointers into source. Caller commits only after all checks pass. */
/* roles supplies rsh_rssize bytes of temporary range-classification space. */
#ifdef __cplusplus
extern "C" {
#endif
BOOL rs_rcfix_native(const RSHDR *source, RSHDR *staged, UBYTE *roles,
                     CICONBLK *const *colours, LONG ncolours);
#if !defined(__m68k__)
/* The caller provides disjoint original, staged and roles buffers. The staged
 * bytes initially match the original, and are committed only after success. */
BOOL rs_rcfix_classic(const UBYTE *source, UBYTE *staged, UBYTE *roles, size_t capacity,
                     uint32_t address, const uint32_t *colours, LONG ncolours);
#endif
#ifdef __cplusplus
}
#endif
#endif
