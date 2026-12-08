/* An ordinary ELF client of libvdi.so. SPDX-License-Identifier: GPL-2.0-or-later */
#include "libvdi_driver.h"
#include "libvdi_surface.h"
#include "../include/mmapcall.h"
#include "cdisbind.h"
#include "gemerror.h"
#include "portab.h"
#include "fonthdr.h"
#include "test.h"
#include <mint/osbind.h>
#ifdef __x86_64__
#include "pclone.h"
#include "threadcalls.h"
#endif
#ifdef __m68k__
#include <mint/linea.h>
#include "vdi_linea.h"
#endif

#define VDI_CHECK(expr) do { if (!(expr)) { (void)Cconws("libvdi FAIL " #expr "\r\n"); return 1; } } while (0)

extern const Fonthead fnt_st_8x16;
void test_system_font(void);
void test_scalable_fonts(void);
void test_gdos_answer(void);

static short cookie;
static VDIPB *seen;
static void *open_driver(void *parent, VDIPB *pb)
{
    seen = pb;
    return parent ? parent : &cookie;
}
static void draw_driver(void *instance, VDIPB *pb)
{
    if (instance == &cookie) seen = pb;
}
static void close_driver(void *instance)
{
    if (instance == &cookie) cookie++;
}
static const VDI_DRIVER driver = {
    VDI_DRIVER_ABI, sizeof(driver), open_driver, draw_driver, close_driver
};

static void raster_forms(short *control, MFDB *source, MFDB *destination)
{
    __builtin_memcpy(control + 7, &source, sizeof(source));
    __builtin_memcpy(control + 7 + sizeof(source) / sizeof(*control),
                     &destination, sizeof(destination));
}

#ifdef __m68k__
static short abort_seed_fill(void) { return 1; }

static int linea_raster(void)
{
    CDIS_LAYOUT layout = { CDIS_XRGB8888_LE, 5, 3, 20 };
    const short vertices[] = { 0, 0, 0, 2, 4, 2, 4, 0 };
    const short copy_points[] = { 1, 1, 3, 1, 2, 1, 4, 1 };
    const short mono_points[] = { 0, 0, 1, 0, 0, 2, 1, 2 };
    unsigned short mono_data = 0x8000;
    unsigned short letter = 0x8000;
    MFDB screen = {0}, mono = {&mono_data, 2, 1, 1, 0, 1, 0, 0, 0};
    struct vdi_linea_regs regs = {0};
    const unsigned char *pixels;
    __LINEA *table;
    void *state = 0;
    long fd = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    long mapping;

    VDI_CHECK(fd >= 0);
    mapping = sys6(GEMDOS_MMAP, 0, layout.stride * layout.height, PROT_READ, MAP_SHARED, fd, 0);
    VDI_CHECK(mapping > 0);
    pixels = (const unsigned char *)mapping;
    vdi_linea(&state, fd, 0xa000, &regs, 0);
    VDI_CHECK(state && regs.a0 && !Fclose(fd));
    table = (__LINEA *)(uintptr_t)regs.a0;
    __builtin_memcpy(table->_PTSIN, vertices, sizeof(vertices));
    table->_CONTRL[1] = 4;
    table->_Y1 = 1;
    table->_CLIP = 1;
    table->_XMINCL = 1; table->_XMAXCL = 3;
    table->_YMINCL = table->_YMAXCL = 2;
    vdi_linea(&state, -1, 0xa006, &regs, 0);
    VDI_CHECK(pixels[20] == 0 && pixels[24] == 255 && pixels[28] == 255 &&
              pixels[32] == 255 && pixels[36] == 0);
    VDI_CHECK(pixels[4] == 0 && pixels[44] == 0);
    table->_CONTRL[1] = 129;
    vdi_linea(&state, -1, 0xa006, &regs, 0);
    VDI_CHECK((int32_t)regs.d0 == ERANGE);
    table->_INTIN[0] = 3 | 16; /* Packed CPYRASTER ignores the planar pattern flag. */
    __builtin_memcpy(table->_PTSIN, copy_points, sizeof(copy_points));
    raster_forms(table->_CONTRL,&screen,&screen);
    regs.d0 = 0;
    vdi_linea(&state, -1, 0xa00e, &regs, 0);
    VDI_CHECK(regs.d0 == 0 && pixels[36] == 255);
    table->_COPYTRAN = 1;
    table->_INTIN[0] = 2;
    table->_INTIN[1] = 2;
    table->_INTIN[2] = 1;
    __builtin_memcpy(table->_PTSIN, mono_points, sizeof(mono_points));
    raster_forms(table->_CONTRL,&mono,&screen);
    vdi_linea(&state, -1, 0xa00e, &regs, 0);
    VDI_CHECK(regs.d0 == 0 && pixels[40] == 0 && pixels[42] == 255 && pixels[46] == 0);
    table->_XMINCL = 0; table->_XMAXCL = 4;
    table->_INTIN[1] = 42; /* Extended GEM pens apply to Line-A colour expansion. */
    vdi_linea(&state, -1, 0xa00e, &regs, 0);
    VDI_CHECK(regs.d0 == 0 && pixels[40] == 0xaa && pixels[41] == 0 && pixels[42] == 0xff);
    table->_YMINCL = 0; table->_YMAXCL = 0;
    table->_FBASE = (short *)&letter;
    table->_FWIDTH = table->_DELX = 2; table->_DELY = 1;
    table->_TEXTFG = 4; table->_WMODE = 1;
    table->_DESTX = 1; table->_DESTY = 0;
    vdi_linea(&state,-1,0xa008,&regs,0);
    VDI_CHECK(regs.d0 == 0 && table->_DESTX == 3 && pixels[4] == 255 && pixels[8] == 0);
    table->_COLBIT2 = 0; table->_COLBIT1 = 1; table->_WMODE = 0;
    table->_XMINCL = 3;
    table->_PTSIN[0] = 4; table->_PTSIN[1] = 0; table->_INTIN[0] = -1;
    table->_SEEDABORT = abort_seed_fill;
    vdi_linea(&state,-1,0xa00f,&regs,0);
    VDI_CHECK(regs.d0 == 0 && pixels[13] == 0 && pixels[17] == 0);
    table->_SEEDABORT = NULL;
    vdi_linea(&state,-1,0xa00f,&regs,0);
    VDI_CHECK(regs.d0 == 0 && pixels[13] == 255 && pixels[17] == 255 && pixels[33] == 255);
    VDI_CHECK(!sys6(GEMDOS_MUNMAP, mapping, layout.stride * layout.height, 0, 0, 0, 0));
    (void)Cconws("libvdi Line-A polygon, text, fill and raster copies: PASS\r\n");
    return 0;
}
#endif

