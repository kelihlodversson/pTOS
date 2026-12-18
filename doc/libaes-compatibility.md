# External libaes compatibility and cutover

This is the native libaes source API inventory for #661 and the classic m68k entry added in #898.
Native applications use GEMlib's ptOS `gem.h` backend and `libaes.so`, without
CUIS setup or a userspace AES server. The native `mt_*` interface takes
`AESGLOBAL *`. Initialize submodules before building; ptOS builds the static
`obj/gemlib/<arch>/libgem.a` bindings automatically. External clients link that archive
before `-laes`. `include/gem.h` forwards to GEMlib; `include/libaes.h` declares
only the implementation API. On ptOS, GEMlib calls userspace libaes over CUIS.

`available` means the named classic operation is implemented, within the
documented resource/queue limits. `partial` identifies selectors or extensions
that are still missing. `unavailable` means there is no library entry point:
an application using it cannot currently link; this is **not** a runtime stub
returning GEM failure. Every available/partial operation below has an `mt_*` export in libaes
and a classic binding in GEMlib. Native applications use GEMlib or the typed `mt_*` exports.
ParaTOS dispatches classic PRG parameter blocks through the typed libaes interfaces. `helper` rows have no `mt_*` form.

The check in `tools/check-libaes-compatibility.py` compares this inventory with
the export map, public declarations and legacy AES opcode inventory. It also
checks that the evidence paths exist. This catches missing inventory entries,
not semantic correctness; the referenced tests and behavioral documentation
are the evidence for behavior. `doc/cuis.txt` gives detailed limits and modes.
The [shell audit](libaes-shell-compatibility.md) classifies every shell mode,
execution selector, extended launch flag and tail encoding, with explicit
follow-ups #873–#877 for deferred behavior. Remaining non-shell extensions
are scoped in #884 (events, replay and application control), #885 (menus,
objects and windowed forms), and #886 (window and clipboard extensions).
Extended resource formats remain tracked in #836 and #849.

On ARM and x32, the classic emulator integration uses the
`mt_*_68k_direct` entry points from `include/libaes_classic.h`. The caller
supplies the half-open ranges of identity-mapped guest RAM. libaes reads and
writes classic data in place and handles its big-endian layout. Retained
menu and desktop trees use the permanent ranges. The emulator supplies the
USERDEF trampoline to execute guest code.

The direct entry points replace the classic memory-callback ABI. Rebuild the
emulator against the matching libaes when updating this integration.

## Source API and extension matrix

