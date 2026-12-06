/* Private native m68k adapter ABI shared with OrthoTOS. */
#ifndef PTOS_VDI_LINEA_H
#define PTOS_VDI_LINEA_H
#include <stdint.h>
struct vdi_linea_regs {
    uint32_t d0, d1, d2, a0, a1, a2;
};
typedef void (*vdi_linea_fn)(void **instance, int fd, unsigned int instruction,
                            struct vdi_linea_regs *regs, const void *entries);
void vdi_linea(void **instance, int fd, unsigned int instruction,
               struct vdi_linea_regs *regs, const void *entries);
#endif
