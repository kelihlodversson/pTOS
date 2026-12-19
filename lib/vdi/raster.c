/* Packed raster primitives shared by the native VDI and Line-A drivers. */
#include "raster.h"
#include "vdi_colmap.h"
#include "vdi_palette.h"
#include "vdi_geometry.h"
#include "cdisbind.h"
#include "gemerror.h"
#include "runtime.h"
#include "rootfs.h"
#include "../../include/mman.h"
#include <mint/osbind.h>

static uint32_t default_pixel(unsigned int index)
{
    uint32_t rgb = default_prgb_palette[index];
    return ((rgb & 255) << 16) | (rgb & 0x00ff00U) | (rgb >> 16);
}

void vdi_surface_copy_overlap(VDI_SURFACE *dst, const VDI_SURFACE *src, int16_t dx, int16_t dy)
{
    int sx = dx > 0 ? dx : 0, sy = dy > 0 ? dy : 0;
    int tx = dx < 0 ? -dx : 0, ty = dy < 0 ? -dy : 0;
    int width, height, row;

    if (!dst || !src || dst == src || dst->format != src->format) return;
    width = src->width - sx;
    height = src->height - sy;
    if (width > dst->width - tx) width = dst->width - tx;
    if (height > dst->height - ty) height = dst->height - ty;
    if (width <= 0) return;
    for (row = 0; row < height; ++row)
        __builtin_memmove(dst->pixels + (ty + row) * dst->stride + tx * 4,
                          src->pixels + (sy + row) * src->stride + sx * 4,
                          width * 4);
}

static void pixel_components(uint32_t pixel, short rgb[3])
{
    int i;
    for (i = 0; i < 3; i++)
        rgb[i] = (((pixel >> (16 - i * 8)) & 255) * 1000 + 127) / 255;
}

/* XaAES PA01 files contain 256 big-endian RGB triples in VDI pen order. */
static void system_palette_load(struct vdi_palette *palette)
{
    char path[] = "A:\\GEMSYS\\PALETTE.PAL";
    unsigned char data[4 + 256*3*2 + 1], *p;
    long drive = ROOTFS_DRIVE, file, size;
    unsigned int i, pen;
    short rgb[3];

    if (!rootfs_visible(Dsetdrv(-1)))
        drive = dl_syscall(0x154, 11, 0x446, 0, 0, 0, 0);
    if (drive < 0 || drive >= 26) return;
    path[0] += drive;
    file = Fopen(path, 0x20a0);
    if (file < 0) return;
    size = Fread(file, sizeof(data), data);
    if (Fclose(file) != 0 || size != (long)sizeof(data)-1 ||
        __builtin_memcmp(data, "PA01", 4) != 0) return;

    /* Reject the whole file if any component is outside the VDI range. */
    for (p = data+4; p < data+size; p += 2)
        if (((unsigned int)p[0] << 8) + p[1] > 1000) return;

    p = data+4;
    for (pen = 0; pen < 256; pen++) {
        for (i = 0; i < 3; i++, p += 2)
            rgb[i] = (p[0] << 8) + p[1];
        vdi_palette_set(palette, pen, rgb);
    }
}

static void default_palette_init(struct vdi_palette *palette)
{
    unsigned int pen;
    for (pen = 0; pen < 256; pen++) {
        palette->pixels[pen] = default_pixel(vdi_palette_index(pen));
        pixel_components(palette->pixels[pen], palette->requested[pen]);
    }
}

static struct {
    unsigned char held, writable;
} palette_lock __attribute__((aligned(2)));

static void lock_palette(void)
{
    /* A 68030 cannot restart TAS on a lazy page. Make the page writable
     * with an ordinary store to the adjacent byte before taking the lock. */
    __atomic_store_n(&palette_lock.writable, 0, __ATOMIC_RELAXED);
    while (__atomic_test_and_set(&palette_lock.held, __ATOMIC_ACQUIRE)) { }
}

void vdi_palette_init(struct vdi_palette *palette)
{
    static struct vdi_palette initial;
    static int ready;

    lock_palette();
    if (ready) {
        __builtin_memcpy(palette, &initial, sizeof(initial));
        __atomic_clear(&palette_lock.held, __ATOMIC_RELEASE);
        return;
    }
    __atomic_clear(&palette_lock.held, __ATOMIC_RELEASE);

    /* The disk read can block. Publish only a complete starting palette,
     * and keep it separate from per-workstation vs_color changes. */
    default_palette_init(palette);
    system_palette_load(palette);
    lock_palette();
    if (ready)
        __builtin_memcpy(palette, &initial, sizeof(initial));
    else {
        __builtin_memcpy(&initial, palette, sizeof(initial));
        ready = 1;
    }
    __atomic_clear(&palette_lock.held, __ATOMIC_RELEASE);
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
                        default_pixel(vdi_palette_index(pen));
}