Entry points | Status | Semantics and outstanding extensions | Evidence
--- | --- | --- | ---
`appl_init`, `appl_exit`, `appl_yield` | available | Per-process globals and lifecycle; cooperative execution. Preemption/Pfork are #713. | `tests/cuis/application.c`, `tests/cuis/gem.c`
`appl_find` | available | GEM IDs and names, including MiNT ID conversion. | `tests/cuis/application.c`
`mt_appl_peer_endpoint` | available | Resolves a live AES ID to its non-recycled endpoint incarnation or a GEMDOS error. | `tests/cuis/application.c`
`appl_read_16`, `appl_write_16`, `appl_broadcast_16` | available | Classic adapters provide variable-length streams, APR_NOWAIT and 16-byte broadcast. | `tests/cuis/application.c`, `tests/cuis/gem.c`
`appl_read`, `appl_write`, `appl_broadcast` | partial | Sequenced byte payloads with authenticated AES sender IDs and nonblocking userspace fanout. Protected shutdown control still uses CUIS. | `tests/cuis/gem.c`
`appl_getinfo` | partial | Native query 7 bits 2 and 3 for FNTS and FSLX, AES_PROCESS ID conversion/appl_search/rsrc_rcfix, AES_OBJECT 3D/objc_sysvar, AES_PCGEM shell defaults, AES_MESSAGE AP_TERM/CH_EXIT and AES_INQUIRE APR_NOWAIT/shell buffers. Other queries return zero with zero outputs; AES_SHELL remains unadvertised. | `lib/aes/application.c`, `tests/cuis/gem_launch.c`
`mt_appl_init_68k` | available | Initializes the emulator-owned native AES context using the classic image launch record. | `tests/cuis/app_context.c`
`appl_tplay`, `appl_trecord` | unavailable | Trusted input recording/replay needs an explicit ownership and injection policy. | `include/cuis.h`
`appl_search` | available | Standard APP_FIRST/NEXT/DESK enumeration with eight-character names, GEM IDs and application/accessory/current-desktop types; negative-mode extended descriptions are not advertised. | `lib/aes/application.c`, `tests/cuis/application.c`
`appl_control` | partial | APC_TOP raises a client preserving per-client window order; APC_INFO reports its menu/background. Visibility hiding, foreign menu pointers and other extended control modes return GEM failure. | `lib/aes/application.c`, `tests/cuis/application.c`
`evnt_keybd`, `evnt_button`, `evnt_mouse`, `evnt_timer`, `evnt_dclick` | available | Classic input/time waits, click intervals and captured releases. | `tests/cuis/input.c`, `tests/cuis/gem_events.c`
`evnt_mesag_16`, `evnt_multi_16` | available | Classic adapters consume the eight-WORD message header and preserve simultaneous legacy event results. | `tests/cuis/gem_events.c`, `tests/cuis/application.c`
`evnt_mesag`, `evnt_multi` | partial | Observe the exact next socket message without consuming it. Structured options combine input, timers, messages and ordinary file descriptors. | `tests/cuis/gem.c`
`mt_evnt_key_state`, `mt_evnt_key_global` | available | Read the focused keyboard state without consuming AES events and manage exact global chords on the AES context's reader. | `tests/cuis/input.c`, `tests/cuis/application.c`
`menu_bar`, `menu_icheck`, `menu_ienable`, `menu_tnormal`, `menu_text` | available | Owned standard menu bars, native painting, title tracking and MN_SELECTED. | `tests/cuis/menu_bar.c`, `tests/cuis/menu_items.c`
`menu_popup` | partial | Standalone classic popup tracking and cancellation. No scrolling or attached/nested submenus. | `tests/cuis/popup_track.c`, `tests/cuis/popup_menu.c`
`menu_register` | available | Six session-owned Desk entries, standard AC_OPEN menu IDs and REG_NEWNAME lookup labels. Accessories remain resident across ordinary application exits. Shutdown sends one AC_CLOSE per Desk entry after resetting accessory windows; complete shutdown also sends AP_TERM. | `lib/aes/application.c`, `lib/aes/menubar.c`, `tests/cuis/application.c`, `tests/cuis/session.c`
`menu_attach`, `menu_istart`, `menu_settings` | unavailable | AES 3.30 attached-submenu/start-item/settings extensions. Extended menu capabilities are not advertised. | `lib/aes/popup.c`
`objc_add`, `objc_delete`, `objc_order`, `objc_find`, `objc_offset` | available | Caller-local tree editing/traversal assumes valid indices and acyclic parent/sibling links; malformed links can loop or fault. Offset accumulation and find origins use WORD coordinates and can wrap outside their range. These calls do not inherit the drawing preflight's topology or LONG geometry checks. | `tests/cuis/objects.c`
`mt_objc_offset_68k_direct` | available | On ARM and x32, reads a classic big-endian OBJECT tree through the host integration interface. Returns native WORD coordinates after validating the tree extent and traversal. | `tests/cuis/classic_offset.cpp`
`mt_objc_tree_68k_direct` | available | On ARM and x32, dispatches validated classic OBJECT coordinate lookup, hit tests, link mutations, and state changes without redraw. | `tests/cuis/classic_offset.cpp`
`mt_objc_layout_68k_direct` | available | Uses workstation metrics to scale or center classic OBJECTs and validates shaded text and indirect specs. | `tests/cuis/classic_offset.cpp`
`objc_draw`, `objc_change` | partial | Shared native painter, classic text/boxes/images/icons, USERDEF, colour icons and 3D flags. Extended object types/GDOS object fonts need separate coverage. | `tests/cuis/object_draw.c`, `tests/cuis/colour_objects.c`, `tests/cuis/three_d.c`
`mt_objc_draw_68k_direct`, `mt_userdef_68k` | partial | Walks classic trees on ARM and x32 using the native painter, including colour icons and guest USERDEF callbacks. The emulator supplies the callback trampoline and retains ownership of the tree. Extended object types remain unsupported. | `tests/cuis/classic_offset.cpp`, `tests/cuis/object_draw.c`, `tests/cuis/colour_objects.c`
`mt_objc_form_68k_direct` | available | Classic object edit and state changes, modal forms, keyboard and button handling, and watchbox/slidebox tracking on ARM and x32. | `tests/cuis/gem_forms.c`, `tests/cuis/gem_tracking.c`
`mt_tree_install_68k_direct`, `mt_tree_address_68k` | available | Register a caller-owned classic menu or desktop and recover its original guest address on ARM and x32. | `tests/cuis/menu_bar.c`, `tests/cuis/window_desktop_api.c`
`mt_menu_item_68k_direct` | available | Updates classic menu text, checkmarks, disabled state and title selection on ARM and x32. | `tests/cuis/menu_items.c`
`mt_menu_popup_68k_direct` | partial | Runs a classic popup on ARM and x32 and returns the original guest object indices. Covers standalone popup tracking without scrolling or nested submenus. | `tests/cuis/popup_track.c`, `tests/cuis/popup_menu.c`
`mt_evnt_prepare_68k` | available | Ends a classic client's pending redraw scope before entering a native event wait on ARM and x32. | `tests/cdis/aes_redraw.c`, `tests/cuis/gem_events.c`
`mt_appl_private_fd_68k` | available | Enumerates the native AES wait and backing-store descriptors so the host can keep them private from classic file operations on ARM and x32. | `tests/cuis/application.c`
`mt_appl_abandon_68k` | available | Releases shared AES state after the guest's native process exits and the kernel closes its descriptors and endpoint. | `tests/cuis/application.c`
`objc_edit` | available | Standard text/template/validation editing and caret control. | `tests/cuis/gem_forms.c`
`objc_sysvar` | partial | Native MultiTOS 3D colour/offset selectors; extended selectors are rejected. | `tests/cuis/three_d.c`
`form_do`, `form_button`, `form_keybd`, `form_dial`, `form_alert`, `form_error`, `form_center`, `form_center_grect` | available | Classic modal forms, radio/exit/watch semantics, native alerts, exact screen restoration and centering; no windowed-form extensions. | `tests/cuis/gem_forms.c`, `tests/cuis/gem_buttons.c`
`graf_handle`, `graf_mkstate`, `graf_mouse` | available | Workstation metrics, input snapshots, native cursor forms and counted visibility with focus/grab ownership. | `tests/cuis/graphics.c`, `tests/cuis/pointer_style.c`
`mt_graf_surface_handle` | available | Explicitly select a native screen workstation before creating windows. On the CDIS desktop profile the ordinary `graf_handle()` selects it automatically. Drawing follows the visible rectangle selected within an update, including nested updates and USERDEF callbacks. | `tests/cdis/aes_redraw.c`
`mt_graf_xor_begin`, `mt_graf_xor_end` | available | Native extension for custom drag outlines. The caller supplies bounds and a scope. VDI XOR draws into a temporary inversion mask above the retained scene. End the scope before starting another unrelated update. | `tests/cdis/scene.c`, `tests/x32_desktop/run.py`
`graf_watchbox`, `graf_rubberbox`, `graf_dragbox`, `graf_slidebox` | available | Classic watch/drag/rubber/slide interactions and capture semantics. | `tests/cuis/gem_tracking.c`, `tests/cuis/gem_buttons.c`
`graf_mbox`, `graf_growbox`, `graf_shrinkbox`, `graf_growbox_grect`, `graf_shrinkbox_grect` | available | Classic native box animations, including GRECT convenience bindings. | `tests/cuis/box_animations.c`
`wind_create`, `wind_open`, `wind_close`, `wind_delete`, `wind_calc`, `wind_find`, `wind_update`, `wind_new` | partial | Classic decorated windows, sliders, resizing, redraw regions and nested update/mouse locks. `wind_create` accepts unsupported gadget bits and `WF_KIND` reports the original request. Frame geometry and drawing use the supported gadgets. | `tests/cuis/application.c`, `tests/cuis/window_api.c`, `tests/cuis/gem_windows.c`
`mt_wind_draw_begin`, `mt_wind_draw_end` | available | Native extension for drawing and reading the application's own window work area, including occluded pixels. Start with a zero-initialized scope and end it on the same thread in nesting order. The scope holds a display update and restores the previous target on end. Closing or changing the window geometry revokes access through the old scope. | `tests/cdis/aes_redraw.c`
`wind_get`, `wind_set`, `wind_get_int`, `wind_get_ptr`, `wind_get_grect`, `wind_set_int`, `wind_set_ptr`, `wind_set_ptr_int`, `wind_set_str`, `wind_set_grect` | partial | Standard implemented fields, window-zero desktop/background, global stack queries and pointer-safe convenience forms. Unsupported field selectors return GEM failure. Not a claim of all MagiC/XaAES window fields. | `tests/cuis/window_api.c`, `tests/cuis/window_desktop_api.c`
`wind_create_grect`, `wind_open_grect`, `wind_calc_grect` | available | GRECT convenience forms use the corresponding bounded classic operations. | `tests/cuis/window_api.c`
`mt_rsrc_fix_68k`, `mt_rsrc_addr_68k` | available | Validate and stage classic resource relocation and coordinate fixup, including packed colour icons with a 32-bit total length. Look up relocated guest pointers and assignable slots. | `tests/cuis/classic_rcfix.cpp`
`rsrc_load`, `rsrc_free`, `rsrc_gaddr`, `rsrc_saddr`, `rsrc_obfix`, `rsrc_rcfix` | partial | Classic resources and version 4 files with packed colour icons. `rsrc_rcfix` fixes native classic images in caller storage. For serialized version 4 images, m68k fixes caller objects in place and retains decoded colour icons until `rsrc_free`. Other architectures publish an AES-owned native image. RSX and embedded palette extensions remain separate work. | `tests/cuis/resources.c`, `tests/cuis/gem_resources.c`
`mt_fnts_create`, `mt_fnts_delete`, `mt_fnts_open`, `mt_fnts_close`, `mt_fnts_do`, `mt_fnts_evnt`, `mt_fnts_update` | available | MagiC font selector lifecycle, modal and windowed, AESPB 180–187. | `tests/cuis/file_selector.c`
`mt_fnts_get_no_styles`, `mt_fnts_get_style`, `mt_fnts_get_name`, `mt_fnts_get_info`, `mt_fnts_add`, `mt_fnts_remove` | available | VDI catalog and application fonts with 32-bit IDs. | `tests/cuis/file_selector.c`
`mt_fnts_68k_direct`, `mt_fnts_enable_68k` | available | Classic EVNT and FNTS_ITEM views and display callbacks with per-client opt-in. | `tests/cuis/file_selector.c`, `tests/cuis/application.c`
`mt_fslx_open`, `mt_fslx_close`, `mt_fslx_getnxtfile`, `mt_fslx_evnt`, `mt_fslx_do`, `mt_fslx_set_flags` | available | Native XFS selector, modal and windowed, AESPB 190–195. | `tests/cuis/file_selector.c`
`mt_fslx_68k_direct`, `mt_fslx_enable_68k` | available | Live classic events and filter payloads with per-client adapter opt-in. | `tests/cuis/file_selector.c`, `tests/cuis/application.c`
`fsel_input`, `fsel_exinput` | available | Shared native file selector, caller DTA restoration, wildcard/path handling and extended title. Long names are displayed and XFS aliases returned. | `tests/cuis/gem_selector.c`
`shel_read`, `shel_find`, `shel_envrn`, `shel_get`, `shel_put`, `shel_rdef`, `shel_wdef` | available | Standard startup/tail, search/environment queries, persistent desktop buffers and default desktop paths. | `tests/cuis/shell.c`, `tests/cuis/shell_buffer.c`, `tests/cuis/shell_metadata.c`
`shel_readve`, `shel_writeve` | available | Native vector launch and borrowed launch snapshots. GEMlib supplies the non-mt wrappers. | `tests/cuis/gem_argv.c`, `tests/cuis/gem_chain.c`
`shel_write` | partial | AES4 mode 0 GEM or classic full-screen TOS/TTP launch with CH_EXIT; mode 1 explicit GEM/TOS immediate launch (SHW_IMMED), GEM/TOS parallel launch (SHW_PARALLEL), and deferred GEM SHW_CHAIN. Immediate launches send CH_EXIT; parallel launches leave child reaping to the caller and send no CH_EXIT. CL_PARSE prepares vectors, including long tails and empty arguments; SW_ENVIRON supplies a private launch environment; SW_DEFDIR selects the child directory before execution. Immediate launches default to the executable directory; parallel/deferred launches otherwise inherit caller paths. Mode 0 selects the accessory role for .ACC files. Mode 3 (SWM_LAUNCHACC) explicitly starts an ELF accessory with the mode 0 tail, directory and CH_EXIT rules. NM_APTERM consent, partial/complete shutdown, AP_TFAIL refusal and owner cancellation are supported. Live resolution changes return failure before disruption. Classification environment overrides, text-mode chain handoff, broadcast/shared environment, other extended command flags and vendor-specific execution modes are deferred in #873–#877. See the detailed shell audit. Resident EmuDesk launches children without chain loading. | `tests/cuis/gem_launch.c`, `tests/cuis/gem_argv.c`, `tests/cuis/gem_chain.c`, `tests/cuis/gem_explicit.c`, `tests/cuis/gem_lifecycle.c`, `tests/x32_desktop/run.py`
`scrp_read`, `scrp_write` | available | Shared standard scrap-directory state; this does not imply extended clipboard ownership/data-transfer protocols. | `tests/cuis/shell_metadata.c`
`scrp_clear` | unavailable | PC-GEM scrap clearing is not exported. | `lib/aes/desktop.c`
`inside`, `rc_constrain`, `rc_equal`, `rc_intersect`, `rc_union` | helper | Existing caller-local rectangle helpers, declared in rectfunc.h. | `tests/cuis/program.c`

