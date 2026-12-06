/* Private packed raster target shared by the screen and compatibility drivers. */
#ifndef PTOS_VDI_RASTER_H
#define PTOS_VDI_RASTER_H
#include <stdint.h>
struct screen {
    unsigned char *pixels;
    unsigned long stride;
    short width, height, line_pen, fill_pen, text_pen, clip[4], mode;
    unsigned char owned, locked;
};
extern const uint32_t vdi_pens[16];
void vdi_raster_clip(struct screen *w);
void vdi_raster_plot(struct screen *w, int x, int y, uint32_t rgb, int bit);
uint32_t vdi_raster_read(const struct screen *w, int x, int y);
uint16_t vdi_raster_line(struct screen *w, const short *p, int last, uint16_t pattern);
void vdi_raster_rect(struct screen *w, const short *p, short pen);
#endif