static int adjacent_bars(short parent)
{
    enum { WIDTH = 8, HEIGHT = 8, STRIDE = 64 };
    unsigned char pixels[HEIGHT * STRIDE] = {0};
    MFDB image = {pixels, WIDTH, HEIGHT, 1, 0, 32, 0, 0, 0};
    MFDB *address = &image;
    short c[15] = {100, 0, 0, 20, 0, 1, parent};
    short in[20] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, WIDTH-1, HEIGHT-1};
    short points[4] = {1, 1, WIDTH-2, HEIGHT-2}, out[45], extents[12];
    VDIPB pb = {c, in, points, out, extents};
    int x, y, perimeter;

    __builtin_memcpy(c+7, &address, sizeof(address));
    VDI_CHECK(vdi_call(&pb) == E_OK && c[6] > 0);
    c[0] = 129; c[1] = 2; c[3] = 1; in[0] = 1;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 104; c[1] = 0; in[0] = 0;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 25;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 11; c[1] = 2; c[3] = 0; c[5] = 1;
    points[0] = 0; points[1] = 1; points[2] = WIDTH-1; points[3] = 3;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    points[0] = WIDTH-1; points[1] = HEIGHT-2; points[2] = 0; points[3] = 4;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    for (y = 0; y < HEIGHT; y++) for (x = 0; x < WIDTH; x++) {
        unsigned char expected = x > 0 && x < WIDTH-1 && y > 0 && y < HEIGHT-1 ? 255 : 0;
        const unsigned char *p = pixels+y*STRIDE+x*4;
        VDI_CHECK(p[0] == expected && p[1] == expected && p[2] == expected);
    }
    c[0] = 23; c[1] = 0; c[3] = 1; in[0] = 0;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 25; in[0] = 1;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 32; in[0] = 4; /* Reverse-transparent hollow bars leave the interior alone. */
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 11; c[1] = 2; c[3] = 0;
    points[0] = 2; points[1] = 2; points[2] = 5; points[3] = 5;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    for (y = 2; y <= 5; y++) for (x = 2; x <= 5; x++) {
        const unsigned char *p = pixels+y*STRIDE+x*4;
        VDI_CHECK(p[0] == 255 && p[1] == 255 && p[2] == 255);
    }
    c[0] = 32; c[1] = 0; c[3] = 1; in[0] = 1;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 104;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 11; c[1] = 2; c[3] = 0;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    for (y = 2; y <= 5; y++) for (x = 2; x <= 5; x++) {
        unsigned char expected = x == 2 || x == 5 || y == 2 || y == 5 ? 0 : 255;
        const unsigned char *p = pixels+y*STRIDE+x*4;
        VDI_CHECK(p[0] == expected && p[1] == expected && p[2] == expected);
    }
    c[0] = 23; c[1] = 0; c[3] = 1; in[0] = 1;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 32; in[0] = 3;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    /* A solid XOR fill toggles every pixel, then the optional outline
     * toggles the boundary once more. A second call restores the pixels. */
    for (perimeter = 0; perimeter <= 1; perimeter++) {
        c[0] = 104; c[1] = 0; c[3] = 1; in[0] = perimeter;
        VDI_CHECK(vdi_call(&pb) == E_OK);
        c[0] = 11; c[1] = 2; c[3] = 0;
        VDI_CHECK(vdi_call(&pb) == E_OK);
        for (y = 2; y <= 5; y++) for (x = 2; x <= 5; x++) {
            int edge = x == 2 || x == 5 || y == 2 || y == 5;
            unsigned char expected = edge && !perimeter ? 255 : 0;
            const unsigned char *p = pixels+y*STRIDE+x*4;
            VDI_CHECK(p[0] == expected && p[1] == expected && p[2] == expected);
        }
        VDI_CHECK(vdi_call(&pb) == E_OK);
        for (y = 2; y <= 5; y++) for (x = 2; x <= 5; x++) {
            unsigned char expected = x == 2 || x == 5 || y == 2 || y == 5 ? 0 : 255;
            const unsigned char *p = pixels+y*STRIDE+x*4;
            VDI_CHECK(p[0] == expected && p[1] == expected && p[2] == expected);
        }
    }
    c[0] = 101; c[1] = 0; c[5] = 1;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    (void)Cconws("libvdi adjacent bars without perimeters: PASS\r\n");
    return 0;
}

static int contour_fill(short parent)
{
    enum { WIDTH = 8, HEIGHT = 8, STRIDE = 64 };
    unsigned char pixels[HEIGHT * STRIDE] = {0};
    MFDB image = {pixels, WIDTH, HEIGHT, 1, 0, 32, 0, 0, 0};
    MFDB *address = &image;
    short c[15] = {100, 0, 0, 20, 0, 1, parent};
    short in[20] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, WIDTH-1, HEIGHT-1};
    short points[4] = {1, 1, WIDTH-1, HEIGHT-1}, out[45], extents[12];
    VDIPB pb = {c, in, points, out, extents};
    int x, y;

    __builtin_memcpy(c+7, &address, sizeof(address));
    VDI_CHECK(vdi_call(&pb) == E_OK && c[6] > 0);
    /* A blue barrier separates two regions. The left contains both black
     * and white pixels, while the clip leaves the first row and column out. */
    for (y = 0; y < HEIGHT; y++) pixels[y*STRIDE+4*4] = 255;
    for (x = 0; x < 3; x++) pixels[STRIDE+4*2+x] = 255;
    c[0] = 129; c[1] = 2; c[3] = 1; in[0] = 1;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 103; c[1] = 1; in[0] = 4;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    for (y = 0; y < HEIGHT; y++) for (x = 0; x < WIDTH; x++) {
        const unsigned char *p = pixels+y*STRIDE+x*4;
        VDI_CHECK(p[2] == (x >= 1 && x < 4 && y >= 1 ? 255 : 0));
        VDI_CHECK(p[0] == (x == 4 ? 255 : 0));
    }
    /* Seed colour mode and XOR must reach every pixel exactly once. */
    c[0] = 32; c[1] = 0; in[0] = 3;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[0] = 103; c[1] = 1; in[0] = -1;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    for (y = 1; y < HEIGHT; y++) for (x = 1; x < 4; x++) {
        const unsigned char *p = pixels+y*STRIDE+x*4;
        VDI_CHECK(p[2] == 0 && p[1] == 255 && p[0] == 255);
    }
    c[0] = 101; c[1] = c[3] = 0;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    (void)Cconws("libvdi contour and seed fill: PASS\r\n");
    return 0;
}

