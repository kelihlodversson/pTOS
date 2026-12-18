/* Kernel Core Display Interface Services. SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "cdis.h"
#include "cdis_service.h"
#include "gemerror.h"
#include "kproc.h"
#include "screen_mode.h"
#include "string.h"
#if CONF_WITH_CDIS_SURFACES
#include "fs.h"
#include "kowner.h"
#include "ram_xfs.h"
#include "xfs.h"

/* Kept on the open file description so every alias observes one immutable
 * layout. XFS releases the enclosing allocation at its final reference. */
struct cdis_image {
    XFS_FILE file;
    CDIS_SURFACE surface;
    struct cdis_image *deferred_next;
    ULONG frame_pins;
    ULONG deferred_references;
};
static const char surface_type;
static CDIS_IMAGE *deferred_images;

static LONG create_surface(ULONG buffer, ULONG bytes)
{
    CDIS_LAYOUT layout;
    CDIS_IMAGE *surface;
    LONG rc;

    if (bytes != sizeof(layout)) return ERANGE;
    rc = kproc_copy_from_user_checked(&layout, buffer, sizeof(layout));
    if (rc < 0) return rc;
    if (layout.format != CDIS_XRGB8888_LE && layout.format != CDIS_MASKED_RGB8888_LE &&
        layout.format != CDIS_INVERT_MASK_LE) return EOPNOTSUPP;
    if (!layout.width || !layout.height || layout.width > INT32_MAX / 4 ||
        layout.stride < layout.width * 4 || (layout.stride & 3) ||
        layout.height > INT32_MAX / layout.stride)
        return EINVAL;
    surface = ptos_xfs_alloc(sizeof(*surface));
    if (!surface) return ENSMEM;
    *surface = (CDIS_IMAGE){0};
    surface->surface.layout = layout;
    surface->surface.bytes = layout.stride * layout.height;
    rc = ram_xfs_init_fixed(&surface->file, surface->surface.bytes, &surface_type);
    if (rc < 0) {
        ptos_xfs_free(surface);
        return rc;
    }
    surface->surface.generation = rc;
    rc = xfs_publish_file(&surface->file, FALSE, GEMDOS_FD_CLOEXEC, INT32_MAX);
    if (rc < 0) xfs_close_file(&surface->file);
    return rc;
}

static CDIS_IMAGE *lookup_surface(ULONG fd)
{
    FS_HANDLE handle;
    if (fd > INT32_MAX || fs_handle_lookup((PROCESS_FD)fd, &handle) != E_OK ||
        handle.bios || !ram_xfs_fixed_type(handle.slot->f_xfs, &surface_type))
        return NULL;
    return (CDIS_IMAGE *)handle.slot->f_xfs;
}

LONG cdis_image_acquire(ULONG fd, CDIS_IMAGE **result)
{
    CDIS_IMAGE *image = lookup_surface(fd);
    if (!image) return EIHNDL;
    if (!xfs_hold_file(&image->file)) return EAGAIN;
    *result = image;
    return E_OK;
}

/* The compositor holds these pins with IRQs masked. Reuse an existing
 * XFS reference if the image is detached before the frame has finished. */
void cdis_image_pin(CDIS_IMAGE *image)
{
    image->frame_pins++;
}

void cdis_image_unpin(CDIS_IMAGE *image)
{
    image->frame_pins--;
}

static void defer_reference(CDIS_IMAGE *image)
{
    if (!image->deferred_references++) {
        image->deferred_next = deferred_images;
        deferred_images = image;
    }
}

void cdis_image_retire(CDIS_IMAGE *image)
{
    uintptr_t irq = kowner_irq_save();
    defer_reference(image);
    kowner_irq_restore(irq);
}

void cdis_image_release(CDIS_IMAGE *image)
{
    uintptr_t irq;

    if (!image) return;
    irq = kowner_irq_save();
    if (image->frame_pins && !image->deferred_references) {
        defer_reference(image);
        kowner_irq_restore(irq);
        return;
    }
    kowner_irq_restore(irq);
    xfs_close_file(&image->file);
}

void cdis_reap_images(void)
{
    CDIS_IMAGE **link, *image;
    uintptr_t irq;
    ULONG references;

    /* XFS final close and RAMFS reclamation run in task context, never in
     * the strip renderer. A rebound image may have been pinned again. */
    for (;;) {
        irq = kowner_irq_save();
        for (link = &deferred_images; *link && (*link)->frame_pins;
             link = &(*link)->deferred_next) ;
        image = *link;
        if (image) {
            *link = image->deferred_next;
            image->deferred_next = NULL;
            references = image->deferred_references;
            image->deferred_references = 0;
        }
        kowner_irq_restore(irq);
        if (!image) return;
        while (references--) xfs_close_file(&image->file);
    }
}

