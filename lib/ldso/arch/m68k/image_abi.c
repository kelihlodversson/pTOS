/* Initial m68k ELF image admission policy (#694). */
#include "image.h"

/* The SDK can mark either userspace C ABI as classic m68k. The fastcall
 * bit describes calls between the program and its libraries. Both use the
 * same kernel entry and ELF startup stack. */
#define EF_M68K_M68000   0x01000000
#define EF_M68K_FASTCALL 0x00002000
const DL_IMAGE_ABI dl_image_abi = { 4, 2, 4096, 0x0e000000, 0,
                                    EF_M68K_M68000 | EF_M68K_FASTCALL };
