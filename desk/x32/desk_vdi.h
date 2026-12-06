#ifndef DESK_NATIVE_VDI_H
#define DESK_NATIVE_VDI_H
#include <stdint.h>

int32_t desk_native_vdi(short *control, const short *input, const short *points,
                        short *output, short *outpoints);
#endif