void cdis_image_size(const CDIS_IMAGE *image, ULONG *width, ULONG *height)
{
    *width = image->surface.layout.width;
    *height = image->surface.layout.height;
}

ULONG cdis_image_revision(CDIS_IMAGE *image)
{
    return ram_xfs_content_revision(&image->file);
}

BOOL cdis_image_covers(const CDIS_IMAGE *image, ULONG width, ULONG height)
{
    return image && image->surface.layout.width >= width &&
           image->surface.layout.height >= height;
}

BOOL cdis_image_is_opaque(const CDIS_IMAGE *image)
{
    return image->surface.layout.format == CDIS_XRGB8888_LE;
}

BOOL cdis_image_is_invert(const CDIS_IMAGE *image)
{
    return image->surface.layout.format == CDIS_INVERT_MASK_LE;
}

/* Return the first run with a common coverage value. Sample a bounded
 * number of pixels while IRQs are masked, using the existing RAMFS read. */
ULONG cdis_image_coverage(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG count, BOOL *opaque)
{
    const CDIS_LAYOUT *layout = &image->surface.layout;
    UBYTE pixels[64 * 4];
    ULONG i, offset;
    *opaque = TRUE;
    if (cdis_image_is_opaque(image)) return count;
    if (x >= layout->width || y >= layout->height) {
        *opaque = FALSE;
        return count;
    }
    if (count > layout->width - x) count = layout->width - x;
    if (count > sizeof(pixels)/4) count = sizeof(pixels)/4;
    offset = y * layout->stride + x * 4;
    if (xfs_read_at(&image->file,offset,pixels,count*4) != (LONG)(count*4)) {
        *opaque = FALSE;
        return count;
    }
    *opaque = pixels[3] != 0;
    for (i = 1; i < count && (pixels[i*4+3] != 0) == *opaque; i++) ;
    return i;
}

/* Kernel-only scanout. Fixed RAMFS reads never allocate or fault. Pixels
 * outside a smaller backing after a resize are opaque black. */
void cdis_image_span(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG count,
                     UBYTE *destination, UBYTE format)
{
    const CDIS_LAYOUT *layout = &image->surface.layout;
    ULONG available = 0, offset, i;
    ULONG unit = format == SCREEN_PIXEL_RGB565 ? 2 : 4;
    UBYTE pixels[64 * 4];
    if (y < layout->height && x < layout->width) {
        available = layout->width - x;
        if (available > count) available = count;
    }
    if (available < count)
        memset(destination + available * unit, 0, (count - available) * unit);
    if (!available) return;
    offset = y * layout->stride + x * 4;
    if (format == SCREEN_PIXEL_XRGB8888) {
        xfs_read_at(&image->file, offset, destination, available * 4);
        return;
    }
    while (available) {
        ULONG n = available < sizeof(pixels)/4 ? available : sizeof(pixels)/4;
        xfs_read_at(&image->file, offset, pixels, n * 4);
        for (i = 0; i < n; i++) {
            UBYTE *p = pixels + i * 4;
            UWORD value = ((p[2] & 248U) << 8) | ((p[1] & 252U) << 3) | (p[0] >> 3);
            memcpy(destination, &value, sizeof(value));
            destination += unit;
        }
        offset += n * 4;
        available -= n;
    }
}

static LONG surface_info(ULONG fd, ULONG buffer, ULONG bytes)
{
    CDIS_IMAGE *image;
    CDIS_SURFACE snapshot;

    if (bytes != sizeof(snapshot)) return ERANGE;
    image = lookup_surface(fd);
    if (!image) return EIHNDL;
    /* Copyout can fault. Do not retain a borrowed descriptor across it. */
    snapshot = image->surface;
    snapshot.content_revision = ram_xfs_collect_changes(&image->file);
    return kproc_copy_to_user_checked(buffer, &snapshot, sizeof(snapshot));
}
#endif

LONG cdis_service(ULONG operation, ULONG buffer, ULONG bytes, ULONG fd)
{
    SCREEN_MODE_DESC mode;
    CDIS_DISPLAY info;

#if CONF_WITH_CDIS_SURFACES
    if (operation == CDIS_SURFACE_CREATE)
        return create_surface(buffer, bytes);
    if (operation == CDIS_SURFACE_INFO)
        return surface_info(fd, buffer, bytes);
#else
    (void)fd;
#endif
    if (operation != CDIS_DISPLAY_INFO)
        return EINVFN;
    if (bytes != sizeof(info))
        return ERANGE;
    screen_get_current_mode_desc(&mode);
    if (!mode.width || !mode.height || mode.layout != SCREEN_LAYOUT_PACKED ||
        mode.color_model != SCREEN_COLOR_TRUECOLOR)
        return EUNDEV;
    info.width = mode.width;
    info.height = mode.height;
    return kproc_copy_to_user_checked(buffer, &info, sizeof(info));
}