The high byte of the AES keyboard word is the scan code. The x32 PS/2,
USB HID and virtio-input keyboard drivers follow FreeMiNT and Eiffel by
mapping PC F11 to Atari Help (0x62) and PC F12 to Atari Undo (0x61).
Shift+F4 and Shift+F5 keep the Atari codes 0x57 and 0x58. The same drivers
follow Hatari by mapping Page Up and Page Down to the Atari keypad
parentheses (0x63 and 0x64). AES reports the Shift state separately.

With `CONF_WITH_AES_OPAQUE_MOVES`, dragging a title bar previews the move using
the retained CDIS window image at 70% opacity. The option defaults to enabled
on ARM and x32 builds with CDIS surfaces and to disabled on m68k. Title-bar
drags use the XOR outline until visible windows and the active desktop have
complete, painted backing. On release the application receives the standard
`WM_MOVED` message and can commit the new geometry with `wind_set(WF_CURRXYWH)`.
CDIS holds the released preview at full opacity until the application responds,
a new pointer press cancels it, or one second elapses.

Native `aes_*` transport/session/window/message helpers are library-private
and declared only in `lib/aes/native_bindings.h`. Applications use the standard
GEM exports and `gem.h`/GEMlib; `aes_global`, `gl_apid` and `gl_ap_version` are
caller-owned GEMlib binding state, not libaes exports or CUIS session handles. Raw ownership/fault/scheduling
probes use `tests/cuis/native_probe.h` with direct syscalls, while ordinary GEM
clients import only standard bindings. The API inventory rejects private exports.

