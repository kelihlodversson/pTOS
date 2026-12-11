/* Shared disk parser access for classic packed colour icon relocation. */
#ifndef PTOS_RSC_CLASSIC_CICONS_H
#define PTOS_RSC_CLASSIC_CICONS_H
#include "portab.h"
#define DISK_CICON_TEXT_SIZE 12
#ifdef __cplusplus
extern "C" {
#endif
BOOL aes_classic_packed_cicons(const UBYTE *source, UBYTE *out, ULONG length,
                              ULONG base, const UBYTE **table, LONG *count);
#ifdef __cplusplus
}
#endif
#endif
