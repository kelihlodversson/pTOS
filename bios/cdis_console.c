/* Kernel-owned fullscreen console surface. SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "cdis_console.h"
#include "cdis_copy.h"
#if CONF_WITH_CUIS
#include "../aes/cuis_input.h"
#if CONF_WITH_VIRTIO_GPU
#include "cdis_cursor.h"
#endif
#endif
#include <aspace_types.h>
#include "console_state.h"
#include "kowner.h"
#include "screen.h"
#include "string.h"
#if CONF_WITH_MULTITHREADING
#include "../bdos/native_sched_backend.h"
#endif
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
static volatile BOOL scanout_running;

BOOL cdis_scanout_running(void) { return scanout_running; }

void cdis_slice_start(CDIS_SLICE *slice, BOOL scheduled)
{
    slice->scheduled = scheduled;
    slice->tick = (ULONG)hz_200;
    /* Bound IRQ work by bytes, independently of the mode's pitch. */
    slice->bytes_left = 64UL * 1024;
}

BOOL cdis_slice_continue(CDIS_SLICE *slice, ULONG bytes_written)
{
#if CONF_WITH_MULTITHREADING
    if (slice->scheduled) {
        native_sched_service_irq();
        return (ULONG)hz_200 == slice->tick;
    }
#endif
    if (bytes_written >= slice->bytes_left) return FALSE;
    slice->bytes_left -= bytes_written;
    return TRUE;
}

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

static void console_copyout(BOOL scheduled)
{
    UBYTE *screen;
    CDIS_SLICE slice;
    uintptr_t irq = kowner_irq_save();
    if (!terminal.base || !terminal.visible || terminal.emergency) goto done;
#if CONF_WITH_VIRTIO_GPU
    if (!virtio_gpu_transfer_idle()) goto done;
#endif
    if (!terminal.copying) {
        if (!terminal.dirty) goto done;
        terminal.dirty = FALSE;
        terminal.copying = TRUE;
        terminal.row = 0;
    }
    screen = CONST_CAST(UBYTE *, physbase());
    if (!screen) goto done;
#if CONF_WITH_VIRTIO_GPU && CONF_WITH_CUIS
    /* Hiding the desktop cursor can defer restoring its saved pixels
     * while a transfer reads scanout. Restore them before painting. */
    cdis_cursor_refresh();
#endif
    cdis_slice_start(&slice, scheduled);
    do {
        cdis_console_copy_area(screen, 0, terminal.row, terminal.width, 1);
        if (++terminal.row == terminal.height) {
            terminal.copying = FALSE;
            break;
        }
        if (!cdis_slice_continue(&slice, terminal.pitch) || !terminal.copying ||
            terminal.emergency || screen != physbase()) break;
#if CONF_WITH_VIRTIO_GPU
        if (!virtio_gpu_transfer_idle()) break;
#endif
    } while (TRUE);
done:
    kowner_irq_restore(irq);
}

void cdis_console_frame(void)
{
    if (cdis_scanout_running()) return;
    console_copyout(FALSE);
}

void cdis_scanout_run(void)
{
    /* The scheduler enters masked. A checkpoint may service an IRQ, but
     * that IRQ must leave both display continuations to this invocation. */
    scanout_running = TRUE;
#if CONF_WITH_CUIS
    cuis_compose_run();
#endif
    console_copyout(TRUE);
    scanout_running = FALSE;
}