## Typed global state and binding ownership (#953)

`include/aesglobal.h` is the canonical public definition, independent of kernel
headers. Native `aes_global` is an `AESGLOBAL` object; pass `&aes_global` or the
address of another `AESGLOBAL` to `mt_*`. Use named fields instead of word
indices, pointer-word copies, or casts between global representations.
`appl_init()` and successful `appl_exit()` update GEMlib's `gl_apid` and
`gl_ap_version`. Direct `mt_*` calls operate only on the supplied public global;
they do not discover or synchronize GEMlib's default state or another array.
Binding data and classic wrappers are linked into the caller, including callers
that supply some bindings themselves, such as EmuDesk.
`ap_private` belongs to the caller, including across `mt_appl_init` and
`mt_appl_exit`. Resource selectors `ap_ptree`, `ap_rscmem` and `ap_rsclen` are
authoritative for the supplied global. Resource ownership records retain image
metadata, without a shadow `AESGLOBAL`. EmuDesk passes its own typed global to
libaes directly.

m68k keeps the classic big-endian, 15-WORD/30-byte layout and two-byte alignment.
ARM and x32 use their native byte order, pointer representation and alignment:
32 bytes for 32-bit pointers; the 64-bit kernel/host representation is 56 bytes.
The header asserts each member offset, field width, total size and alignment.
This changes the private native libaes ABI: rebuild clients with the library.
A 15-WORD buffer is only the m68k binding representation.

