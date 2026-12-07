# Userspace VDI cutover (#1110)

Baseline `733058edf2ef9041e82ce64cf9c41b6be9a64e9e` includes the shared
library, native compatibility entry points and independent CDIS console
from #1126. It still builds and uses the legacy kernel renderer.

## Private x32 service inventory

| Class 0x100 operation | Baseline consumers | Disposition |
| --- | --- | --- |
| OPEN, CLOSE, CHECK | Old x32 client, libaes workstation lifecycle | Migrated to libvdi. Workstations retain caller-authorized CDIS mappings or a scoped render context. |
| LINE, CLIP, COLOR, DRAW | x32 client, libaes object draw and layout | Migrated to native VDI dispatch and direct userspace capability queries. |
| PIXEL | x32 client and native VDI contract tests | Migrated to VDI readback from the active authorized target. Composed output is sampled externally by the native menu regression. |
| VECTOR | x32 client and user callback tests | Replaced by the shared native typed callback service for timer and routed pointer exchange. |
| SCREEN_COPY | File selector and legacy scanout callers | Migrated to scoped VDI raster copy within an authorized target. |
| SCREEN_BUFFER | Menu, popup, file selector and alert fallbacks | Replaced by temporary CDIS layers over retained surfaces. |

The old x32 static VDI client, ELF import resolver and private syscall
class are removed. Native clients link libvdi.so through the regular ELF
interpreter. The complete legacy kernel VDI source tree and its Kconfig
selections are removed. Native m68k TRAP #2 still routes CDIS and
process-local compatibility handlers, and Line-A still uses generic
exception delivery. The kernel retains BIOS timers, hardware input,
display setup, CDIS composition and its independent console.

## ABI decisions

The public VDI entry remains `vdi(VDIPB *)` with the original GEM parameter
arrays. Native clients link the ELF exports in `libvdi.so` or `libvdif.so`.
This supersedes the proposed kernel `vdi:` imports in #314. Workstation and
raster operations use caller-local parameters and explicit render targets,
superseding the kernel-global parameter-block refactor in #325.

The CDIS entry points from #912 and the native records are documented in
[doc/cdis.txt](cdis.txt). Native drivers export `ptos_vdi_driver`; that
manifest and its callbacks form the separate driver ABI. libaes uses the
reduced CUIS ownership and event contract from #915. Window backings are CDIS
descriptors and userspace rendering uses mapped memory.

### Off-screen workstations and direct window buffers

The EdDI bindings in GEMlib describe the historical `v_opnbm`, `v_clsbm`
and `vq_scrninfo` exchanges, including the screen pointer and scanline
format information in EdDI 1.1. libvdi implements packed bitmap
workstations for supported MFDBs, explicit stride, data ownership and
per-workstation clipping. It also implements the individual NVDI font
extensions in the opcode inventory below.
The compositor's scanout address is kernel-owned. Native direct drawing
uses an authorized window descriptor and an explicit surface and redraw
scope. Future native desktop ports can reuse these bindings and retain
the current authorization, resize and mapping-lifetime rules. Additional
EdDI/NVDI compatibility calls need their own ABI and format validation.
[GEMlib bitmap open](../lib/gemlib/n_v_opnbm.c) · [GEMlib screen information](../lib/gemlib/n_vq_scrninfo.c)

## Rendering inventory