int vdi_target_map(VDI_SURFACE *target, int fd, int16_t x, int16_t y,
                   unsigned long max_stride)
{
    CDIS_SURFACE surface;
    int64_t address;
    long err;
    long backing;
    if (fd < 0) return EIHNDL;
    backing = Fdup(fd);
    if (backing < 0) return backing;
    err = cdis_call(CDIS_SURFACE_INFO, &surface, sizeof(surface), backing);
    if (err == 0) {
        if ((surface.layout.format != CDIS_XRGB8888_LE && surface.layout.format != CDIS_MASKED_RGB8888_LE &&
             surface.layout.format != CDIS_INVERT_MASK_LE) ||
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

struct mapped_surface {
    VDI_SURFACE target;
    unsigned int references;
};

int32_t vdi_surface_map(int fd, int16_t x, int16_t y, VDI_SURFACE **result)
{
    long address;
    struct mapped_surface *mapping;
    int err;
    if (!result) return EINVAL;
    address = Malloc(sizeof(*mapping));
    if (address <= 0) return ENSMEM;
    mapping = (void *)address;
    err = vdi_target_map(&mapping->target, fd, x, y, UINT32_MAX);
    if (err < 0) {
        Mfree(mapping);
        return err;
    }
    mapping->references = 1;
    *result = &mapping->target;
    return 0;
}

void vdi_surface_retain(VDI_SURFACE *target)
{
    struct mapped_surface *mapping = (void *)target;
    __atomic_add_fetch(&mapping->references, 1, __ATOMIC_RELAXED);
}

void vdi_surface_unmap(VDI_SURFACE *target)
{
    struct mapped_surface *mapping = (void *)target;
    if (mapping && __atomic_sub_fetch(&mapping->references, 1, __ATOMIC_ACQ_REL) == 0) {
        vdi_target_unmap(target);
        Mfree(mapping);
    }
}

static unsigned char *bounded_pixel(const VDI_SURFACE *target, const short bounds[4], int x, int y)
{
    if (!target->pixels || x < bounds[0] || y < bounds[1] || x > bounds[2] || y > bounds[3])
        return 0;
    x -= target->x;
    y -= target->y;
    if (x < 0 || y < 0 || x >= target->width || y >= target->height)
        return 0;
    return target->pixels + y * target->stride + x * 4;
}

static unsigned char *pixel(const struct screen *w, int x, int y)
{
    return bounded_pixel(&w->target,w->clip,x,y);
}

uint32_t vdi_raster_read(const struct screen *w, int x, int y)
{
    const unsigned char *p = pixel(w, x, y);
    if (!p) return 0;
    return (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

short vdi_raster_pixel(const struct screen *w, int x, int y)
{
    /* v_get_pixel ignores vs_clip, but must honour the authorized redraw bounds. */
    const unsigned char *p = bounded_pixel(&w->target,w->limit,x,y);
    uint32_t colour;
    int pen, found = 256;
    int index = 256;
    if (!p || (w->target.format != CDIS_XRGB8888_LE && !p[3])) return -1;
    colour = (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
    for (pen = 0; pen < 256; pen++) {
        if (vdi_raster_pen(w, pen) == colour && vdi_palette_index(pen) < (unsigned int)index) {
            found = pen;
            index = vdi_palette_index(pen);
        }
    }
    return found == 256 ? 0 : found;
}

static void plot(unsigned char *dst, int mode, uint32_t colour, uint32_t background,
                 int bit, uint32_t format)
{
    int masked = format == CDIS_MASKED_RGB8888_LE;
    if (mode == 3) {
        if (format == CDIS_INVERT_MASK_LE) {
            if (bit) dst[3] ^= 0xff;
            return;
        }
        if (bit && (!masked || dst[3])) { dst[0] ^= 255; dst[1] ^= 255; dst[2] ^= 255; }
        return;
    }
    if (mode == 4 ? bit : (!bit && mode == 2)) return;
    if (!bit && mode == 1) colour = background;
    dst[0] = colour; dst[1] = colour >> 8; dst[2] = colour >> 16;
    if (masked || format == CDIS_INVERT_MASK_LE) dst[3] = 0xff;
}

void vdi_raster_plot(struct screen *w, int x, int y, uint32_t colour, int bit)
{
    unsigned char *dst = pixel(w, x, y);
    uint32_t background = 0;
    if (!dst) return;
    if (w->mode == 1 && !bit) background = vdi_raster_pen(w, 0);
    plot(dst, w->mode, colour, background, bit,w->target.format);
}

void vdi_raster_rect(struct screen *w, const short *p, short pen,
                     const uint16_t *pattern, uint16_t mask)
{
    const VDI_SURFACE *target = &w->target;
    uint32_t colour = vdi_raster_pen(w, pen), background = vdi_raster_pen(w, 0);
    int x, y, left = p[0], top = p[1], right = p[2], bottom = p[3];
    if (!target->pixels) return;
    if (left > right) { left = p[2]; right = p[0]; }
    if (top > bottom) { top = p[3]; bottom = p[1]; }
    if (left < w->clip[0]) left = w->clip[0];
    if (top < w->clip[1]) top = w->clip[1];
    if (right > w->clip[2]) right = w->clip[2];
    if (bottom > w->clip[3]) bottom = w->clip[3];
    if (left < target->x) left = target->x;
    if (top < target->y) top = target->y;
    if (right >= target->x + target->width) right = target->x + target->width - 1;
    if (bottom >= target->y + target->height) bottom = target->y + target->height - 1;
    if (left > right) return;
    for (y = top; y <= bottom; y++) {
        unsigned char *dst = target->pixels + (y - target->y) * target->stride +
                             (left - target->x) * 4;
        uint16_t bits = pattern ? pattern[y & mask] : 0xffff;
        for (x = left; x <= right; x++, dst += 4)
            plot(dst, w->mode, colour, background, bits & (0x8000U >> (x & 15)),target->format);
    }
}

/* Scan horizontal runs, then find the connected runs above and below
 * them. Keep visitation separate from the destination so transparent
 * patterns and XOR can traverse pixels they leave unchanged. */
struct contour_span {
    short left, right, y;
};
struct contour_fill {
    struct screen *work;
    unsigned char *visited;
    struct contour_span *spans;
    unsigned long count, capacity;
    int pitch, match;
    uint32_t colour;
};

static int contour_available(const struct contour_fill *fill, int x, int y)
{
    const short *clip = fill->work->clip;
    unsigned int column = x - clip[0];
    const unsigned char *row = fill->visited + (y - clip[1]) * fill->pitch;
    return !(row[column / 8] & (1U << (column % 8))) &&
           (vdi_raster_read(fill->work, x, y) == fill->colour) == fill->match;
}

static int contour_run(struct contour_fill *fill, int x, int y, int *end)
{
    const short *clip = fill->work->clip;
    int left = x, right = x;
    unsigned char *row = fill->visited + (y - clip[1]) * fill->pitch;
    if (fill->count == fill->capacity) {
        struct contour_span *grown;
        unsigned long capacity = fill->capacity * 2;
        long address;
        if (capacity > INT32_MAX / sizeof(*grown)) return ENSMEM;
        address = Malloc(capacity * sizeof(*grown));
        if (address <= 0) return ENSMEM;
        grown = (void *)address;
        __builtin_memcpy(grown, fill->spans, fill->count * sizeof(*grown));
        Mfree(fill->spans);
        fill->capacity = capacity;
        fill->spans = grown;
    }
    while (left > clip[0] && contour_available(fill, left-1, y)) left--;
    while (right < clip[2] && contour_available(fill, right+1, y)) right++;
    for (x = left; x <= right; x++) {
        unsigned int column = x - clip[0];
        row[column / 8] |= 1U << (column % 8);
    }
    fill->spans[fill->count++] = (struct contour_span){left, right, y};
    *end = right;
    return E_OK;
}

int vdi_raster_contour(struct screen *w, int x, int y, short pen,
                       const uint16_t *pattern, uint16_t mask, short (*abort_fill)(void))
{
    const short *clip = w->clip;
    struct contour_fill fill;
    unsigned long i, bytes, painted;
    long address;
    int result = E_OK;

    if (!pixel(w, x, y) || pen >= 256) return E_OK;
    fill.work = w;
    fill.match = pen < 0;
    fill.colour = fill.match ? vdi_raster_read(w, x, y) : vdi_raster_pen(w, pen);
    if (!fill.match && vdi_raster_read(w, x, y) == fill.colour) return E_OK;
    fill.pitch = (clip[2] - clip[0] + 8) / 8;
    bytes = (unsigned long)fill.pitch * (clip[3] - clip[1] + 1);
    fill.capacity = 32;
    fill.count = 0;
    address = Malloc(bytes);
    if (address <= 0) return ENSMEM;
    fill.visited = (void *)address;
    address = Malloc(fill.capacity * sizeof(*fill.spans));
    if (address <= 0) {
        Mfree(fill.visited);
        return ENSMEM;
    }
    fill.spans = (void *)address;
    __builtin_memset(fill.visited, 0, bytes);
    result = contour_run(&fill, x, y, &x);
    for (i = 0; i < fill.count && result == E_OK; i++) {
        struct contour_span span = fill.spans[i];
        int offset;
        if (abort_fill && abort_fill()) break;
        for (offset = -1; offset <= 1; offset += 2) {
            y = span.y + offset;
            if (y < clip[1] || y > clip[3]) continue;
            for (x = span.left; x <= span.right; x++) {
                if (!contour_available(&fill, x, y)) continue;
                result = contour_run(&fill, x, y, &x);
                if (result != E_OK) break;
            }
            if (result != E_OK) break;
        }
    }
    if (result == E_OK) for (painted = 0; painted < i; painted++) {
        const struct contour_span *span = &fill.spans[painted];
        short bounds[4] = {span->left, span->y, span->right, span->y};
        vdi_raster_rect(w, bounds, w->fill_pen, pattern, mask);
    }
    Mfree(fill.spans);
    Mfree(fill.visited);
    return result;
}

uint16_t vdi_raster_line(struct screen *w, const short *p, int last,
                         uint16_t pattern, short pen)
{
    int x = p[0], y = p[1], endx = p[2], endy = p[3];
    int sx = endx > x ? 1 : -1, sy = endy > y ? 1 : -1;
    int dx = (endx - x) * sx, dy = (y - endy) * sy;
    int error = dx + dy;
    uint32_t colour = vdi_raster_pen(w, pen);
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


void vdi_raster_polygon_row(struct screen *w, const short *p, int count, int y,
                            const uint16_t *pattern, uint16_t mask)
{
    short crossings[256], edge[4];
    int i, j, n = 0;
    if (count < 3 || count > 256 || y < w->clip[1] || y > w->clip[3]) return;
    for (i = 0, j = count - 1; i < count; j = i++) {
        if (vdi_scanline_crossing(p[2*j], p[2*j+1], p[2*i], p[2*i+1], y,
                                  &crossings[n])) n++;
    }
    vdi_sort_crossings(crossings, n);
    edge[1] = edge[3] = y;
    for (i = 1; i < n; i += 2) {
        edge[0] = crossings[i-1]; edge[2] = crossings[i];
        vdi_raster_rect(w, edge, w->fill_pen, pattern, mask);
    }
}

static void fill_perimeter(struct screen *w, const short *p, int count)
{
    short edge[4];
    int i, j;
    for (i = 0, j = count - 1; i < count; j = i++) {
        edge[0] = p[2*j]; edge[1] = p[2*j+1];
        edge[2] = p[2*i]; edge[3] = p[2*i+1];
        vdi_raster_line(w, edge, 0, 0xffff, w->fill_pen);
    }
}

void vdi_raster_bar(struct screen *w, const short *p, const uint16_t *pattern, uint16_t mask)
{
    /* A GEM bar fills both endpoint rows even with its perimeter disabled.
     * A hollow interior is erased only in replace mode. */
    if (w->fill_style || w->mode == 1)
        vdi_raster_rect(w, p, w->fill_pen, pattern, mask);
    if (w->fill_perimeter) {
        const short corners[] = {p[0], p[1], p[2], p[1], p[2], p[3], p[0], p[3]};
        fill_perimeter(w, corners, 4);
    }
}

void vdi_raster_polygon(struct screen *w, const short *p, int count,
                        const uint16_t *pattern, uint16_t mask)
{
    int top, bottom, y, i;
    if (count < 3 || count > 256) return;
    if (w->fill_style || w->mode == 1) {
        top = bottom = p[1];
        for (i = 1; i < count; i++) {
            y = p[2*i+1];
            if (y < top) top = y;
            if (y > bottom) bottom = y;
        }
        if (top < w->clip[1]) top = w->clip[1] - 1;
        if (bottom > w->clip[3]) bottom = w->clip[3];
        for (y = bottom; y > top; y--)
            vdi_raster_polygon_row(w, p, count, y, pattern, mask);
    }
    if (w->fill_perimeter) fill_perimeter(w, p, count);
}