Classic wrappers, binding globals and public rectangle helpers belong to GEMlib.
Internal rectangle routines remain private to libaes.
`tools/check-libaes-elf.py` checks actual ELF exports/imports and the archive,
including caller-owned x32 global storage. `make libaes-elf-check` runs it.
Kernel AES retains its historical area-D use of `ap_3resv`.
No dependency on #903, new CUIS identity API, or 68k AESPB emulation is introduced.

## Explicit application context lifetime (#953)

For userspace libaes, `mt_appl_init` allocates an opaque `AES_APP_CONTEXT` when
the supplied global's `ap_3resv` is null. It publishes the pointer only after
session setup succeeds and rolls back normal allocation/registration failures.
A non-null slot reuses exactly that context without opening another session,
allocating another context, or finding a context by PID/TID. Reinitialization
preserves that global's resource selectors; no other global's public fields
are copied or synchronized. `ap_private` remains untouched.

To share explicitly, initialize one global, assign its live `ap_3resv` to a
second zero-initialized global, then call `mt_appl_init` on the second global.
`mt_appl_exit` closes the session, cleans up, frees the context once and clears
the supplied global's slot. All other aliases become invalid; the caller must
stop using them. Reset a retired alias's slot to null before starting a new
context. A failed close retains the context for retry. If freeing the
context fails after close, retrying exit retries the free without closing or
resetting the window/menu/desktop/graphics adapters twice. Failed resource
releases or file closes also retain the context; each exit retry attempts its
remaining resource cleanup before freeing the context. No other operations are valid after that partial exit.

