/* Hosted and ring-3 checks of the raster primitives used by libvdi. */
#include "vdi_bitmap.h"
#include <stddef.h>

int vdi_contract_checks(void);

int vdi_contract_checks(void)
{
    uint16_t source[4] = {0xc000}, destination[4];
    const uint16_t transparent[] = {0xc555, 0xe555, 0x6555, 0xb555};
    struct vdi_bitmap src = {(unsigned char *)source, 2, 1, 1, VDI_PLANAR_STANDARD};
    struct vdi_bitmap dst = {(unsigned char *)destination, 2, 1, 1, VDI_PLANAR_STANDARD};
    struct vdi_blit blit = {0, 0, 0, 0, 4, 1, 0, 0, 1, 0};
    unsigned char packed_source[8] = {0x44,0x33,0x22,0x11,0x88,0x77,0x66,0x55};
    unsigned char packed_destination[8] = {0};
    int i, failures = 0;

    for (blit.mode = 0; blit.mode < 16; blit.mode++) {
        unsigned int expected = ((blit.mode & 1) ? 0x8000 : 0) |
                                ((blit.mode & 2) ? 0x4000 : 0) |
                                ((blit.mode & 4) ? 0x2000 : 0) |
                                ((blit.mode & 8) ? 0x1000 : 0) | 0x0555;
        destination[0] = 0xa555;
        vdi_bitmap_copy(&src, &dst, &blit);
        if (destination[0] != expected) failures++;
    }
    blit.transparent = 1;
    for (blit.mode = 1; blit.mode <= 4; blit.mode++) {
        blit.background = blit.mode == 4;
        destination[0] = 0xa555;
        vdi_bitmap_copy(&src, &dst, &blit);
        if (destination[0] != transparent[blit.mode-1]) failures++;
    }

    src = (struct vdi_bitmap){packed_source, 8, 1, 32, VDI_PACKED_LE};
    dst = (struct vdi_bitmap){packed_destination, 8, 1, 32, VDI_PACKED_LE};
    blit = (struct vdi_blit){0, 0, 0, 0, 2, 1, 3, 0, 0, 0};
    vdi_bitmap_copy(&src, &dst, &blit);
    for (i = 0; i < (int)sizeof(packed_source); i++)
        if (packed_source[i] != packed_destination[i]) failures++;

    source[0] = 0xaaaa; source[1] = 0xbbbb;
    source[2] = 0xcccc; source[3] = 0xdddd;
    src = (struct vdi_bitmap){(unsigned char *)source, 2, 2, 2, VDI_PLANAR_STANDARD};
    dst = (struct vdi_bitmap){(unsigned char *)destination, 4, 2, 2, VDI_PLANAR_DEVICE};
    vdi_bitmap_transform(&src, &dst);
    if (destination[0] != 0xaaaa || destination[1] != 0xcccc ||
        destination[2] != 0xbbbb || destination[3] != 0xdddd) failures++;
    for (i = 0; i < 4; i++) source[i] = 0;
    vdi_bitmap_transform(&dst, &src);
    if (source[0] != 0xaaaa || source[1] != 0xbbbb ||
        source[2] != 0xcccc || source[3] != 0xdddd) failures++;
    return failures;
}

#ifdef VDI_CONTRACT_HOST_TEST
int main(void)
{
    return vdi_contract_checks();
}
#endif