static int mapped_surfaces(VDIPB *pb, short *in, short *p)
{
    CDIS_LAYOUT layout = { CDIS_XRGB8888_LE, 3, 2, 20 };
    VDI_SURFACE *first, *second;
    volatile unsigned char *a, *b;
    unsigned long bytes = layout.height * layout.stride;
    int16_t clip[4] = { 11, 12, 12, 13 };
    MFDB screen = {0};
    uint16_t src_data[2] = { 0xa000, 0x4000 };
    MFDB mono = { src_data, 3, 2, 1, 0, 1, 0, 0, 0 };
    unsigned char readback[128] = {0};
    MFDB image = { readback, 3, 2, 1, 0, 32, 0, 0, 0 };
    short *c = pb->control, original = c[6];
    long fa = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    long fb = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    long addr_a, addr_b;

    VDI_CHECK(fa >= 0 && fb >= 0);
    VDI_CHECK(!vdi_surface_map(fa, 10, 12, &first));
    VDI_CHECK(!vdi_surface_map(fb, 11, 12, &second));
    addr_a = sys6(GEMDOS_MMAP, 0, bytes, PROT_READ, MAP_SHARED, fa, 0);
    addr_b = sys6(GEMDOS_MMAP, 0, bytes, PROT_READ, MAP_SHARED, fb, 0);
    VDI_CHECK(addr_a > 0 && addr_b > 0 && !Fclose(fa) && !Fclose(fb));
    a = (volatile unsigned char *)addr_a;
    b = (volatile unsigned char *)addr_b;

    c[0] = 23; c[3] = 1; in[0] = 1; vdi(pb);
    c[0] = 25; c[3] = 1; in[0] = 2; vdi(pb);
    c[0] = 114; c[1] = 2; c[3] = 0;
    p[0] = 8; p[1] = 10; p[2] = 15; p[3] = 15;
    VDI_CHECK(!vdi_draw_surface(pb, first, clip));
    VDI_CHECK(a[2] == 0 && a[6] == 255 && a[10] == 255 && a[14] == 0);
    VDI_CHECK(a[22] == 0 && a[26] == 255 && b[2] == 0 && b[6] == 0);
    vdi_surface_unmap(first);
    VDI_CHECK(!vdi_draw_surface(pb, second, clip));
    VDI_CHECK(b[2] == 255 && b[6] == 255 && b[10] == 0 && a[2] == 0);
    c[0] = 121; c[1] = 4; c[3] = 3;
    in[0] = 2; in[1] = 4; in[2] = 0;
    p[0] = 0; p[1] = 0; p[2] = 2; p[3] = 1;
    p[4] = 11; p[5] = 12; p[6] = 13; p[7] = 13;
    raster_forms(c, &mono, &screen);
    VDI_CHECK(!vdi_draw_surface(pb, second, clip));
    VDI_CHECK(b[0] == 255 && !b[2] && b[6] == 255 && !b[8]);
    VDI_CHECK(b[22] == 255 && b[24] == 255 && !b[26]);

    c[0] = 109; c[3] = 1; in[0] = 3;
    p[0] = 10; p[1] = 12; p[2] = 12; p[3] = 13;
    p[4] = 0; p[5] = 0; p[6] = 2; p[7] = 1;
    raster_forms(c, &screen, &image);
    VDI_CHECK(!vdi_draw_surface(pb, second, 0));
    VDI_CHECK(!readback[0] && readback[4] == 255 && readback[10] == 255);
    VDI_CHECK(readback[70] == 255 && readback[72] == 255);
    c[0] = 105; c[1] = 1; c[3] = 0; p[0] = 11; p[1] = 12;
    VDI_CHECK(!vdi_draw_surface(pb, second, 0));
    VDI_CHECK(c[4] == 2 && pb->intout[0] == 4 && pb->intout[1] == 4);
    p[0] = 10;
    VDI_CHECK(vdi_draw_surface(pb, second, 0) == EACCDN && !c[4]);
    /* The triangle is in screen coordinates, with its bottom-right corner
     * falling outside the mapped surface. */
    c[0] = 9; c[1] = 3;
    p[0] = 11; p[1] = 12; p[2] = 11; p[3] = 13; p[4] = 14; p[5] = 13;
    VDI_CHECK(!vdi_draw_surface(pb, second, clip));
    VDI_CHECK(!b[20] && b[22] == 255 && b[26] == 255 && !b[30]);
    c[0] = 25; c[3] = 1; in[0] = 4; vdi(pb);
    c[0] = 11; c[3] = 0; c[5] = 5; c[1] = 2;
    p[0] = 12; p[1] = 12; p[2] = p[3] = 1;
    VDI_CHECK(!vdi_draw_surface(pb, second, clip));
    VDI_CHECK(b[4] == 255 && !b[6] && !b[8] && !b[10]);
    c[5] = 0;
    c[0] = 18; c[3] = 1; in[0] = 1; vdi(pb);
    c[0] = 20; c[3] = 1; in[0] = 3; vdi(pb);
    c[0] = 7; c[1] = 1; c[3] = 0; p[0] = 11; p[1] = 13;
    VDI_CHECK(!vdi_draw_surface(pb, second, clip));
    VDI_CHECK(!b[20] && b[21] == 255 && !b[22] && b[24] == 255);
    c[0] = 3;
    VDI_CHECK(!vdi_draw_surface(pb, second, clip));
    VDI_CHECK(b[20] == 255 && b[21] == 255 && b[22] == 255 && !b[30]);

    /* A scoped target intersects the workstation clip as well as the
     * redraw bounds and the physical surface. */
    {
        unsigned char previous[40];
        __builtin_memcpy(previous, (const void *)b, sizeof(previous));
        c[0] = 25; c[3] = 1; in[0] = 2; vdi(pb);
        c[0] = 129; c[1] = 2; c[3] = 1; in[0] = 1;
        p[0] = p[2] = 12; p[1] = p[3] = 13; vdi(pb);
        c[0] = 114; c[3] = 0;
        p[0] = 10; p[1] = 12; p[2] = 14; p[3] = 13;
        VDI_CHECK(!vdi_draw_surface(pb, second, clip));
        VDI_CHECK(!__builtin_memcmp(previous, (const void *)b, 24));
        VDI_CHECK(!b[24] && !b[25] && b[26] == 255);
        VDI_CHECK(!__builtin_memcmp(previous + 28, (const void *)(b + 28), 12));
    }
    c[0] = 129; c[1] = 0; c[3] = 1; in[0] = 0; vdi(pb);

    /* A fixed redraw clip limits ordinary dispatch even after vs_clip(0).
     * Closing the caller's mapping reference must leave the workstation live. */
    clip[0] = 12;
    c[0] = 1; c[3] = 11; in[0] = in[7] = 1; in[9] = 2;
    vdi_open_surface(pb, second, clip);
    VDI_CHECK(c[6] && c[6] != original);
    vdi_surface_unmap(second);
    c[0] = 129; c[1] = 0; c[3] = 1; in[0] = 0; vdi(pb);
    c[0] = 114; c[1] = 2; c[3] = 0;
    p[0] = 11; p[1] = 12; p[2] = 13; p[3] = 13;
    vdi(pb);
    VDI_CHECK(b[20] == 255 && !b[24] && !b[25] && b[26] == 255 && !b[30]);
    c[0] = 2; vdi(pb);
    c[6] = original;

    VDI_CHECK(!sys6(GEMDOS_MUNMAP, addr_a, bytes, 0, 0, 0, 0));
    VDI_CHECK(!sys6(GEMDOS_MUNMAP, addr_b, bytes, 0, 0, 0, 0));
    return 0;
}

static int overlapping_surface_copy(short handle)
{
    enum { STRIDE = 20, HEIGHT = 4 };
    const CDIS_LAYOUT layout = { CDIS_XRGB8888_LE, 4, HEIGHT, STRIDE };
    const short moves[][8] = {
        {0, 0, 2, 2, 1, 1, 3, 3},
        {1, 1, 3, 3, 0, 0, 2, 2},
        {0, 0, 2, 2, 1, 0, 3, 2}
    };
    short control[15] = {109, 4, 0, 1, 0, 0, handle};
    short mode = S_ONLY;
    VDIPB blit = {control, &mode, NULL, NULL, NULL};
    MFDB screen = {0};
    VDI_SURFACE *target;
    unsigned char before[STRIDE * HEIGHT], expected[STRIDE * HEIGHT];
    unsigned char *pixels;
    long address;
    int i, j, row;
    long fd = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);

    VDI_CHECK(fd >= 0);
    VDI_CHECK(!vdi_surface_map(fd, 0, 0, &target));
    address = sys6(GEMDOS_MMAP, 0, sizeof(before), PROT_READ | PROT_WRITE,
                   MAP_SHARED, fd, 0);
    VDI_CHECK(address > 0 && !Fclose(fd));
    pixels = (void *)(uintptr_t)address;
    for (i = 0; i < (int)sizeof(before); i++) before[i] = i + 1;
    raster_forms(control, &screen, &screen);
    for (j = 0; j < (int)(sizeof(moves)/sizeof(moves[0])); j++) {
        const short *move = moves[j];
        __builtin_memcpy(pixels, before, sizeof(before));
        __builtin_memcpy(expected, before, sizeof(before));
        for (row = 0; row < 3; row++)
            __builtin_memcpy(expected + (move[5] + row) * STRIDE + move[4] * 4,
                             before + (move[1] + row) * STRIDE + move[0] * 4, 12);
        blit.ptsin = move;
        VDI_CHECK(!vdi_draw_surface(&blit, target, NULL));
        VDI_CHECK(!__builtin_memcmp(pixels, expected, sizeof(expected)));
    }
    vdi_surface_unmap(target);
    VDI_CHECK(!sys6(GEMDOS_MUNMAP, address, sizeof(before), 0, 0, 0, 0));
    return 0;
}

