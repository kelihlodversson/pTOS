/* Private packed raster target shared by the screen and compatibility drivers. */
#ifndef PTOS_VDI_RASTER_H
#define PTOS_VDI_RASTER_H
#include "libvdi_surface.h"

struct vdi_surface {
    unsigned char *pixels;
    unsigned long stride, bytes;
    uint32_t format;
    int16_t width, height, x, y;
};
struct screen {
    VDI_SURFACE target;
    short width, height, line_pen, fill_pen, text_pen, clip[4], mode;
    unsigned char owned, locked;
};
int vdi_target_map(VDI_SURFACE *target, int fd, int16_t x, int16_t y,
                   unsigned long max_stride);
void vdi_target_unmap(const VDI_SURFACE *target);
int vdi_screen_draw(void *state, VDIPB *pb, const VDI_SURFACE *target,
                    const int16_t clip[4]);
int vdi_raster_blit(const struct screen *w, VDIPB *pb);
extern const uint32_t vdi_pens[16];
void vdi_raster_clip(struct screen *w);
void vdi_raster_plot(struct screen *w, int x, int y, uint32_t rgb, int bit);
uint32_t vdi_raster_read(const struct screen *w, int x, int y);
uint16_t vdi_raster_line(struct screen *w, const short *p, int last, uint16_t pattern);
void vdi_raster_rect(struct screen *w, const short *p, short pen);
#endif
