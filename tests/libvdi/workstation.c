/* An ordinary ELF client of libvdi.so. SPDX-License-Identifier: GPL-2.0-or-later */
#include "libvdi_driver.h"
#include "cdisbind.h"
#include "gemerror.h"
#include <mint/osbind.h>

#define VDI_CHECK(expr) do { if (!(expr)) { (void)Cconws("libvdi FAIL " #expr "\r\n"); return 1; } } while (0)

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

int main(void)
{
    short c[15] = {0}, in[20] = {0}, pts[6] = {0}, out[45], points[12];
    VDIPB pb = { c, in, pts, out, points };
    CDIS_DISPLAY display;
    MFDB form = {0};
    MFDB *address = &form;
    unsigned char data[2 * 64] = {0};
    short parent, child;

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
    form.fd_addr = data;
    form.fd_w = 3; form.fd_h = 2; form.fd_nplanes = 32; form.fd_wdwidth = 1;
    in[11] = 2; in[12] = 1; in[8] = 1; in[9] = 2; /* solid red */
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
    c[0] = 101; c[5] = 1; vdi(&pb);
    (void)Cconws("libvdi packed bitmap: PASS\r\n");
    return 0;
}