static int shapes_and_lines(VDIPB *pb, short *in, short *pts)
{
    MFDB image = {0};
    MFDB *address = &image;
    short *c = pb->control, parent = c[6];
    const unsigned char *pixels;
    unsigned long stride;

    c[0] = 100; c[5] = 1; c[3] = 20;
    in[1] = 1; in[2] = 4; in[7] = 1; in[9] = 2;
    in[11] = 319; in[12] = 23;
    __builtin_memcpy(c + 7, &address, sizeof(address));
    vdi(pb);
    VDI_CHECK(c[6] && c[6] != parent && pb->intout[14] == 9);
    pixels = image.fd_addr;
    stride = image.fd_wdwidth * 64UL;
    c[0] = 11; c[5] = 9; c[1] = 2; c[3] = 0;
    pts[0] = 23; pts[1] = 18; pts[2] = 2; pts[3] = 2;
    vdi(pb);
    VDI_CHECK(!pixels[2 * stride + 2 * 4 + 2]);
    VDI_CHECK(pixels[3 * stride + 10 * 4 + 2] == 255);
    c[5] = 8; vdi(pb);
    VDI_CHECK(pixels[2 * stride + 10 * 4] == 255 && !pixels[2 * stride + 10 * 4 + 2]);
    VDI_CHECK(!pixels[3 * stride + 10 * 4] && pixels[3 * stride + 10 * 4 + 2] == 255);
    c[0] = 16; c[1] = 1; c[5] = 0;
    pts[0] = 6; vdi(pb);
    VDI_CHECK(c[2] == 1 && pb->ptsout[0] == 5 && pb->ptsout[1] == 0);
    c[0] = 35; c[1] = 0; vdi(pb);
    VDI_CHECK(c[2] == 1 && c[4] == 3 && pb->intout[1] == 4 && pb->ptsout[0] == 5);
    c[0] = 108; c[3] = 2; in[0] = 2; in[1] = 0; vdi(pb);
    VDI_CHECK(c[4] == 2 && pb->intout[0] == 2 && pb->intout[1] == 0);
    c[0] = 6; c[1] = 2; c[3] = 0;
    pts[0] = 32; pts[1] = 13; pts[2] = 49; pts[3] = 13;
    vdi(pb);
    VDI_CHECK(pixels[11 * stride + 40 * 4] == 255 && !pixels[10 * stride + 40 * 4]);
    VDI_CHECK(pixels[13 * stride + 30 * 4] == 255 && !pixels[13 * stride + 50 * 4]);

    c[0] = 16; c[1] = 1; pts[0] = 1; vdi(pb);
    c[0] = 108; c[3] = 2; in[0] = in[1] = 1; vdi(pb);
    VDI_CHECK(c[4] == 2 && pb->intout[0] == 1 && pb->intout[1] == 1);
    c[0] = 6; c[1] = 4; c[3] = 0;
    pts[0] = 64; pts[1] = 12; pts[2] = 65; pts[3] = 12;
    pts[4] = 83; pts[5] = 12; pts[6] = 84; pts[7] = 12;
    vdi(pb);
    VDI_CHECK(pts[0] == 64 && pts[2] == 65 && pts[4] == 83 && pts[6] == 84);
    VDI_CHECK(pixels[12 * stride + 64 * 4] == 255 && pixels[12 * stride + 84 * 4] == 255);
    VDI_CHECK(pixels[10 * stride + 71 * 4] == 255 && pixels[10 * stride + 77 * 4] == 255);
    VDI_CHECK(!pixels[10 * stride + 74 * 4] && !pixels[12 * stride + 85 * 4]);
    c[0] = 101; c[5] = 1; vdi(pb);
    c[6] = parent;
    c[5] = 0;
    in[11] = in[12] = 0;
    return 0;
}

#ifdef __x86_64__
struct thread_redraw {
    VDI_RENDER_CONTEXT *context;
    VDI_SURFACE *target;
    short handle;
    int32_t parent_scope;
};

static void draw_on_thread(void *argument)
{
    const struct thread_redraw *draw = argument;
    short control[15] = {114, 2, 0, 0, 0, 0, draw->handle};
    short points[] = {21, 22, 21, 22};
    VDIPB pb = {control, 0, points, 0, 0};
    int32_t scope;
    if (vdi_call(&pb) != EACCDN || vdi_context_end(draw->context,draw->parent_scope) != EINVAL) Pterm(1);
    scope = vdi_context_begin(draw->context,draw->target,21,22,0);
    if (scope <= 0 || vdi_call(&pb) || vdi_context_end(draw->context,scope)) Pterm(2);
    Pterm(0);
}

static int thread_redraw(struct thread_redraw *draw)
{
    enum { stack_bytes = 16384 };
    struct ptos_clone_args clone = {0};
    int32_t status = -1;
    long tid, stack = Malloc(stack_bytes);
    VDI_CHECK(stack > 0);
    clone.flags = CLONE_VM | CLONE_SAME_PROCESS;
    clone.entry = draw_on_thread;
    clone.argument = draw;
    clone.stack_base = (void *)stack;
    clone.stack_size = stack_bytes;
    tid = sys6(GEMDOS_PCLONE,(long)&clone,sizeof(clone),0,0,0,0);
    VDI_CHECK(tid > 0 && !sys6(GEMDOS_PTHJOIN,tid,(long)&status,0,0,0,0) && !status);
    VDI_CHECK(!Mfree((void *)stack));
    return 0;
}
#endif

static int scoped_redraw(void)
{
    CDIS_LAYOUT layout = {CDIS_XRGB8888_LE, 4, 4, 16};
    short c[15] = {1, 0, 0, 11}, in[11] = {1,1,1,1,1,1,1,1,1,2,2};
    short out[45], sizes[12], points[4] = {19, 20, 25, 27};
    VDIPB pb = {c, in, points, out, sizes};
    VDI_RENDER_CONTEXT *context = vdi_context_create();
    VDI_SURFACE *first, *second;
    const unsigned char *a, *b;
    int32_t outer, inner;
    short parent, child;
    long fa = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    long fb = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);
    long ra, rb;
    short clip[4] = {21, 22, 21, 22};

    VDI_CHECK(fa >= 0 && fb >= 0 && context);
    VDI_CHECK(!vdi_surface_map(fa, 0, 0, &first) && !vdi_surface_map(fb, 0, 0, &second));
    ra = sys6(GEMDOS_MMAP, 0, 64, PROT_READ, MAP_SHARED, fa, 0);
    rb = sys6(GEMDOS_MMAP, 0, 64, PROT_READ, MAP_SHARED, fb, 0);
    VDI_CHECK(ra > 0 && rb > 0 && !Fclose(fa) && !Fclose(fb));
    a = (const unsigned char *)ra;
    b = (const unsigned char *)rb;

    vdi_open_context(&pb, context);
    parent = c[6];
    c[0] = 100; vdi(&pb);
    child = c[6];
    VDI_CHECK(parent && child && parent != child);
    c[0] = 2; c[6] = parent; vdi(&pb);
    c[0] = 114; c[6] = child; c[1] = 2; c[3] = 0;
    VDI_CHECK(vdi_call(&pb) == EACCDN);

    outer = vdi_context_begin(context, first, 20, 21, clip);
    VDI_CHECK(outer > 0);
    vdi_surface_unmap(first);
    vdi(&pb);
    VDI_CHECK(a[22] == 255 && !a[2] && !a[26] && !b[22]);