Except for initialization with a null slot, passing an uninitialized, invalid,
mismatched, closed or freed context is undefined behavior. There is no magic,
generation counter, registry, reference counting, TLS or stale-pointer check.
Kernel process exit remains authoritative cleanup for faults, `_Exit` and
omitted `appl_exit`; libaes has no cached-session destructor.

The context now owns these retained state groups:

- Application session, enumeration cursor and shutdown/cohort state.
- Window metadata, visible-region iterators, pending frame/control work and
  modal overlay/dialog counters.
- Window-zero desktop tree, background region iterator and screen buffer.
- Menu tree/index, metrics, busy/pending state and deferred GEM messages.
  Private readiness/flush/dispatch/reset helpers select the supplied context.
- Shell command/tail, application directory, environment pointer/length and
  startup readiness. Fresh contexts consume the loader's saved launch record;
  aliases reuse that state without reinitializing it. If registration runs
  before libptos auxiliary-vector initialization, capture remains pending and
  completes on the first shell/resource lookup after it becomes available.
  Early shell queries fail without committing outputs. Command/tail/directory
  are copied; the process environment remains borrowed caller/loader storage.
  There is no libaes `DT_INIT` startup cache. Shell lookup work buffers and
  saved-DTA state are stack-local. Context-owned
  DTA slots have stable addresses for the kernel search cache; nested calls
  use separate reusable slots, including through aliases. Extra slots are
  freed at context exit, with failed frees queued for normal resource retry.