| Operations | Baseline libvdi coverage | Migration and kernel dependencies |
| --- | --- | --- |
| Physical and virtual open/close, bitmap workstations, ASSIGN.SYS, capability inquiries | Registry, loadable modules, packed bitmap MFDB and limited dimensions/capabilities | Retain registry and module loading. Replace framebuffer identity with scoped surface selection. Reconcile capability tables with implemented operations. |
| Clear, clip, writing modes, colour set/query and pen selection | Clip, four writing modes and fixed 16-pen selection on bitmap targets | Reuse palette mapping and truecolor pseudo-palette rules from `vdi_col.c`. Clear and all writes respect target authorization. |
| Polylines, line type, width, end caps, user pattern, markers and inquiries | Solid one-pixel polylines | Migrate patterns, clipping, wide-line joins and marker shapes from `vdi_line.c` and `vdi_marker.c` away from workstation and Line-A globals. |
| Bar, filled rectangle/polygon, interior, hatch, fill pattern, perimeter and inquiries | Solid bar and rectangle | Migrate span and pattern logic in `vdi_fill.c` and the truecolor backends. Preserve GEM pattern phase in screen coordinates. |
| GDP arcs, pie slices, circles, ellipses, rounded rectangles, justified text and Béziers | GDP bar | Curves, rounded boxes and justification reuse the original geometry and spacing. Bézier GDP was disabled in the retained baseline. |
| Opaque and transparent raster copy, MFDB transform, pixel readback | Bitmap open and Line-A pixel primitives | Reuse the buffer ROP, planar word addressing and transform in `vdi_user_raster.c`. Separate its transport request from the algorithm. Add clipped, overlap-safe and stride-aware target operations, including monochrome icons on truecolor. |
| Bitmap text, height, point, face, alignment, width, extent and effects | Fixed ST 8×16 glyphs at left/baseline alignment | Reuse font tables, glyph/metric logic and text effects in `vdi_text.c` and `vdi_textblit.c`. Replace implicit font and scratch state with workstation state. |
| GDOS, Unicode, scalable font selection/rasterization and inquiries | Pending at baseline | The font catalog, size cache, Unicode glyph pages, font metadata, kerning and configured system face run in libvdi. FreeType is a native shared dependency. |
| Mouse form, show/hide, input inquiries and vectors | Pending | libvdi uses CUIS for pointer form, visibility, position, locator and routed keyboard input on x32, ARM and classic m68k. Standalone builds without CUIS use the BIOS for string input. Typed callbacks deliver timer, button, motion, cursor and wheel events from supported devices. |
| Atari Line-A | A000–A005 with per-image state and scoped mappings | A006 uses polygon scanlines, A008 uses the bitmap glyph renderer, A009–A00B use CUIS for cursor visibility and form, A00E shares MFDB copies with the historical packed pattern behaviour, and A00F shares contour filling. OrthoTOS retains trap and continuation handling. Raw planar blitter frames and legacy cursor save-under and sprites remain outside the truecolor coverage. |