#ifdef __x86_64__
    if (sys6(GEMDOS_PINFO,PINFO_CURRENT_TID,0,0,0,0,0) > 0) {
        struct thread_redraw draw = {context, second, child, outer};
        VDI_CHECK(!thread_redraw(&draw));
        VDI_CHECK(a[22] == 255 && b[2] == 255);
        (void)Cconws("libvdi shared-workstation THREAD redraw isolation: PASS\r\n");
    }
#endif
    inner = vdi_context_begin(context, second, 21, 22, clip);
    VDI_CHECK(inner > outer && vdi_context_end(context, outer) == EINVAL);
    vdi_surface_unmap(second);
    clip[0] = 44; /* Scope keeps the original rectangle by value. */
    c[0] = 25; c[3] = 1; in[0] = 3; vdi(&pb);
    c[0] = 114; c[3] = 0; vdi(&pb);
    VDI_CHECK(b[1] == 255 && !b[5] && a[22] == 255 && !a[21]);
    VDI_CHECK(!vdi_context_end(context, inner));
    vdi(&pb);
    VDI_CHECK(a[21] == 255 && !a[22] && !a[25] && b[1] == 255);
    VDI_CHECK(!vdi_context_end(context, outer) && vdi_call(&pb) == EACCDN);
    vdi_context_release(context);
    c[0] = 101; vdi(&pb);
    VDI_CHECK(!sys6(GEMDOS_MUNMAP, ra, 64, 0, 0, 0, 0));
    VDI_CHECK(!sys6(GEMDOS_MUNMAP, rb, 64, 0, 0, 0, 0));
    return 0;
}

static int bitmap_rotations(VDIPB *pb, short *in, short *pts,
                            const unsigned char *pixels, unsigned long stride)
{
    static const short angles[] = {900, 1800, -900, 3599};
    static const short extent[][8] = {
        {16, 0, 16, 8, 0, 8, 0, 0},
        {8, 16, 0, 16, 0, 0, 8, 0},
        {0, 8, 0, 0, 16, 0, 16, 8},
        {0, 0, 8, 0, 8, 16, 0, 16}
    };
    short *control = pb->control;
    int turn, row, col;

    control[0] = 236; control[3] = 1; in[0] = 1; vdi(pb);
    for (turn = 0; turn < 4; turn++) {
        control[0] = 13; control[3] = 1; in[0] = angles[turn]; vdi(pb);
        VDI_CHECK(control[4] == 1 && pb->intout[0] == 900 * (turn + 1));
        control[0] = 38; control[3] = 0; vdi(pb);
        VDI_CHECK(control[4] == 6 && pb->intout[2] == 900 * (turn + 1));
        control[0] = 116; control[1] = 0; control[3] = 1; in[0] = 'A'; vdi(pb);
        VDI_CHECK(control[2] == 4 && !__builtin_memcmp(pb->ptsout, extent[turn], sizeof(extent[turn])));
        control[0] = 8; control[1] = 1;
        pts[0] = turn < 2 ? 60 : turn == 2 ? 46 : 32;
        pts[1] = turn == 0 ? 10 : turn < 3 ? 2 : 13;
        vdi(pb);
        for (row = 0; row < 16; row++) {
            for (col = 0; col < 8; col++) {
                int x, y;
                switch (turn) {
                case 0: x = 47 + row; y = 10 - col; break;
                case 1: x = 60 - col; y = 15 - row; break;
                case 2: x = 59 - row; y = 2 + col; break;
                default: x = 32 + col; y = row; break;
                }
                VDI_CHECK(pixels[y * stride + x * 4] == pixels[row * stride + (16 + col) * 4]);
            }
        }
    }
    return 0;
}

static int bitmap_justification(VDIPB *pb, short *in, short *pts,
                                const unsigned char *pixels, unsigned long stride)
{
    short *control = pb->control;
    int row, col;

    control[0] = 3; vdi(pb);
    control[0] = 13; control[3] = 1; in[0] = 0; vdi(pb);
    control[0] = 11; control[1] = 2; control[3] = 5; control[5] = 10;
    in[0] = 1; in[1] = 1; in[2] = 'A'; in[3] = ' '; in[4] = 'A';
    pts[0] = 0; pts[1] = 13; pts[2] = 35; pts[3] = 0;
    vdi(pb);
    control[0] = 8; control[1] = 1; control[3] = 1; control[5] = 0;
    pts[0] = 48; in[0] = 'A';
    vdi(pb);
    for (row = 0; row < 16; row++) {
        const unsigned char *line = pixels + row * stride;
        VDI_CHECK(!__builtin_memcmp(line, line + 48 * 4, 8 * 4));
        VDI_CHECK(!__builtin_memcmp(line + 27 * 4, line + 48 * 4, 8 * 4));
        for (col = 8; col < 27; col++) VDI_CHECK(line[col * 4] == 255);
    }
    return 0;
}

static int bitmap_positioned(VDIPB *pb, short *in, short *pts,
                              const unsigned char *pixels, unsigned long stride)
{
    static const short real_extent[] = {7, 15, 23, 15, 23, 0, 7, 0};
    short *control = pb->control;
    int row;

    control[0] = 3; vdi(pb);
    control[0] = 240; control[1] = 1; control[3] = 2; control[5] = 4200;
    in[0] = 'A'; in[1] = 'B'; pts[0] = 7; pts[1] = 13;
    VDI_CHECK(!vdi_call(pb) && control[2] == 4 &&
              !__builtin_memcmp(real_extent,pb->ptsout,sizeof(real_extent)));
    control[0] = 241; control[1] = 3; control[5] = 0;
    pts[2] = 1; pts[3] = 0; pts[4] = 4; pts[5] = 0;
    VDI_CHECK(!vdi_call(pb));

    control[0] = 32; control[1] = 0; control[3] = 1; in[0] = 2; vdi(pb);
    control[0] = 8; control[1] = 1; in[0] = 'A'; pts[0] = 40; vdi(pb);
    in[0] = 'B'; pts[0] = 44; vdi(pb);
    for (row = 0; row < 16; ++row)
        VDI_CHECK(!__builtin_memcmp(pixels + row * stride + 8 * 4,
                                   pixels + row * stride + 40 * 4,12 * 4));
    control[0] = 32; in[0] = 1; vdi(pb);
    return 0;
}

static int bitmap_styles(VDIPB *pb, short *in, short *pts,
                           const unsigned char *pixels, unsigned long stride)
{
    short *control = pb->control;
    int style, x, y, col, row, expected, actual;

    control[0] = 3; vdi(pb);
    control[0] = 8; control[1] = 1; control[3] = 1;
    in[0] = 'A'; pts[0] = 0; pts[1] = 13; vdi(pb);
    control[0] = 32; in[0] = 2; vdi(pb);
    for (style = 1; style <= 16; style *= 4) {
        control[0] = 106; in[0] = style;
        VDI_CHECK(!vdi_call(pb) && control[4] == 1 && pb->intout[0] == style);
        control[0] = 8; in[0] = 'A';
        pts[0] = style == 1 ? 16 : style == 4 ? 32 : 52; vdi(pb);
        for (y = 0; y < 16; ++y) {
            int origin = pts[0] + (style == 4 ? (16-y)/2 - 1 : 0);
            for (x = -1; x <= 8; ++x) {
                expected = x >= 0 && x < 8 && !pixels[y * stride + x * 4];
                if (style == 1 && x > 0 && x < 8)
                    expected |= !pixels[y * stride + (x-1) * 4];
                if (style == 16 && !expected) {
                    for (row = y-1; row <= y+1; ++row)
                        for (col = x-1; col <= x+1; ++col)
                            if (row >= 0 && row < 16 && col >= 0 && col < 8)
                                expected |= !pixels[row * stride + col * 4];
                } else if (style == 16) expected = 0;
                actual = !pixels[y * stride + (origin+x) * 4];
                VDI_CHECK(actual == expected);
            }
        }
    }
    control[0] = 32; in[0] = 3; vdi(pb);
    control[0] = 8; in[0] = 'A'; pts[0] = 52; vdi(pb);
    for (row = 0; row < 16; ++row)
        for (col = 51; col <= 60; ++col)
            VDI_CHECK(pixels[row * stride + col * 4] == 255);
    control[0] = 106; in[0] = 0; vdi(pb);
    control[0] = 32; in[0] = 1; vdi(pb);
    return 0;
}

