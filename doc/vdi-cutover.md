# Userspace VDI cutover (#1110)

Baseline `733058edf2ef9041e82ce64cf9c41b6be9a64e9e` includes the shared
library, native compatibility entry points and independent CDIS console
from #1126. It still builds and uses the legacy kernel renderer.

## Private x32 service inventory

| Class 0x100 operation | Baseline consumers | Disposition |
| --- | --- | --- |
| OPEN, CLOSE | Old x32 client, libaes session and temporary draw workstations | Native screen workstations can retain a caller-authorized CDIS mapping. Migrate the legacy callers to those workstations. |
| CHECK | libaes session | Use the userspace workstation lifecycle. |
| LINE, CLIP, COLOR | x32 client and libaes object draw | Use native VDI dispatch. Solid one-pixel lines, clipping and pen selection work for packed bitmap workstations. |
| DRAW | x32 client, libaes object draw and layout | libaes layout, style queries and mapped desktop painting use libvdi. The legacy scanout painter still translates its bounded requests. |
| PIXEL | x32 client and native VDI contract tests | Read through the current authorized target. Implement VDI readback conventions in userspace. |
| VECTOR | x32 client and user callback tests | Native timer and pointer exchange use the generic x32 user callback ABI. The old tests still exercise the legacy global vector and scanout path. |
| SCREEN_COPY | Legacy file selector and other old scanout callers | The composited file selector scrolls using a target-scoped VDI raster copy. Other scanout clients still use the old service. |
| SCREEN_BUFFER | Legacy menu, popup, file selector and alert fallbacks | Native menus, popups, file selectors and alerts use mapped scene layers over retained surfaces. Mixed scenes fall back when a scanout-only window would prevent restoration. |

The former kernel-loaded x32 VDI client image and private ELF import
resolver are retired. Native clients link libvdi.so through the ELF
interpreter. The older typed static client still requires the separate
class 0x100 service during migration. The raw x32 GEM dispatch and the
m68k supervisor VDI entry are retired. Native m68k TRAP #2 still routes
CDIS and process-local compatibility handlers, and Line-A still uses
generic exception delivery. The m68k kernel no longer links VDI
workstation, primitive, blitter, mouse or timer code. The BIOS timer
and vector input delivery still use their original interfaces. ARM no
longer links a kernel VDI dispatcher, workstation or renderer. VirtIO GPU
scanout and the console configuration do not depend on VDI. The regular
x32 console and CDIS desktop profiles also omit these objects. The
explicit legacy x32 VDI test configuration still builds class 0x100 and
its renderer while the typed client and callback tests are migrated.

## Rendering inventory

| Operations | Baseline libvdi coverage | Migration and kernel dependencies |
| --- | --- | --- |
| Physical and virtual open/close, bitmap workstations, ASSIGN.SYS, capability inquiries | Registry, loadable modules, packed bitmap MFDB and limited dimensions/capabilities | Retain registry and module loading. Replace framebuffer identity with scoped surface selection. Reconcile capability tables with implemented operations. |
| Clear, clip, writing modes, colour set/query and pen selection | Clip, four writing modes and fixed 16-pen selection on bitmap targets | Reuse palette mapping and truecolor pseudo-palette rules from `vdi_col.c`. Clear and all writes respect target authorization. |
| Polylines, line type, width, end caps, user pattern, markers and inquiries | Solid one-pixel polylines | Migrate patterns, clipping, wide-line joins and marker shapes from `vdi_line.c` and `vdi_marker.c` away from workstation and Line-A globals. |
| Bar, filled rectangle/polygon, interior, hatch, fill pattern, perimeter and inquiries | Solid bar and rectangle | Migrate span and pattern logic in `vdi_fill.c` and the truecolor backends. Preserve GEM pattern phase in screen coordinates. |
| GDP arcs, pie slices, circles, ellipses, rounded rectangles, justified text and Béziers | GDP bar | Reuse shape generation in `vdi_gdp.c` and `vdi_bezier.c` with the same userspace line and fill operations. |
| Opaque and transparent raster copy, MFDB transform, pixel readback | Bitmap open and Line-A pixel primitives | Reuse the buffer ROP, planar word addressing and transform in `vdi_user_raster.c`. Separate its transport request from the algorithm. Add clipped, overlap-safe and stride-aware target operations, including monochrome icons on truecolor. |
| Bitmap text, height, point, face, alignment, width, extent and effects | Fixed ST 8×16 glyphs at left/baseline alignment | Reuse font tables, glyph/metric logic and text effects in `vdi_text.c` and `vdi_textblit.c`. Replace implicit font and scratch state with workstation state. |
| GDOS, Unicode, scalable font selection/rasterization and inquiries | Pending at baseline | The font catalog, size cache, Unicode glyph pages and fixed-cell system face run in libvdi. FreeType is a native shared dependency. Extended Speedo/NVDI inquiry and effects coverage is still incomplete. |
| Mouse form, show/hide, input inquiries and vectors | Pending | x32 libvdi uses CUIS for pointer form, nested visibility and position. Key modifiers use BIOS and input modes live in each native workstation. Generic callbacks deliver the timer and routed button, motion and cursor events. Legacy locator/keyboard waits and a native x32 wheel producer remain pending. |
| Atari Line-A | A000–A006 with per-image state and scoped mappings | A00E reuses ordinary opaque and transparent MFDB copies. The native m68k fixture verifies an overlapping screen copy and a transparent bitmap copy. The pattern flag and remaining opcodes need separate coverage. OrthoTOS retains trap and continuation handling. |