Deferred from truecolor acceptance are historical planar framebuffer
virtualization, heterogeneous display surface formats (#1111), hardware
acceleration (#1127), full NVDI/EdDI, complete loader lifecycle (#1128),
full PTY support, ARM/m68k AES desktop integration (#898) and the emulated
AES environment (ParaTOS #6). Buffer-format support needed for existing
GEM MFDB icons and images remains part of the cutover.

## Integration and retirement

- libaes opens a native screen workstation for each rendering context.
  Layout queries, object drawing, frames and USERDEF drawing use libvdi.
  Forms, alerts, the file selector, popups and menus use temporary CDIS
  layers over the retained scene. Menu backing follows CUIS menu ownership.
  Menu item state changes repaint the open dropdown when it contains the
  item. Changes to closed dropdowns take effect when they are next drawn.
  Tracking outlines use a bounded inversion mask that CDIS applies to the
  visible scene. The cursor sprite follows authorized CUIS input routing.
- The desktop background has its own CDIS surface. Every open composited
  window has a separate backing. EmuDesk ordinary VDI calls share the scoped
  redraw context selected by the AES visible-rectangle protocol.
- ParaTOS uses the native libvdi adapter on x32 and ARM. The guest marshaller
  translates big-endian arrays and MFDB data, and the adapter encodes
  native MFDB pointers at GEM control word seven. The launcher delegates a
  CDIS surface descriptor. Library workstations retain independent mapping
  references through guest execution. OrthoTOS preserves the native legacy
  trap frame around its libvdi dispatch.
- BIOS console rendering selects locale bitmap fonts and uses its own CDIS
  backing. BIOS and hardware input query the screen-mode descriptor, and
  the kernel no longer carries the legacy Line-A raster state. Before CDIS
  starts, VT52 writes to the hardware scanout. Panic
  output detaches the surface without allocation or compositor scheduling.
  The scene regression exercises fullscreen takeover and desktop restoration
  after normal exit and fault.
- FreeType builds and ships as libft2.so, with the matching libft2f.so
  variant for the m68k fastcall libvdi. Kernel builds exclude FreeType and
  outline font discovery. The configured system font is resolved by libvdi.

## Mapped render targets

The libvdi screen rasterizer and native Line-A driver share a packed
render target and a CDIS mapping path. The native workstation fixture
draws with one workstation into two overlapping placements, checks
each backing and its row padding independently, and exercises mapping
lifetime after the surface descriptors close. This validates explicit
target selection at library level. `vdi_open_surface()` also binds a
physical workstation and its virtual children to a retained mapping for
ordinary `vdi()` dispatch. Each handle keeps logical display dimensions.
Its redraw clip can narrow access to the mapped target and remains in
force when a client disables ordinary VDI clipping. The virtual
workstation can outlive both the original mapping reference and the
physical workstation. `vdi_open_context()` lets the redraw owner keep
one workstation across successive surface selections. A selection keeps
its mapping, logical origin and clip until its matching scope ends. A
nested selection restores the preceding one on exit. The x32 AES native
workstation binding gives every window its own mapped backing. Within
an update section, `WF_FIRSTXYWH` and `WF_NEXTXYWH` select the window and
the corresponding clip for ordinary libvdi calls, AES painting and
USERDEF callbacks. Move preserves backing pixels. Resize and close revoke
affected redraw scopes before the old backing is released. The native
CDIS scene test exercises overlapping AES windows on a single virtual
workstation, including nested redraws, callbacks, move, resize and close.
Oversized windows keep a viewport that covers the visible area. When it
moves, libvdi copies the overlap and CUIS places the new backing at its
offset within the existing window geometry.
Redraw ownership is scoped to the current native thread. CUIS releases a
retired thread's admission and overlays, and libaes clears abandoned
userspace mappings when a live thread next acquires the redraw lease.
A standalone mapped window can present before any desktop registers a
background. CDIS uses the retained console backing for exposed strips
and restores ordinary console scanout when the last window closes.
Applications link libvdi.so and select their own render destinations via
the native surface or AES redraw interfaces. The old scanout client and
its syscall class have been removed.

ARM and classic m68k can enable `CONF_WITH_CUIS` on builds with CDIS,
private address spaces and `Fpoll_time64`. The virt-ARM and virt-m68k
address-space presets enable it and continue to boot the console. Both call the same CUIS
dispatcher as x32. ARM uses SVC 23 and m68k uses TRAP #2 with D0 set
to the `CUIS` selector. The 32-bit transports copy six native-endian
64-bit arguments from the caller before dispatch. CUIS runs the common
composition tick from the native VBL on these architectures. ARM write
tracking re-arms the watched page permission; m68k samples and clears
the MMU modified bit. Both feed generic backing-page dirty state into
the existing compositor.

The caller-local MFDB raster engine moved from the x32 client to libvdi.
It handles opaque copies, planar transforms, monochrome
transparent copies into packed truecolor or monochrome, and screen-form
copies on a mapped target. Native tests verify clipped blits and readback
with a nonzero origin and padded rows. Screen MFDBs resolve only to the
supplied target. ParaTOS preserves the full MFDB row stride while translating guest pixel data.

The native palette starts with the existing truecolor defaults. The
workstation implements 256 pens, requested and realized colour inquiries,
and palette-index pixel readback. The packed raster uses the shared GEM
line styles, fill patterns and hatch data. Line-A rectangle and scanline
fills use the same userspace primitive. Filled polygons share scanline
geometry with GEM's existing renderer. GDP bars, circles, ellipses, arcs
and pie slices reuse the same fill and line routines and original fixed-point
curve table. Rounded boxes and filled rounded boxes use the same five
fixed-point corner samples as the legacy VDI. Polymarker uses the
original six GEM shapes. Wide polylines support square and round ends
with the shared circle and perpendicular offset geometry. Arrowheads
reuse the legacy endpoint geometry under the same clipping rules.

System bitmap text now uses the shared ST 6×6, 8×8 and 8×16 glyph data
and the existing fixed-point scaling rules. Native workstations provide
height, point size, alignment, extent and font metrics, and render
bold, light and underlined text. Bitmap text supports the baseline Atari,
BICS, UCS-2 and UTF-16 mapping rules. UTF-16 surrogate pairs consume one
glyph, including the bitmap fallback glyph for unmapped characters.
Bitmap glyphs support the four GEM text orientations and report rotated
extents. GDP justified bitmap text shares the legacy adjustment and
rounding rules for character and word spacing. The native GDOS scans the
boot drive’s `GEMSYS/FONTS` directory and supports TrueType, OpenType and
collections. It assigns stable face IDs, retains selected sizes and maps
Unicode pages to the shared packed rasterizer. `GEMSYS/PTOS.INF` can select
a monospaced system face for VDI with `SYSTEMFONT=NAME.TTF`. Its glyphs
keep the 8×8 and 8×16 cell geometry, with ROM bitmap fallback for glyphs
missing in the configured font. FreeType is linked as `libft2.so`, with an
ABI-matched `libft2f.so` for m68k fastcall. The library names fit the
loader's 8.3 dependency rule. Builds with libvdi stage `LIBFT2.SO` in
`GEMSYS/LIB/<arch>` alongside `LIBVDI.SO`. The m68k build also stages
`LIBFT2F.SO` alongside `LIBVDIF.SO`. In a configured build, the standalone
FreeType targets are `obj/libvdi/libft2.so` and `obj/libvdi/libft2f.so`.
GDOS snapshots each font file into process memory and closes its
descriptor before FreeType reads the tables. The cache keeps that
snapshot while the face is live. This preserves the old memory stream's
performance on filesystems where seeking and reading dozens of small
font tables would require separate system calls. Other FreeType clients
that open a file stream get close-on-exec at descriptor publication.

The x32 scene regression paints its background and two overlapping
same-process windows through ordinary `vdi()` dispatch. It checks the
original scanout colours, console takeover and restoration after normal and fault exit,
and composition after a direct mapped CPU write. Two independent GEM
processes also paint overlapping windows. It checks that
masked truecolor layers reveal the underlying pixels, present while the
owner holds the display lock, and are reclaimed on its release.
In a standalone scene, repainting a window preserves its unchanged neighbor
on the same console scanlines.

### Opcode status

The following tracks dispatch in native libvdi. Production x32 EmuDesk
uses libvdi for its CDIS background, window content and decorations. RCS
links to that same library and passes the x32 resource edit and golden
round-trip regression. Native modal layers and their scoped copies use
the same compositor as the desktop and ordinary windows. The native
regression exercises bitmap and mapped CDIS targets.

| Status | Opcode and operation |
| --- | --- |
| Native registry | 1/2 physical and 100/101 virtual and bitmap workstation lifetime |
| Native target drawing | 3 clear, 6 narrow and wide polyline, 7 marker, 8 bitmap text, 9 polygon, 103 contour fill, 11/1–10 GDP bar, curves and justified bitmap text, 114 filled rectangle |
| Native drawing state | 14 palette, 15–17 line style, width and pen, 18–20 marker state, 22–25 text and fill pens/patterns, 32 writing mode, 104 perimeter, 108 square, round and arrowed ends, 112/113 custom patterns, 129 clipping |
| Native inquiries | 26 palette, 35–37 line, marker and fill, 38 text attributes, 102 extended capabilities, 105 pixel readback, 116/117 extent and width, 130/131 face name and metrics |
| Native bitmap text | 12 height, 13 rotation, 21 face, 39 alignment, 107 point, 236 character maps |
| Native MFDB | 109 opaque copy, 110 transform, 121 monochrome transparent copy into packed or monochrome |
| Bitmap text effects | 106 follows the classic five style bits, including skew and one-pixel outlines |
| Native user vectors | 118 and 125–127 through the typed callback service on x32, ARM and classic m68k, plus 134 for a supported wheel event producer |
| Userspace input | 30/31 logical choice and string input, 33/115 workstation input modes, 128 keyboard modifiers, 28/111/122/123/124 CUIS locator, pointer form, visibility and position on x32, ARM and classic m68k |
| Native scalable fonts | 12/21/107 height, face and point size, 116/117 extent and width, 119/120 GDOS font lifetime, 130 name and format, 190 character index, 236 character maps, 246 integer point size, 251/255 cache flush, capacity and live allocation accounting |
| Native extended font operations | 231 width, 239 glyph advance reply, 240 logical and positioned extents, 241 text and explicit glyph offsets, 245 error variable, 246 fixed-point height, 247 rotated advance, 252 fixed-point width, 253 scalable slant |
| Native font metadata | 229 size-bounded XFNT_INFO, 230 font lookup and selection, 232 virtual Speedo header and path, 254 BICS table |
| Native kerning | 234/235/237 track and pair queries and settings. Extents and rendering share FreeType pair lookup and fractional track spacing. |
| Historical font limitations | 243 reports zero outline points and 249/250 report failure without cache files, matching the legacy results. |
| Native console escape integration | 5/1–17 use BIOS console, raw character output and existing XBIOS printer delegation. 5/18–19 use CUIS pointer visibility. The fullscreen console lease remains under CUIS. |
| Baseline no-ops | 4, 10, 27, 29, 34, 132, 133, 233, 238, 242, 244, 248. Disabled Bézier GDP subcode 13 is outside current baseline coverage. |

## Verification

Run the workstation and module fixtures, `make test-cdis-scene`, CUIS and
desktop native suites, RCS editing and golden round-trip, OrthoTOS and
ParaTOS native compatibility, hosted sanitizers and full Build and
Amiberry CI. Verify two windows owned by one process as well as independent
processes, window replacement and process-fault cleanup, unobscured and
occluded redraws, modal surfaces and console takeover. Verify direct CPU
writes and idle clean surfaces separately. Use the Hatari pBench drawing
workloads to time native libvdi. Keep the emulator configuration with each
report.

The `Native libvdi and CDIS scanout` CI job also runs the scene fixture on
virt-ARM and virt-m68k with CUIS enabled. Both m68k kernel configurations
run the fixture with standard and fastcall userspace libraries.
The fixture runs the configured driver client in an independent process
and checks discovery, dependency binding, invalid assignments, removal
while a workstation is live, teardown and subsequent reload.
It checks native VDI drawing on a window surface, routes pointer and keyboard
input to that window, observes a direct mapped write on the QEMU scanout,
and checks console restoration after closing the mapped window. It verifies
fullscreen VT52 takeover and restoration of the mapped window after both
normal exit and an unhandled fault, without repainting the window. It also
checks cursor form, nested hide/show and reset on the presented pixels.
The probe uses VDI on ARM and the same Line-A adapter that OrthoTOS uses on
m68k. It checks that a second managed thread can open its own render scope
but cannot close the first thread’s scope.

The same job verifies typed timer, button, motion, cursor and VirtIO
wheel delivery. The timer interrupts a userspace loop, checks the
callback syscall allowlist, and uses the returned chain thunk. A separate
child deliberately stalls in its timer callback. The watchdog retires
the child, after which the parent runs the scene and restores the
console. The m68k probe uses the legacy packed timer word and mouse
D0/D1 register ABI with both userspace and kernel calling conventions.
An independent callback probe verifies interrupted FP0 preservation with
the 68881 and 68882 in Hatari and the 68040 in QEMU. The Amiberry FPU matrix
also runs this probe, including its 68060 lane. Pending FPU exception frames
are restored without entering the callback.

The regular native regression also runs CUIS endpoint retirement, stream
ownership, observed child completion and cancellation of admitted waits on
both virtual machines through their normal syscall bindings.

`make orthotos-boot-test` checks the virt-m68k kernel symbol table for
the retired entry points, workstation and blitters and for FreeType.
With CDIS enabled it runs the native OrthoTOS VDI, GDOS and Line-A
fixtures through libvdi. A classic PRG registers a timer vector through
TRAP #2 and receives it on a process-owned callback stack while running
on its TPA stack. The same fixture then exercises staged launch and
`Pexec(200)`. Image commit revokes the old callback registrations before
publication and retires them with the old image.
It also runs the headless fixture with no graphics shared library.
The native QEMU regression repeats the suite with `SYSTEMFONT` configured
and verifies the rendered glyph through the CDIS workstation test.
The existing system-font, scalable-font and GDOS suites now link libvdi
and draw into a private mapped surface. The scalable-font pixel goldens
and cache lifetime assertions are exercised through the native interface.

The pristine master Build had a pre-existing virt-m68k VFAT failure.
FAT12 and FAT16 passed. The FAT32 probe reported
`XFS FreeMiNT native VFAT: FAIL (-10)`.
A local boot of the same kernel baseline passed the FAT12, FAT16 and FAT32
probes with the workspace toolchain and QEMU.
[Baseline job](https://github.com/kelihlodversson/pTOS/actions/runs/47654002204/job/146096152130)

### Emulator timings

The pBench acceptance job runs the seven drawing workloads on Hatari's
68030 and 68040 MMU Falcon profiles. It links the production libvdi and
draws into a private 640×480 packed CDIS surface. It checks that every
workload reports a time and the full operation count. The graphical pBench
tests that require native AES and routed input can be run on m68k as part
of #898. The native CDIS scanout fixtures exercise composition and input
independently. See [pBench](pbench.txt) for the reproduction commands.

A local QEMU TCG workload drew 80 frames on a 640×400 packed bitmap.
Each frame filled the bitmap, drew 40 line segments and rendered 320 bitmap
glyphs. Guest time came from the 200 Hz clock. The x32 guest took 1,295 ms
(16.2 ms/frame), ARM took 1,745 ms (21.8 ms/frame), and virt-m68k with an
emulated 68040 took 2,100 ms (26.3 ms/frame).

The x32 scene regression observed the changed scanout pixel 13 ms after
the host first saw the serial marker immediately before a mapped CPU
store. This sample includes QMP screenshot and observation overhead.
The native scene probe measured 383 ms on virt-ARM and 441–489 ms on
virt-m68k with the ARM and both m68k jobs running concurrently on one host.
These samples include completing the earlier scene strips and observing
the new pixel on the emulated VirtIO scanout.
Hosted CUIS also asserts that a stable scene emits zero new compositor
spans.