static int bitmap_charmap(VDIPB *pb, short *in, short *pts)
{
    MFDB image = {0};
    MFDB *address = &image;
    short *c = pb->control, parent = c[6];
    const unsigned char *pixels;
    unsigned long stride;
    int row, ink = 0;

    c[0] = 100; c[5] = 1; c[3] = 20;
    in[6] = 1; in[11] = 63; in[12] = 15;
    __builtin_memcpy(c + 7, &address, sizeof(address));
    vdi(pb);
    VDI_CHECK(c[6] && c[6] != parent && pb->ptsout[1] == 4 && pb->ptsout[3] == 13);
    pixels = image.fd_addr;
    stride = image.fd_wdwidth * 64UL;

    c[0] = 8; c[1] = 1; c[3] = 3;
    in[0] = 0x82; in[1] = '?'; in[2] = 'A';
    pts[0] = 0; pts[1] = 13;
    vdi(pb);
    c[0] = 236; c[3] = 2; in[0] = 3; in[1] = 1; vdi(pb);
    VDI_CHECK(c[4] == 1 && pb->intout[0] == 3);
    c[0] = 116; c[1] = 0; c[3] = 4;
    in[0] = 0x00e9; in[1] = (short)0xd83d; in[2] = (short)0xde00; in[3] = 'A';
    vdi(pb);
    VDI_CHECK(c[2] == 4 && pb->ptsout[2] == 24);
    c[0] = 8; c[1] = 1; pts[0] = 32; vdi(pb);
    for (row = 0; row < 16; row++) {
        const unsigned char *line = pixels + row * stride;
        int x;
        VDI_CHECK(!__builtin_memcmp(line, line + 32 * 4, 24 * 4));
        for (x = 0; x < 24; x++) ink |= !line[x * 4];
        VDI_CHECK(!line[56 * 4]);
    }
    VDI_CHECK(ink && pixels[0] == 255);
    c[0] = 236; c[3] = 2; in[0] = 2; in[1] = 1; vdi(pb);
    VDI_CHECK(c[4] == 1 && pb->intout[0] == 2);
    c[0] = 117; c[3] = 1; in[0] = 0x00e9; vdi(pb);
    VDI_CHECK(c[4] == 1 && pb->intout[0] == 0x00e9 && pb->ptsout[0] == 8);
    c[0] = 236; c[3] = 2; in[0] = 0; in[1] = 1; vdi(pb);
    VDI_CHECK(c[4] == 1 && pb->intout[0] == 0);
    c[0] = 117; c[3] = 1; in[0] = 'A' - ' '; vdi(pb);
    VDI_CHECK(c[4] == 1 && pb->intout[0] == 'A' - ' ' && pb->ptsout[0] == 8);
    VDI_CHECK(!bitmap_rotations(pb, in, pts, pixels, stride));
    VDI_CHECK(!bitmap_justification(pb, in, pts, pixels, stride));
    VDI_CHECK(!bitmap_positioned(pb, in, pts, pixels, stride));
    VDI_CHECK(!bitmap_styles(pb, in, pts, pixels, stride));
    c[0] = 101; c[5] = 1; vdi(pb);
    c[6] = parent;
    c[5] = 0;
    in[11] = in[12] = 0;
    return 0;
}

static int font_metadata(VDIPB *pb, short *in, short id, short index)
{
    static const char family[] = "PTOS Test Mono";
    struct {
        int32_t bytes;
        short format, id, index;
        char name[50], family[50];
    } info;
    unsigned char header[340];
    short *control = pb->control;
    const short *table;
    void *result;
    unsigned short units;
    unsigned i;

    control[0] = 229; control[1] = 0; control[3] = 5; control[5] = 0;
    in[0] = 1 | 2; in[1] = id; in[2] = 0;
    result = &info;
    __builtin_memset(&info,0xa5,sizeof(info));
    info.bytes = 10 + sizeof(info.name);
    __builtin_memcpy(in+3,&result,sizeof(result));
    VDI_CHECK(!vdi_call(pb) && control[4] == 3 && pb->intout[1] == id && pb->intout[2] == index);
    VDI_CHECK(info.id == id && info.index == index && !__builtin_strcmp(info.name,family));
    VDI_CHECK((unsigned char)info.family[0] == 0xa5);

    control[0] = 230; control[5] = 100;
    in[0] = 4;
    for (i = 0; i < sizeof(family); ++i) in[i+1] = family[i];
    control[3] = i+1;
    VDI_CHECK(!vdi_call(pb) && control[4] > 1 && pb->intout[0] == id);
    control[5] = 0;
    VDI_CHECK(!vdi_call(pb) && pb->intout[0] == id);
    control[0] = 232; control[3] = 2;
    result = header;
    __builtin_memset(header,0xa5,sizeof(header));
    __builtin_memcpy(in,&result,sizeof(result));
    VDI_CHECK(!vdi_call(pb) && control[4] > 0);
    VDI_CHECK(!__builtin_memcmp(header,"D1.0\r\n",6) &&
              !__builtin_memcmp(header+24,family,sizeof(family)) && header[332] == 0xa5);
    __builtin_memcpy(&units,header+330,sizeof(units));
    VDI_CHECK(units > 0);

    control[0] = 254; control[3] = 0;
    VDI_CHECK(!vdi_call(pb) && control[4] == 2);
    __builtin_memcpy(&table,pb->intout,sizeof(table));
    VDI_CHECK(table && table[0] == 0 && table['A'-32] == 'A'-32 && table[95] == -1);
    return 0;
}

static int scalable_spacing(VDIPB *pb, short *in)
{
    short *c = pb->control;
    short width;
    int32_t track = 3 * 65536 + 32768, result[2];
    uint32_t cache;

    c[0] = 116; c[1] = 0; c[3] = 3;
    in[0] = 'A'; in[1] = 'V'; in[2] = 'A';
    VDI_CHECK(!vdi_call(pb) && c[2] == 4);
    width = pb->ptsout[2];
    c[0] = 237; c[3] = 4; in[0] = 255; in[1] = 0;
    __builtin_memcpy(in+2,&track,sizeof(track));
    VDI_CHECK(!vdi_call(pb) && c[4] == 2 && !pb->intout[0]);
    c[0] = 234; c[3] = 0;
    VDI_CHECK(!vdi_call(pb) && c[4] == 4);
    __builtin_memcpy(result,pb->intout,sizeof(result));
    VDI_CHECK(result[0] == track && result[1] == 0);
    c[0] = 235; c[3] = 2; in[0] = 'A'; in[1] = 'V';
    VDI_CHECK(!vdi_call(pb) && c[4] == 4);
    c[0] = 116; c[3] = 3; in[2] = 'A';
    VDI_CHECK(!vdi_call(pb) && c[2] == 4 && pb->ptsout[2] == width + 7);
    c[0] = 237; c[3] = 2; in[0] = in[1] = 0;
    VDI_CHECK(!vdi_call(pb) && c[4] == 2);
    c[0] = 255; c[3] = 1; in[0] = 2;
    VDI_CHECK(!vdi_call(pb) && c[4] == 2);
    __builtin_memcpy(&cache,pb->intout,sizeof(cache));
    VDI_CHECK(cache >= 65536 && cache < 8 * 1024 * 1024);
    return 0;
}

