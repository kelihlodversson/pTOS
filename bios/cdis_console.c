/* Kernel-owned fullscreen console surface. SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "cdis_console.h"
#include "cdis_copy.h"
#if CONF_WITH_VIRTIO_GPU && CONF_WITH_CUIS
#include "cdis_cursor.h"
#include "../aes/cuis_input.h"
#endif
#include <aspace_types.h>
#include "console_state.h"
#include "kowner.h"
#include "screen.h"
#include "string.h"
#if ARCH_X86_64
#include "pgtable.h"
#include "pmem.h"
#else
#include "pmem32.h"
#endif

/* Contiguous kernel address range for the existing VT52 scroll/memmove.
 * No user PTE or descriptor names these pages. The backing uses the native
 * packed scanout layout, including its stride. */
static struct {
    UBYTE *base;
    PADDR phys;
    ULONG pages, pitch, row;
    UWORD height, width;
    UBYTE format;
    BOOL started, visible, copying, emergency;
    volatile BOOL dirty;
} terminal;

static UBYTE *alloc_pixels(ULONG pages, PADDR *phys)
{
#if ARCH_X86_64
    *phys = x86_64_pmem_try_alloc_pages(pages, 0);
    return *phys == X86_64_PMEM_NONE ? NULL : (UBYTE *)(uintptr_t)(X86_64_PHYS_MAP_BASE + *phys);
#else
    *phys = pmem32_alloc(pages, 1);
    return *phys == PMEM32_NONE ? NULL : pmem32_virt(*phys);
#endif
}

static void free_pixels(PADDR phys, ULONG pages)
{
#if ARCH_X86_64
    x86_64_pmem_free_pages(phys, pages);
#else
    pmem32_free(phys, pages);
#endif
}

BOOL cdis_console_ready(void) { return terminal.base != NULL; }
UBYTE *cdis_console_target(void) { return terminal.base ? terminal.base : v_bas_ad; }

void cdis_console_written(void)
{
    /* Publish after the stores. A VBL interrupt during a glyph/scroll will
     * see this update at the latest on the following pass. */
    __asm__ volatile ("" ::: "memory");
    terminal.dirty = TRUE;
}

void cdis_console_visible(BOOL visible)
{
    uintptr_t irq = kowner_irq_save();
    if (visible || terminal.visible) {
        terminal.visible = visible;
        terminal.copying = FALSE;
        terminal.dirty = TRUE;
    }
    kowner_irq_restore(irq);
}

void cdis_console_mode_changed(void)
{
    const SCREEN_MODE_DESC *mode = &bios_console.mode;
    ULONG bytes, pages = 0, old_pages;
    PADDR phys = 0, old_phys;
    UBYTE *base = NULL;
    uintptr_t irq, cursor_offset;

    if (!terminal.started || terminal.emergency) return;
    if (terminal.base && terminal.width == mode->width &&
        terminal.height == mode->height && terminal.pitch == mode->pitch &&
        terminal.format == mode->pixel_format) return;
    if (v_bas_ad && mode->width && mode->height && mode->layout == SCREEN_LAYOUT_PACKED &&
        mode->color_model == SCREEN_COLOR_TRUECOLOR &&
        (mode->pixel_format == SCREEN_PIXEL_XRGB8888 || mode->pixel_format == SCREEN_PIXEL_RGB565) &&
        mode->pitch && mode->height <= (UINT32_MAX - 4095) / mode->pitch) {
        bytes = mode->pitch * mode->height;
        pages = (bytes + 4095) / 4096;
        base = alloc_pixels(pages, &phys);
        if (base) memcpy(base, v_bas_ad, bytes);
    }
    irq = kowner_irq_save();
    old_pages = terminal.pages;
    old_phys = terminal.phys;
    cursor_offset = (uintptr_t)bios_console.cursor - (uintptr_t)cdis_console_target();
    terminal.base = base;
    terminal.phys = phys;
    terminal.pages = base ? pages : 0;
    terminal.width = mode->width;
    terminal.height = mode->height;
    terminal.pitch = mode->pitch;
    terminal.format = mode->pixel_format;
    terminal.copying = FALSE;
    terminal.dirty = TRUE;
    bios_console.cursor = cdis_console_target();
    if (cursor_offset < (uintptr_t)mode->pitch * mode->height)
        bios_console.cursor += cursor_offset;
    kowner_irq_restore(irq);
    if (old_pages) free_pixels(old_phys, old_pages);
}

void cdis_console_start(void)
{
    terminal.started = TRUE;
    terminal.visible = TRUE;
    cdis_console_mode_changed();
#if CONF_WITH_VIRTIO_GPU && CONF_WITH_CUIS
    if (terminal.base && virtio_gpu_present()) {
        PADDR phys;
        UBYTE *work = alloc_pixels(terminal.pages, &phys);

        if (work) cuis_set_composition_buffer(work, terminal.pitch * terminal.height);
    }
#endif
}

void cdis_console_emergency(void)
{
    /* The faulting code might hold a lock. Stop future scanout before
     * detaching, and leave the pages alone for the remainder of this boot. */
    UBYTE *base = terminal.base;
    terminal.emergency = TRUE;
    terminal.visible = FALSE;
    if (base) {
        uintptr_t offset = (uintptr_t)bios_console.cursor - (uintptr_t)base;
        terminal.base = NULL;
        bios_console.cursor = v_bas_ad;
        if (offset < terminal.pitch * terminal.height)
            bios_console.cursor += offset;
    }
}

void cdis_console_copy_area(UBYTE *screen, ULONG x, ULONG y, ULONG columns, ULONG rows)
{
    ULONG offset, unit, bytes;

    if (!terminal.base || !screen || x >= terminal.width || y >= terminal.height) return;
    if (rows > terminal.height - y) rows = terminal.height - y;
    if (columns > terminal.width - x) columns = terminal.width - x;
    unit = terminal.format == SCREEN_PIXEL_RGB565 ? 2 : 4;
    offset = y * terminal.pitch + x * unit;
    bytes = !x && columns == terminal.width ? terminal.pitch : columns * unit;
    cdis_copy_rows(screen + offset, terminal.base + offset, terminal.pitch, bytes, rows);
}

void cdis_console_frame(void)
{
    UBYTE *screen;
    ULONG rows;
    if (!terminal.base || !terminal.visible || terminal.emergency) return;
#if CONF_WITH_VIRTIO_GPU
    if (!virtio_gpu_transfer_idle()) return;
#endif
    if (!terminal.copying) {
        if (!terminal.dirty) return;
        terminal.dirty = FALSE;
        terminal.copying = TRUE;
        terminal.row = 0;
    }
    screen = CONST_CAST(UBYTE *, physbase());
    if (!screen) return;
#if CONF_WITH_VIRTIO_GPU && CONF_WITH_CUIS
    /* Hiding the desktop cursor can defer restoring its saved pixels
     * while a transfer reads scanout. Restore them before painting. */
    cdis_cursor_refresh();
#endif
    rows = terminal.height - terminal.row;
    if (rows > 32) rows = 32;
    cdis_console_copy_area(screen, 0, terminal.row, terminal.width, rows);
    terminal.row += rows;
    if (terminal.row == terminal.height) terminal.copying = FALSE;
}