Deferred from truecolor acceptance are historical planar framebuffer
virtualization, heterogeneous display surface formats (#1111), hardware
acceleration (#1127), full NVDI/EdDI, complete loader lifecycle (#1128),
full PTY support, ARM/m68k AES desktop integration (#898) and the emulated
AES environment (ParaTOS #6). Buffer-format support needed for existing
GEM MFDB icons and images remains part of the cutover.

## Integration and retirement

- `lib/aes/graphics.c` keeps the native screen workstation for surface clients
  and the current service workstation for legacy clients.
  `layout.c` and `objc_sysvar` query the native display and bitmap-font
  metrics directly from libvdi. `draw.c` uses ordinary libvdi on mapped
  desktops and window redraws, including frame painting and callbacks.
  `forms.c`, `alerts.c`, `fsel.c`, `popup.c` and `menubar.c` use temporary CDIS layers
  where the underlying pixels are retained. The menu strip follows CUIS
  menu ownership, with its backing published in the existing menu
  transaction. Native tracking uses a bounded inversion mask which CDIS
  applies to the visible retained scene. EmuDesk's drag outlines use the
  same scope. A CDIS build uses the CUIS pointer and the scanout cursor
  sprite without depending on the legacy mouse workstation. The temporary
  scanout adapter is compiled only in the explicit legacy profile.
- The registered desktop background is painted into its own CDIS surface
  before publication. The shared AES painter uses the registered tree and
  root ancestry to route individual background redraws. CDIS keeps the
  layers for existing scanout windows opaque, so those windows continue
  to display their own contents during migration. Desktop trees with
  `USERDEF` drawing stay on the scanout path while callback target scopes
  are pending. The native x32 desktop test requires surface publication
  when CDIS is enabled.
- EmuDesk takes a native virtual workstation on CDIS builds. Direct
  drawing, bitmap copies, text and clipping go through libvdi. The
  ordinary AES visible-rectangle protocol selects the background or an
  individual window for that workstation. The CI desktop build inspects
  the kernel symbols for legacy dispatch, raster and workstation objects.
- ParaTOS uses the same native libvdi adapter on x32 and ARM. The guest
  marshaller translates big-endian arrays and MFDB data, and the adapter
  encodes the resulting native MFDB pointers at GEM control word seven.
  The launcher delegates a CDIS surface descriptor. Library workstations
  retain independent mapping references through guest execution. OrthoTOS
  dispatches through libvdi and preserves the native legacy trap frame.
- BIOS `conout.c`, `vt52.c`, `font.c` and `cdis_console.c` provide
  independent text rendering. Console font selection uses the current
  display mode and the locale's built-in bitmaps. The kernel no longer
  builds FreeType, scans for outline fonts or substitutes its system font.
  The console objects have no VDI or Line-A symbol imports. The video
  mode and boot entry points still initialize legacy graphics separately.
- Before CDIS starts, VT52 writes to the hardware-backed scanout. Once
  the kernel console surface exists it presents from that backing. Panic
  output detaches the surface without allocation or compositor scheduling.
  The x32 scene regression covers restoring application surfaces after
  a fullscreen console child exits or faults. Keep explicit early-boot
  and panic validation in the final acceptance matrix.
- Keep the kernel and userspace build paths usable during migration.
  At retirement remove kernel VDI render objects, workstation lifecycle,
  the selector and private class, retired import bindings and Kconfig
  selections. Inspect linked maps and symbols on all retained architectures.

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
Redraw ownership is scoped to the current native thread. CUIS releases a
retired thread's admission and overlays, and libaes clears abandoned
userspace mappings when a live thread next acquires the redraw lease.
A standalone mapped window can present before any desktop registers a
background. CDIS uses the retained console backing for exposed strips
and restores ordinary console scanout when the last window closes.
Clients still linked to the old VDI client continue to use legacy scanout
while their drawing paths are migrated.

The old x32 client and libvdi now share the caller-local MFDB raster
engine. Native libvdi handles opaque copies, planar transforms, monochrome
transparent copies into packed truecolor or monochrome, and screen-form
copies on a mapped target. Native tests verify clipped blits and readback
with a nonzero origin and padded rows. Screen MFDBs resolve only to the
supplied target. The legacy x32 client keeps its existing packed layout
and input validation during the transition.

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
FreeType opens its cached font streams with close-on-exec at descriptor
publication. The stream stays available to a child that inherits a
cloned FreeType face and stays out of a replacement executable.

The x32 scene regression paints its background and two overlapping
same-process windows through ordinary `vdi()` dispatch. It checks the
original scanout colours, console takeover and restoration after normal and fault exit,
and composition after a direct mapped CPU write. It also checks that
masked truecolor layers reveal the underlying pixels, present while the
owner holds the display lock, and are reclaimed on its release.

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
| Native target drawing | 3 clear, 6 narrow and wide polyline, 7 marker, 8 bitmap text, 9 polygon, 11/1–10 GDP bar, curves and justified bitmap text, 114 filled rectangle |
| Native drawing state | 14 palette, 15–17 line style, width and pen, 18–20 marker state, 22–25 text and fill pens/patterns, 32 writing mode, 104 perimeter, 108 square, round and arrowed ends, 112/113 custom patterns, 129 clipping |
| Native inquiries | 26 palette, 35–37 line, marker and fill, 38 text attributes, 102 limited extended capabilities, 105 pixel readback, 116/117 extent and width, 130/131 bitmap face name and metrics |
| Native bitmap text | 12 height, 13 rotation, 21 face, 39 alignment, 106 bold/light/underline subset, 107 point, 236 character maps |
| Native MFDB | 109 opaque copy, 110 transform, 121 monochrome transparent copy into packed or monochrome |
| Rendering pending | 103 contour fill and remaining effects in 106 |
| x32 user vectors | 118 and 125–127 through the typed user callback service, plus 134 registration for hardware with a wheel event producer |
| Userspace input state | 33/115 workstation input modes, 128 keyboard modifiers, x32 111/122/123/124 CUIS pointer form, visibility and position |
| Userspace input pending | 28 locator, 30/31 choice and string, and x32 wheel event production |
| Native scalable fonts | 12/21/107 height, face and point size, 116/117 extent and width, 119/120 GDOS font lifetime, 130 name and format, 190 character index, 236 character maps, 246 integer point size, 251/255 cache flush and capacity |
| Font migration pending | 229–232 font metadata and width, 234/235/237 kerning, 239–241 glyph data/extent/text, 243 outline, 245–247 errors, fixed-point sizing and advance, 249–250 cache files, 252–254 size, skew and table handling, and remaining effects |
| Escape audit pending | 5/1–19 terminal, cursor, screen and device escapes. Route terminal work to the independent console where applicable. Defer printer-only operations outside truecolor screen cutover. |
| Baseline no-ops | 4, 10, 27, 29, 34, 132, 133, 233, 238, 242, 244, 248. Disabled Bézier GDP subcode 13 is outside current baseline coverage. |

## Verification

Run the workstation and module fixtures, `make test-cdis-scene`, CUIS and
desktop native suites, RCS editing and golden round-trip, OrthoTOS and
ParaTOS native compatibility, hosted sanitizers and full Build and
Amiberry CI. Verify two windows owned by one process as well as independent
processes, window replacement and process-fault cleanup, unobscured and
occluded redraws, modal surfaces and console takeover. Verify direct CPU
writes and idle clean surfaces separately. Record rendering and composition
timings per architecture with emulator and hardware results identified.

`make orthotos-boot-test` checks the virt-m68k kernel symbol table for
the retired entry points, workstation and blitters and for FreeType.
With CDIS enabled it runs the native OrthoTOS VDI, GDOS and Line-A
fixtures through libvdi.
It also runs the headless fixture with no graphics shared library.
The native QEMU regression repeats the suite with `SYSTEMFONT` configured
and verifies the rendered glyph through the CDIS workstation test.

The pristine master Build had a pre-existing virt-m68k VFAT failure.
FAT12 and FAT16 passed. The FAT32 probe reported
`XFS FreeMiNT native VFAT: FAIL (-10)`.
A local boot of the same kernel baseline passed the FAT12, FAT16 and FAT32
probes with the workspace toolchain and QEMU.
[Baseline job](https://github.com/kelihlodversson/pTOS/actions/runs/47654002204/job/146096152130)