static int scalable_font(VDIPB *pb, short *in, short *pts)
{
    static const char family[] = "PTOS Test Mono";
    MFDB image = {0}, *address = &image;
    short *c = pb->control, parent = c[6], count, id = 0;
    const unsigned char *pixels;
    int i, j, ink = 0;

    c[0] = 100; c[5] = 1; c[3] = 20;
    in[6] = 1; in[11] = 63; in[12] = 47;
    __builtin_memcpy(c + 7, &address, sizeof(address));
    vdi(pb);
    VDI_CHECK(c[6] && c[6] != parent);
    c[0] = 3; vdi(pb);
    c[0] = 119; c[5] = 0; c[3] = 1; in[0] = 0; vdi(pb);
    VDI_CHECK(c[4] == 1 && pb->intout[0] > 0);
    count = pb->intout[0];
    for (i = 2; i <= count + 1; i++) {
        c[0] = 130; in[0] = i; vdi(pb);
        VDI_CHECK(c[4] == 34 && pb->intout[33] == 1);
        for (j = 0; j < (int)sizeof(family) && pb->intout[j+1] == family[j]; j++) { }
        if (j == sizeof(family)) { id = pb->intout[0]; break; }
    }
    VDI_CHECK(id >= 10000);
    c[0] = 21; in[0] = id; vdi(pb);
    VDI_CHECK(c[4] == 1 && pb->intout[0] == id);
    VDI_CHECK(!font_metadata(pb,in,id,i));
    c[0] = 107; c[3] = 1; in[0] = 22; vdi(pb);
    VDI_CHECK(c[4] == 1 && c[2] == 2 && pb->ptsout[2] > 8 && pb->ptsout[3] > 16);
    VDI_CHECK(!scalable_spacing(pb,in));
    {
        int32_t fixed, accepted, motion[2], copied[2];
        short height, width, font_error = -1;
        short *error_address = &font_error;
        c[0] = 245; c[1] = 0; c[3] = 3; in[0] = 0;
        __builtin_memcpy(in + 1,&error_address,sizeof(error_address));
        VDI_CHECK(vdi_call(pb) == 0 && !font_error);

        fixed = 24 * 65536 + 32768;
        c[0] = 246; c[3] = 2;
        __builtin_memcpy(in,&fixed,sizeof(fixed));
        VDI_CHECK(vdi_call(pb) == 0 && c[4] == 2 && c[2] == 2);
        __builtin_memcpy(&accepted,pb->intout,sizeof(accepted));
        VDI_CHECK(accepted >= fixed - 2048 && accepted <= fixed + 2048);
        height = pb->ptsout[3]; width = pb->ptsout[2];
        fixed = -32 * 65536;
        c[0] = 252;
        __builtin_memcpy(in,&fixed,sizeof(fixed));
        VDI_CHECK(vdi_call(pb) == 0 && c[4] == 2 && c[2] == 2);
        __builtin_memcpy(&accepted,pb->intout,sizeof(accepted));
        VDI_CHECK(accepted >= fixed - 2048 && accepted <= fixed + 2048);
        VDI_CHECK(pb->ptsout[3] == height && pb->ptsout[2] > width);
        c[0] = 231; c[1] = 1; c[3] = 0; pts[0] = 40;
        VDI_CHECK(vdi_call(pb) == 0 && c[2] == 2 && pb->ptsout[3] == height);
        c[0] = 253; c[1] = 0; c[3] = 1; in[0] = 200;
        VDI_CHECK(vdi_call(pb) == 0 && c[4] == 1 && pb->intout[0] == 200);
        c[0] = 13; in[0] = 900; vdi(pb);
        c[0] = 247; in[0] = 'A';
        VDI_CHECK(vdi_call(pb) == 0 && c[2] == 4 && !pb->ptsout[0] && pb->ptsout[1] < 0);
        __builtin_memcpy(motion,pb->ptsout + 4,sizeof(motion));
        VDI_CHECK(!motion[0] && motion[1] == (int32_t)pb->ptsout[1] * 65536L);
        c[0] = 239;
        VDI_CHECK(vdi_call(pb) == 0 && c[4] == 12);
        __builtin_memcpy(copied,pb->intout + 2,sizeof(copied));
        VDI_CHECK(copied[0] == motion[0] && copied[1] == motion[1]);
        c[0] = 13; in[0] = 0; vdi(pb);
        c[0] = 253; in[0] = 0; vdi(pb);
        c[0] = 246; in[0] = 22; vdi(pb);
        c[0] = 245; c[3] = 3; error_address = NULL;
        __builtin_memcpy(in + 1,&error_address,sizeof(error_address));
        VDI_CHECK(vdi_call(pb) == 0 && !font_error);
    }
    c[0] = 236; c[3] = 2; in[0] = 2; in[1] = 1; vdi(pb);
    VDI_CHECK(c[4] == 1 && pb->intout[0] == 2);
    c[0] = 116; c[3] = 1; in[0] = 0x00e9; vdi(pb);
    VDI_CHECK(c[2] == 4 && pb->ptsout[2] > 8);
    c[0] = 8; c[1] = 1; pts[0] = 2; pts[1] = 30; vdi(pb);
    pixels = image.fd_addr;
    for (i = 0; i < (int)(image.fd_wdwidth * 64 * image.fd_h); i += 4)
        if (!pixels[i]) ink++;
    VDI_CHECK(ink > 0);
    c[0] = 120; c[3] = 1; in[0] = 0; vdi(pb);
    c[0] = 38; c[3] = 0; vdi(pb);
    VDI_CHECK(c[4] == 6 && pb->intout[0] == id);
    c[0] = 21; c[3] = 1; in[0] = 1; vdi(pb);
    c[0] = 38; c[3] = 0; vdi(pb);
    VDI_CHECK(c[4] == 6 && pb->intout[0] == 1);
    c[0] = 101; c[5] = 1; vdi(pb);
    c[6] = parent;
    c[5] = 0;
    in[11] = in[12] = 0;
    (void)Cconws("libvdi shared scalable font: PASS\r\n");
    return 0;
}

static int configured_system_font(VDIPB *pb, short *in, short *pts)
{
    MFDB image = {0}, *address = &image;
    short *c = pb->control;
    int x, y, changed = 0, ink = 0;
    unsigned int offset = fnt_st_8x16.off_table['A'];
    const unsigned char *pixels;

    c[0] = 100; c[5] = 1; c[3] = 20;
    in[6] = 1; in[11] = 15; in[12] = 31;
    __builtin_memcpy(c + 7, &address, sizeof(address));
    vdi(pb);
    VDI_CHECK(c[6] && image.fd_addr);
    c[0] = 3; vdi(pb);
    c[0] = 38; c[5] = 0; c[3] = 0; vdi(pb);
    VDI_CHECK(pb->intout[0] == 1 && pb->ptsout[2] == 8 && pb->ptsout[3] == 16);
    c[0] = 8; c[1] = 1; c[3] = 1; in[0] = 'A';
    pts[0] = 0; pts[1] = 13; vdi(pb);
    pixels = image.fd_addr;
    for (y = 0; y < 16; y++) {
        for (x = 0; x < 8; x++) {
            unsigned int bit = offset + x;
            unsigned int index = y * fnt_st_8x16.form_width + bit / 8;
            int rom = !!(fnt_st_8x16.dat_table[index] & (0x80 >> (bit & 7)));
            int drawn = !pixels[y * 64 + x * 4];
            changed |= rom != drawn;
            ink += drawn;
        }
    }
    VDI_CHECK(changed && ink > 0);
    c[0] = 101; c[5] = 1; vdi(pb);
    return 0;
}

