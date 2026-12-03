/* Supervisor low memory shared by every m68k process root. Linker and MMU
 * must agree on the first private page. Keep this usable from emutos.ld. */
#ifndef M68K_LOWMEM_H
#define M68K_LOWMEM_H
#define M68K_LOW_KERNEL_LIMIT 0x6000
#endif
