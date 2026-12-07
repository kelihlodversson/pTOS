/* pBench on a private packed CDIS surface. SPDX-License-Identifier: GPL-2.0-or-later */
#include <mint/osbind.h>
#include <stdio.h>
#include <stdlib.h>
#include "cdisbind.h"
#include "libvdi_driver.h"
#include "libvdi_surface.h"
#include "native.h"

static void open_workstation(VDIPB *pb)
{
    const CDIS_LAYOUT layout = {CDIS_XRGB8888_LE, 640, 480, 640 * 4};
    VDI_SURFACE *target;
    long fd = cdis_call(CDIS_SURFACE_CREATE, &layout, sizeof(layout), 0);

    if (fd < 0 || vdi_surface_map((int)fd, 0, 0, &target)) {
        fprintf(stderr, "pBench could not map its CDIS surface\n");
        exit(EXIT_FAILURE);
    }
    Fclose((short)fd);
    pb->control[0] = 1;
    vdi_open_surface(pb, target, NULL);
    vdi_surface_unmap(target);
    if (!pb->control[6]) {
        fprintf(stderr, "pBench could not open its VDI workstation\n");
        exit(EXIT_FAILURE);
    }
}

void pbench_native_vdi(short *control, short *input, short *points,
                       short *output, short *result)
{
    VDIPB pb = {control, input, points, output, result};
    int32_t rc;

    if (control[0] == 100) {
        open_workstation(&pb);
        return;
    }
    if (control[0] == 101) control[0] = 2;
    rc = vdi_call(&pb);
    if (rc) {
        fprintf(stderr, "pBench VDI opcode %d failed (%ld)\n", control[0], (long)rc);
        exit(EXIT_FAILURE);
    }
}
