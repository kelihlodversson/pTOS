/* Packed raster primitives shared by the native VDI and Line-A drivers. */
#include "raster.h"
#include "vdi_colmap.h"
#include "vdi_palette.h"
#include "cdisbind.h"
#include "gemerror.h"
#include "runtime.h"
#include "../../include/mman.h"
#include <mint/osbind.h>

/* Keep the 16-colour Atari Line-A mapping independent of the VDI
 * workstation's 256-colour pen-to-register mapping. */
unsigned int vdi_palette_index(unsigned int pen)
{
    if (pen == 1) return 255;
    if (pen == 255) return 15;
    return pen < 16 ? (unsigned int)vdi_pen_order[pen] : pen;
}

static uint32_t default_pixel(unsigned int index)
{
    uint32_t rgb = default_prgb_palette[index];
    return ((rgb & 255) << 16) | (rgb & 0x00ff00U) | (rgb >> 16);
}

static void pixel_components(uint32_t pixel, short rgb[3])
{
    int i;
    for (i = 0; i < 3; i++)
        rgb[i] = (((pixel >> (16 - i * 8)) & 255) * 1000 + 127) / 255;
}

void vdi_palette_init(struct vdi_palette *palette)
{
    unsigned int pen;
    for (pen = 0; pen < 256; pen++) {
        palette->pixels[pen] = default_pixel(vdi_palette_index(pen));
        pixel_components(palette->pixels[pen], palette->requested[pen]);
    }
}

void vdi_palette_set(struct vdi_palette *palette, unsigned int pen, const short rgb[3])
{
    uint32_t pixel = 0;
    int i;
    for (i = 0; i < 3; i++) {
        short value = rgb[i] < 0 ? 0 : rgb[i] > 1000 ? 1000 : rgb[i];
        palette->requested[pen][i] = value;
        pixel = (pixel << 8) | ((value * 255 + 500) / 1000);
    }
    __atomic_store_n(&palette->pixels[pen], pixel, __ATOMIC_RELAXED);
}

void vdi_palette_get(const struct vdi_palette *palette, unsigned int pen,
                     int actual, short rgb[3])
{
    if (actual)
        pixel_components(palette->pixels[pen], rgb);
    else
        __builtin_memcpy(rgb, palette->requested[pen], sizeof(palette->requested[pen]));
}

uint32_t vdi_raster_pen(const struct screen *w, unsigned int pen)
{
    return w->palette ? __atomic_load_n(&w->palette->pixels[pen], __ATOMIC_RELAXED) :
                        default_pixel(vdi_pen_order[pen]);
}

int vdi_target_map(VDI_SURFACE *target, int fd, int16_t x, int16_t y,
                   unsigned long max_stride)
{
    CDIS_SURFACE surface;
    int64_t address;
    long err;
    long backing;
    if (fd < 0 || fd > INT16_MAX) return EIHNDL;
    backing = Fdup(fd);
    if (backing < 0) return backing;
    err = cdis_call(CDIS_SURFACE_INFO, &surface, sizeof(surface), backing);
    if (err == 0) {
        if (surface.layout.format != CDIS_XRGB8888_LE ||
            surface.layout.width > INT16_MAX || surface.layout.height > INT16_MAX ||
            surface.layout.stride > max_stride) {
            err = EINVAL;
        } else {
            address = dl_syscall(GEMDOS_MMAP, 0, surface.bytes,
                                 PROT_READ | PROT_WRITE, MAP_SHARED | MAP_SCOPED,
                                 backing, 0);
            if (address < 0) {
                err = address;
            } else {
                *target = (VDI_SURFACE){
                    (void *)(uintptr_t)address, surface.layout.stride,
                    surface.bytes, surface.layout.format,
                    surface.layout.width, surface.layout.height, x, y
                };
            }
        }
    }
    Fclose(backing);
    return err;
}

void vdi_target_unmap(const VDI_SURFACE *target)
{
    if (target->bytes)
        dl_syscall(GEMDOS_MUNMAP, (uintptr_t)target->pixels, target->bytes, 0, 0, 0, 0);
}