- Cached graphics workstation/metrics, cursor forms and visibility depth,
  and 3D style preferences. Each stack painter borrows the supplied context's
  style state, including during nested USERDEF calls using another global.
- Resource ownership lists, retired resource records, failed temporary frees
  and pending resource-file closes. The supplied public `ap_ptree`, `ap_rscmem`
  and `ap_rsclen` fields remain authoritative selectors within that context.
  An alias shares ownership without synchronizing its public selectors.
  Each temporary allocation records its cleanup owner before publication,
  including buffers used by drawing, dialogs, menus, windows and shell calls.
  Resetting one context never retries another context's deferred cleanup.

Private retained-state helpers receive the caller's global explicitly. Window,
desktop, graphics and menu resets clean up only that context's retained state;
explicit aliases share it. The native `wind_new` operation still resets the kernel session's
windows, whose identity boundary remains unchanged.

The native loader captures launch metadata before executable preinitializers.
Consequently a first `mt_appl_init` after cwd/basepage changes still sees the
original command/tail/directory. Without an optional launch record, resource
lookup derives a best-effort directory from `AT_EXECFN` and the cwd at context
initialization; `shel_read` cannot supply missing launch metadata.

The painter/tracker, modal/button form, alert/error, file selector, resource,
shell and menu helper chains now receive explicit call pointers. These are
parameters or automatic variables, with no shared active-context pointer,
TLS, global lookup or save/restore publication. Object walking carries an
explicit callback cookie; nested USERDEF calls retain their own painter and
error state. Form-bound failures update only their own call, never an outer
painter. Classic builds expand the optional parameters in `aescontext.h` away
and retain their existing internal signatures.

The native ELF check rejects allocated writable sections outside GNU_RELRO
and all TLS sections. Const pointer tables are allowed inside RELRO; libaes
has no `.bss` or library-owned mutable globals. FSEL resource offset bases are
read-only templates generated by erd; each selector rebases its own writable
copy. sprintf uses an automatic cursor and a context-aware formatter sink;
the existing kernel doprintf callback interface remains available unchanged.
Host tests cover nested sinks and reject actual ELF data/BSS/TLS fixtures.

This completes the userspace state migration, with independent native AES
identity still gated on the separate CUIS/kernel work. CUIS
still returns one session per process: two fresh globals allocate distinct
userspace contexts, but currently receive the same native session. Ending it
through either context invalidates the other context's kernel session. Tests
of independent enumeration/cohort state use distinct mocked session handles.
Window/desktop/graphics/resource/menu/shell tests also verify private state
isolation and alias sharing while retaining the current shared-session constraint. Independent
native sessions require the separate CUIS identity work
coordinated with #896/#907/#915.

The native GEM regression also creates two fresh contexts in one real process,
checks explicit aliasing and per-array fields, and verifies that closing the
shared kernel session retires it for both. It never calls AES with the other
context after that retirement. The process then exits to reclaim the remaining
allocation. [The acceptance map](libaes-context-acceptance.md) distinguishes this
integration test from host fixtures that supply distinct mock sessions.

## Boot/configuration audit

The desktop profiles link userspace libaes and use native VDI. ARM
and 68k use the same CUIS operation numbers and descriptor waits as
x32. ARM enters CUIS with SVC 23, R0 as opcode and R1 pointing to
six little-endian 64-bit slots. Classic 68k enters with TRAP #2,
D0=0x43554953, D1 as opcode and D2 pointing to six big-endian
64-bit slots. Extend 32-bit signed and unsigned arguments accordingly,
and put zero in unused slots. R0 and D0 return a signed LONG.

