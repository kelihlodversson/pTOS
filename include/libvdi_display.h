/* Native VDI display geometry and default bitmap cell metrics. */
#ifndef PTOS_LIBVDI_DISPLAY_H
#define PTOS_LIBVDI_DISPLAY_H

#include <stdint.h>

typedef struct {
    int16_t width, height;
    int16_t pixel_width, pixel_height;
    int16_t cell_width, cell_height;
    int16_t pens;
} VDI_DISPLAY_METRICS;

#ifdef __cplusplus
extern "C" {
#endif
/* Query the logical screen without opening a workstation or mapping it. */
int32_t vdi_display_metrics(VDI_DISPLAY_METRICS *metrics);
#ifdef __cplusplus
}
#endif

#endif
