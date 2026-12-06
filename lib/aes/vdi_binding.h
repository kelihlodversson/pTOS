/* Ordinary VDI bindings for the shared AES painter. */
#ifndef LIBAES_VDI_BINDING_H
#define LIBAES_VDI_BINDING_H

#include <stdint.h>

struct vdi_surface;
typedef struct vdi_surface VDI_SURFACE;

short aes_vdi_open(VDI_SURFACE *surface, short device[45], short sizes[12]);
void aes_vdi_command(short handle, short opcode, short point_count, short int_count,
                     const short *points, const short *input, short *out, short *outpoints);
int32_t aes_vdi_surface_create(int16_t width, int16_t height, int *fd, VDI_SURFACE **surface);
void aes_vdi_surface_unmap(VDI_SURFACE *surface);
void aes_vdi_surface_close(int fd);

#endif