int32_t vdi_surface_map(int fd, int16_t x, int16_t y, VDI_SURFACE **result)
{
    long address;
    VDI_SURFACE *target;
    int err;
    if (!result) return EINVAL;
    address = Malloc(sizeof(*target));
    if (address <= 0) return ENSMEM;
    target = (void *)address;
    err = vdi_target_map(target, fd, x, y, UINT32_MAX);
    if (err < 0) {
        Mfree(target);
        return err;
    }
    *result = target;
    return 0;
}

void vdi_surface_unmap(VDI_SURFACE *target)
{
    vdi_target_unmap(target);
    Mfree(target);
}

static unsigned char *pixel(const struct screen *w, int x, int y)
{
    const VDI_SURFACE *target = &w->target;
    if (!target->pixels || x < w->clip[0] || y < w->clip[1] ||
        x > w->clip[2] || y > w->clip[3])
        return 0;
    x -= target->x;
    y -= target->y;
    if (x < 0 || y < 0 || x >= target->width || y >= target->height)
        return 0;
    return target->pixels + y * target->stride + x * 4;
}

uint32_t vdi_raster_read(const struct screen *w, int x, int y)
{
    const unsigned char *p = pixel(w, x, y);
    if (!p) return 0;
    return (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

short vdi_raster_pixel(const struct screen *w, int x, int y)
{
    const unsigned char *p = pixel(w, x, y);
    uint32_t colour;
    int pen, found = 256;
    int index = 256;
    if (!p) return -1;
    colour = (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
    for (pen = 0; pen < 256; pen++) {
        if (vdi_raster_pen(w, pen) == colour && vdi_palette_index(pen) < (unsigned int)index) {
            found = pen;
            index = vdi_palette_index(pen);
        }
    }
    return found == 256 ? 0 : found;
}

void vdi_raster_plot(struct screen *w, int x, int y, uint32_t rgb, int bit)
{
    unsigned char *dst = pixel(w, x, y);
    if (!dst) return;
    if (w->mode == 3) {
        if (bit) { dst[0] ^= 255; dst[1] ^= 255; dst[2] ^= 255; }
        return;
    }
    if (w->mode == 4 ? bit : (!bit && w->mode == 2)) return;
    if (!bit && w->mode == 1) rgb = vdi_raster_pen(w, 0);
    dst[0] = rgb; dst[1] = rgb >> 8; dst[2] = rgb >> 16;
}

void vdi_raster_rect(struct screen *w, const short *p, short pen,
                     const uint16_t *pattern, uint16_t mask)
{
    uint32_t colour = vdi_raster_pen(w, pen);
    int x, y, left = p[0], top = p[1], right = p[2], bottom = p[3];
    if (left > right) { left = p[2]; right = p[0]; }
    if (top > bottom) { top = p[3]; bottom = p[1]; }
    if (left < w->clip[0]) left = w->clip[0];
    if (top < w->clip[1]) top = w->clip[1];
    if (right > w->clip[2]) right = w->clip[2];
    if (bottom > w->clip[3]) bottom = w->clip[3];
    for (y = top; y <= bottom; y++) {
        uint16_t bits = pattern ? pattern[y & mask] : 0xffff;
        for (x = left; x <= right; x++)
            vdi_raster_plot(w, x, y, colour, bits & (0x8000U >> (x & 15)));
    }
}

uint16_t vdi_raster_line(struct screen *w, const short *p, int last, uint16_t pattern)
{
    int x = p[0], y = p[1], endx = p[2], endy = p[3];
    int sx = endx > x ? 1 : -1, sy = endy > y ? 1 : -1;
    int dx = (endx - x) * sx, dy = (y - endy) * sy;
    int error = dx + dy;
    uint32_t colour = vdi_raster_pen(w, w->line_pen);
    for (;;) {
        int twice;
        if (x == endx && y == endy) break;
        vdi_raster_plot(w, x, y, colour, pattern & 0x8000);
        pattern = (uint16_t)((pattern << 1) | (pattern >> 15));
        twice = error * 2;
        if (twice >= dy) { error += dy; x += sx; }
        if (twice <= dx) { error += dx; y += sy; }
    }
    if (last) {
        vdi_raster_plot(w, x, y, colour, pattern & 0x8000);
        pattern = (uint16_t)((pattern << 1) | (pattern >> 15));
    }
    return pattern;
}