Native ELF clients use the mt_* library exports. A classic PRG
running in OrthoTOS selects TRAP #2 opcode 200 with an AESPB in D1.
OrthoTOS registers the process-local handler through Psetunimpl.
It uses the same classic AES dispatcher as ParaTOS on ARM and x32,
and resolves the typed entry points from libaes.so or libaesf.so for its C ABI.
The same handler routes opcode 115 to the matching libvdi. The
AESPB and GEM structures have their classic 68k layout, including
the 30-byte AES global array and C stack convention for USERDEF.
Classic accessories receive their basepage in A0. They retain the
accessory role in the native ELF interpreter and in the CUIS endpoint.
The per-image trap binding supplies the PRG's command, tail, environment and
entry role to mt_appl_init_68k(). AES captures them at appl_init, including for a
staged PRG sharing its parent's address space. The dispatcher checks the
parameter arrays and executes the operation in the process. GEM function
results are returned in intout/addrout and the trap returns status in D0.

CUIS, CDIS and the callback service retain their implemented kernel
selectors ahead of the generic fallback. A missing graphics library
leaves the classic selector unavailable. The fixed-address emulated
guest AES image and its ParaTOS service adapter are separate work
tracked in ParaTOS #6.

Configuration | Current path | Validation
--- | --- | ---
x32 CLI | External ELF EmuCON | `configs/pc-x86_64_defconfig`, x86 boot CI
x32 with libaes | Shared GEM applications over CUIS | `tests/cuis/gem.c`, combined boot CI
x32 external desktop | Resident desktop, accessories and applications | `tests/x32_desktop/run.py`
ARM/m68k console-first | External ELF EmuCON | Architecture boot and regression CI
ARM/m68k external desktop | Resident desktop, native accessory and keyboard routing | `tools/test-native-desktop.py`
Classic m68k PRG | OrthoTOS AES and VDI fallback | `make orthotos-boot-test` with standard and fastcall runtime

RCS integration is merged in kelihlodversson/rcs#40, with libcmini#24 fixing
x32 cookie lookup. Its GUI test uses normal GEMlib headers and the shared CRT,
loads its resources, compares a save with ARM golden output, edits and reloads
the result, and returns cleanly to the resident desktop. These tests establish
that application path. The desktop tests also cover a native accessory started
once with EmultiDesk, Desk-menu AC_OPEN, close/reopen, window survival across
GEM/console children and termination, plus classic console launch/return,
parameters and normal/fault cleanup.

## Remaining cutover gates, in implementation order

1. Merge the shell-scope audit #871. The initial baseline includes classic
   console launch/return (#859), CL_PARSE/SW_ENVIRON (#861), explicit
   immediate/parallel modes (#867) and launch directories/SW_DEFDIR (#869).
   The [selector audit](libaes-shell-compatibility.md) records the missing
   launch forms (#873), shared services (#874), child policy (#875), vendor
   profiles (#876) and live display backend (#877) as explicit follow-ups.
   This scopes shell work for the initial cutover without advertising those
   missing operations. Ordinary desktop launches remain concurrent.
2. Accessory startup, independent process/window lifetime, menu_register,
   AC_OPEN and exit cleanup are implemented in #863. AC_CLOSE resets accompany
   the shutdown protocol; ordinary multitasking application exits do not close
   accessories.
3. Resolve the remaining API/extension rows above: implement the applicable
   subset and record explicit follow-ups for deliberately deferred extensions.
   Keep appl_getinfo honest. Replay/injection needs a policy before enabling it.
4. Shutdown preparation, consent/refusal, cancellation and desktop poweroff
   are implemented. Live resolution switching requires a platform backend and
   remains disabled without terminating clients.
5. External desktop/resources/options are independent of kernel AES (#878).
   Transitional libaes helpers are private (#880). The typed x32 kernel AES
   service, its clients and its snapshot validation are retired in #882.
6. Kernel AES was removed. All retained platforms can boot external EmuCON
   from disk or run headless.
7. Complete the full desktop, standard GEM/RCS, malformed-input, fault/cleanup,
   CLI/fallback, architecture and release acceptance matrix, and integrate
   current master before the epic is ready for review.

No API inventory check proves these gates complete. The final configuration
and validation removal must wait for the corresponding behavioral tests.
