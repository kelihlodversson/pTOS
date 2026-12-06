/* Kernel Core Display Interface Services. SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "cdis.h"
#include "cdis_service.h"
#include "gemerror.h"
#include "kproc.h"
#include "screen_mode.h"
#if CONF_WITH_CDIS_SURFACES
#include "fs.h"
#include "ram_xfs.h"
#include "xfs.h"

/* Kept on the open file description so every alias observes one immutable
 * layout. XFS releases the enclosing allocation at its final reference. */
typedef struct {
    XFS_FILE file;
    CDIS_SURFACE surface;
} CDIS_FILE;
static const char surface_type;

static LONG create_surface(ULONG buffer, ULONG bytes)
{
    CDIS_LAYOUT layout;
    CDIS_FILE *surface;
    LONG rc;

    if (bytes != sizeof(layout)) return ERANGE;
    rc = kproc_copy_from_user_checked(&layout, buffer, sizeof(layout));
    if (rc < 0) return rc;
    if (layout.format != CDIS_XRGB8888_LE) return EOPNOTSUPP;
    if (!layout.width || !layout.height || layout.width > INT32_MAX / 4 ||
        layout.stride < layout.width * 4 || (layout.stride & 3) ||
        layout.height > INT32_MAX / layout.stride)
        return EINVAL;
    surface = ptos_xfs_alloc(sizeof(*surface));
    if (!surface) return ENSMEM;
    *surface = (CDIS_FILE){0};
    surface->surface.layout = layout;
    surface->surface.bytes = layout.stride * layout.height;
    rc = ram_xfs_init_fixed(&surface->file, surface->surface.bytes, &surface_type);
    if (rc < 0) {
        ptos_xfs_free(surface);
        return rc;
    }
    surface->surface.generation = rc;
    rc = xfs_publish_file(&surface->file, FALSE, GEMDOS_FD_CLOEXEC);
    if (rc < 0) xfs_close_file(&surface->file);
    return rc;
}

static LONG surface_info(ULONG fd, ULONG buffer, ULONG bytes)
{
    FS_HANDLE handle;
    CDIS_SURFACE snapshot;

    if (bytes != sizeof(snapshot)) return ERANGE;
    if (fd >= NUMHANDLES || fs_handle_lookup((WORD)fd, &handle) != E_OK ||
        handle.bios || !ram_xfs_fixed_type(handle.slot->f_xfs, &surface_type))
        return EIHNDL;
    /* Copyout can fault. Do not retain a borrowed descriptor across it. */
    snapshot = ((CDIS_FILE *)handle.slot->f_xfs)->surface;
    snapshot.content_revision = ram_xfs_collect_changes(handle.slot->f_xfs);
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