int main(void)
{
    short c[15] = {0}, in[20] = {0}, pts[8] = {0}, out[45], points[12];
    VDIPB pb = { c, in, pts, out, points };
    CDIS_DISPLAY display;
    MFDB form = {0};
    MFDB *address = &form;
    unsigned char data[2 * 64] = {0};
    short parent, child;
    long configuration;

    VDI_CHECK(!vdi_install_driver(21, &driver));
    in[0] = 21; c[0] = 1; c[3] = 11;
    vdi(&pb);
    parent = c[6];
    VDI_CHECK(parent && seen == &pb);
    c[0] = 100;
    vdi(&pb);
    child = c[6];
    VDI_CHECK(child && child != parent);
    c[6] = parent; c[0] = 2; vdi(&pb);
    VDI_CHECK(cookie == 1 && vdi_remove_driver(21) == EACCDN);
    c[6] = child; c[0] = 77; seen = 0; vdi(&pb);
    VDI_CHECK(seen == &pb);
    c[0] = 101; vdi(&pb);
    VDI_CHECK(cookie == 2 && !vdi_remove_driver(21));

    in[0] = 1; c[6] = 0; c[0] = 1; vdi(&pb);
    parent = c[6];
    if (cdis_call(CDIS_DISPLAY_INFO, &display, sizeof(display), 0) == EUNDEV) {
        VDI_CHECK(!parent);
        (void)Cconws("libvdi headless registry: PASS\r\n");
        return 0;
    }
    VDI_CHECK(parent && c[4] == 45 && c[2] == 6);
    VDI_CHECK(out[0] + 1U == display.width && out[1] + 1U == display.height);
    c[0] = 5; c[3] = 0; c[5] = 1;
    VDI_CHECK(vdi_call(&pb) == E_OK && c[4] == 2 && out[0] > 0 && out[1] > 0);
    c[3] = 2; c[5] = 11; in[0] = 2; in[1] = 3;
    VDI_CHECK(vdi_call(&pb) == E_OK);
    c[3] = 0; c[5] = 15;
    VDI_CHECK(vdi_call(&pb) == E_OK && c[4] == 2 && out[0] == 2 && out[1] == 3);
    c[5] = 0;
    configuration = Fopen("C:\\GEMSYS\\PTOS.INF", 0);
    if (configuration >= 0) {
        VDI_CHECK(!Fclose(configuration));
        VDI_CHECK(!configured_system_font(&pb, in, pts));
        c[6] = parent; c[0] = 2; vdi(&pb);
        test_system_font();
        VDI_CHECK(!ptest_failures());
        (void)Cconws("libvdi configured system font: PASS\r\n");
        return 0;
    }
#ifdef __m68k__
    VDI_CHECK(!linea_raster());
#endif
    VDI_CHECK(!mapped_surfaces(&pb, in, pts));
    VDI_CHECK(!adjacent_bars(parent));
    VDI_CHECK(!overlapping_surface_copy(parent));
    VDI_CHECK(!contour_fill(parent));
    VDI_CHECK(!scoped_redraw());
    VDI_CHECK(!shapes_and_lines(&pb, in, pts));
    VDI_CHECK(!bitmap_charmap(&pb, in, pts));
    VDI_CHECK(!scalable_font(&pb, in, pts));
    test_system_font();
    test_scalable_fonts();
    test_gdos_answer();
    VDI_CHECK(!ptest_failures());
    form.fd_addr = data;
    form.fd_w = 3; form.fd_h = 2; form.fd_nplanes = 32; form.fd_wdwidth = 1;
    in[7] = 1; in[11] = 2; in[12] = 1; in[8] = 1; in[9] = 2; /* solid red */
    c[0] = 100; c[5] = 1; c[3] = 20;
    __builtin_memcpy(c + 7, &address, sizeof(address));
    vdi(&pb);
    child = c[6];
    VDI_CHECK(child && child != parent && out[0] == 2 && out[1] == 1);
    c[6] = parent; c[5] = 0; c[0] = 2; vdi(&pb);
    c[6] = child; c[0] = 129; c[3] = 1; in[0] = 1; c[1] = 2;
    pts[0] = pts[2] = 1; pts[1] = 1; pts[3] = 0; vdi(&pb);
    c[0] = 114; c[3] = 0; pts[0] = -1; pts[2] = 3; vdi(&pb);
    VDI_CHECK(data[2] == 0 && data[4] == 0 && data[6] == 255 && data[10] == 0);
    VDI_CHECK(data[64 + 6] == 255 && data[64 + 14] == 0);
    /* The 8x16 system 'A' has ink and background in its middle rows.
     * Draw into a three-pixel clipped portion and preserve row padding. */
    c[0] = 129; c[3] = 1; in[0] = 0; vdi(&pb);
    c[0] = 22; c[3] = 1; in[0] = 4; vdi(&pb);
    c[0] = 8; c[1] = 1; in[0] = 'A'; pts[0] = -2; pts[1] = 7; vdi(&pb);
    VDI_CHECK(data[0] == 255 && !data[2] && data[4] == 255 && data[6] == 255);
    VDI_CHECK(data[12] == 0 && data[64 + 12] == 0);
    /* XOR includes each joint once and draws the final endpoint. */
    c[0] = 32; c[3] = 1; in[0] = 3; vdi(&pb);
    c[0] = 6; c[1] = 3; c[3] = 0;
    pts[0] = 0; pts[1] = 0; pts[2] = 1; pts[3] = 0; pts[4] = 2; pts[5] = 0;
    vdi(&pb);
    VDI_CHECK(data[0] == 0 && data[4] == 0 && data[8] == 0);
    c[0] = 38; c[1] = c[3] = 0; vdi(&pb);
    VDI_CHECK(c[4] == 6 && c[2] == 2 && points[2] == 8 && points[3] == 16);
    c[0] = 12; c[1] = 1; pts[1] = 6; vdi(&pb);
    VDI_CHECK(c[2] == 2 && points[1] == 6 && points[2] == 8 && points[3] == 8);
    c[0] = 107; c[1] = 0; c[3] = 1; in[0] = 18; vdi(&pb);
    VDI_CHECK(c[4] == 1 && out[0] == 18 && points[2] == 16 && points[3] == 16);
    c[0] = 33; c[3] = 2; in[0] = 4; in[1] = 2;
    VDI_CHECK(vdi_call(&pb) == E_OK && c[4] == 1 && out[0] == 2);
    c[0] = 115; c[3] = 1;
    VDI_CHECK(vdi_call(&pb) == E_OK && c[4] == 1 && out[0] == 1);
    in[0] = 1;
    VDI_CHECK(vdi_call(&pb) == E_OK && c[4] == 1 && out[0] == 0);
    c[0] = 101; c[5] = 1; vdi(&pb);
    (void)Cconws("libvdi mapped surfaces, MFDB and pixel readback: PASS\r\n");
    (void)Cconws("libvdi packed bitmap: PASS\r\n");
    return 0;
}
