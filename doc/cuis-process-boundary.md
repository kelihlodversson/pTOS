# CUIS and native GEMDOS process boundary

Working audit for #915 and #1118 against master at
`1332cf087847b73cf2f10ba5d43ca88dcb2da98b`. The baseline inventory is preserved
below. The implementation status describes the combined draft.

## Implementation status

| Scope | At audit | In this draft |
| --- | ---: | ---: |
| Historical GUI selectors owned by #915 | 54 | 38 |
| Later selectors | 5 | 4 |
| Numeric CUIS trap selectors | 59 | 42 |
| Selectable CUIS trap operations and views | 104 | 72 |
| Native GEM/AES `mt_*` exports | 93 | 93 |
| Window creation and initial frame operations | 6 | 1 |
| Display metrics and stack queries | 6 | 1 |
| PEER_QUERY views | 7 | 6 |
| Accessory directory queries per occupied slot | 2 | 1 |
| Region query operations | 2 | 1 |
| GUI-owned loader operations | 1 | 0 |

The operation count gives each live selector one operation, then counts
extra independently selectable transitions and views. Both columns add 13
for session creation (1), display/pointer/keyboard leases (4), input
interval (1), background (4), endpoint barrier and fd (2), and consuming
reads with provenance (1). Surface operations add three at audit and four
in the draft. Stream batching adds twelve at audit and five in the draft.
The audit also adds settings and context (3), peer views (6), receipt
operations (4), display views (3) and stack position (1). The draft adds
peer lookups (5) and receipt operations (3). The endpoint exposes five XFS
ioctls in this draft, outside the trap count. Boolean flags, wait modes and
ordinary data arguments do not add independently selectable operations.

CREATE takes signed 32-bit origin and extent arguments, plus an optional
four-byte-aligned 20-byte CUIS_WINDOW_FRAME. It returns the private handle
and writes the public ID into the frame before publishing the allocation.
The five former frame and ID selectors are removed. DISPLAY_INFO combines the
four prior display views and the two stack positions into one 32-byte copy.
WINDOW_INFO still looks up a public window ID and now uses one 16-byte
copyout. Both snapshots require a registered PROCESS, capture under the input
lock and copy after releasing it. PEER_QUERY uses the same capture and copy
pattern for a 60-byte metadata record. It has six lookup keys and a common
result containing the endpoint, client ID, PROCESS number, tag, label and
surface state. GEM application search gets its fields from that one snapshot.
ENTRY_INFO returns an accessory's owning endpoint and opaque label in one
record, so menu tracking can keep the exact foreign endpoint without a
separate owner lookup. REGION_INFO accepts an owned window or the caller's
background and copies one rectangle as a record. The display lease still
stabilizes FIRST/NEXT enumeration and a failed copyout preserves the previous
snapshot. See `include/cuis.h` and `cuis.txt`.

SESSION_START installs the initial discovery label, opaque tag and wait
descriptor in one commit. Libaes reuses the default endpoint for ordinary
GEM contexts. An explicit endpoint has independent metadata, identity and
retirement within the same PROCESS. ENDPOINT_PUBLISH updates either field
in one typed record. PEER_QUERY returns the matching snapshot for a label
or enumeration cursor. The separate label lookup, enumeration and tag
selectors are removed. ENTRY_PUBLISH assigns the first free slot within a
caller-supplied limit, so libaes can enforce the GEM Desk limit in one call.

The existing CUIS endpoint file descriptor now also handles exact message
queue reads. One typed operation provides the queue depth, bytes, sender,
and provenance. A read can require the queue head returned by a prior
snapshot. The queue stays in CUIS and uses the existing stream readiness
interest with Fpoll_time64. The STREAM_PEEK and STREAM_PENDING traps are
removed. Native blocking transfers and cross-endpoint writes still use their
existing CUIS transfer calls.

Pfork snapshots the active address space from any eligible native user THREAD.
Pexecve owns immediate and deferred launch. A vacant Pfdopen descriptor binds
to the new PROCESS before it becomes runnable. CUIS pins the description to
route completed children to an endpoint. Its transitional console lease uses
the same process capability. The Ssystem selector and CUIS launch attachment
selector are removed. See `pexecve-migration.txt` for the public launch ABI.

Libaes stores the boot-scoped shell buffer, desktop defaults, scrap path
and volatile palette in ordinary files under V:\ram. Writable boot media
with MiNT sharing retain the persistent palette format. The volatile
filesystem is independent of EmuDesk, CUIS and the boot filesystem. Both
SETTING and CONTEXT have been removed from the trap dispatch. See
`ramfs.txt` for the generic GEMDOS interface.

Menu install and removal use one display-owned staging contract. A surface
is visible at its new height only after the staging ticket commits. The
menu painter claims pending work and restores it on failure or retirement.
Window notices copy one snapshot and require its sequence at enqueue. This
keeps newer damage pending and lets callers drain a full stream before
retrying. The shutdown coordinator and EmuDesk now read one batch status
record for work, drain phase and reply provenance. The existing barrier
continues to close enrollment and enforce ordering through recovery.

The final reduced ABI review and complete regression matrix remain open.

## Live inventory

| Baseline | Numeric CUIS selectors | Accounting |
| --- | ---: | --- |
| #915 historical baseline | 93 | 33 assigned to #907, six to #930, 54 to #915 |
| Historical selectors on current master | 54 | All 39 selectors assigned to #907 and #930 are absent from this numeric dispatch |
| Added since the historical baseline | 5 | 93–97, listed separately below |
| Current CUIS trap | 59 | 54 historical GUI selectors and five later selectors |
| Current native libaes export map | 93 | Distinct `mt_*` entries, including supported operations with partial selector coverage |

The trap inventory comes from `include/cuis.h` and the ring-3 dispatch in
`bios/arch/x86_64/trap.c`, including the fallback to `cuis_window_service`.
The corresponding wait transport also exposes four separate XFS ioctls
(ARM, DISARM, CLOCK, COMMIT) via `include/cuis_poll.h`. Count these outside
the numeric trap count. CLOCK here reads the wait clock for the active wait
contract. The historical #907 CLOCK selector is gone.

Every live selector has a production reference under `lib/aes` or
`desk/x32`. The direct fixture helpers in `lib/aes/windows.c` also exercise
simple native windows and focus. For selectors shared with the GEM window
path, the rows below cite production behavior through `gemwindows.c` or
`frames.c`. Test-only receipt launch and fault-injection helpers do not add
numeric production selectors.

The selector count understates the interface. Examples of independently
selectable actions are CONTEXT read/write/size, five BACKGROUND actions,
seven PEER_QUERY views, two ENDPOINT_BARRIER actions and five STREAM_RECEIPT
actions. STREAM_BATCH has six primary actions, including QUERY with eight
scalar fields. Count the fields separately from the publication transitions.
STREAM_READ includes a provenance-aware consume path as well as ordinary
consumption. LAUNCH_ATTACH accepts legacy scalar or native vector inputs and
independently requests observation and console assignment. These dimensions
must appear in the final semantic accounting. Counting every flag value as
a distinct operation would also count such choices as rectangle extents and
blocking mode. Use distinct state transitions and independently accessible
services as the comparison unit.

## #915 disposition inventory

All libaes source paths below are relative to `lib/aes`. Fixture names are
relative to `tests/cuis`. The destination is a proposed direction. Each
fixture names existing regression evidence to carry forward.

### Endpoint and peer registry

| Selector | Production consumer | Current authority and data boundary | Proposed destination and reason | Regression fixtures |
| --- | --- | --- | --- | --- |
| 0 SESSION_START | session.c, desk/x32/desklibaes.c | Registers the current PROCESS by default or allocates another client for that PROCESS. Returns an opaque handle | Retain endpoint creation with explicit endpoint identity | session.c, client_identity.c, app_context.c |
| 1 SESSION_QUERY | session.c | Tests ownership and liveness of a handle without copying data | Consolidate validity into endpoint authentication or a typed endpoint snapshot | session.c, app_context.c |
| 2 SESSION_END | session.c | Retires the caller's endpoint and detaches shared resources. PROCESS exit also retires clients | Retain authoritative retirement and wakeup | session.c, exit_unwind.c, stream_lifetime.c |
| 26 SESSION_LABEL | application.c | Copies bounded opaque label bytes for an owned endpoint | Consolidate into endpoint metadata publication. GEM label normalization stays in libaes | application.c, peers.c |
| 27 LABEL_FIND | application.c | Copies a bounded lookup key. Returns the oldest matching live endpoint | Consolidate into registry lookup using an indexed key | application.c, peers.c |
| 75 PEER_NEXT | application.c, lifecycle.c | Enumerates live endpoints after a monotonic handle. No borrowed pointer | Consolidate with a record-producing registry walk | client_identity.c, peers.c, lifecycle.c |
| 76 PEER_QUERY | application.c, lifecycle.c, menubar.c | Seven views across label, tag, role/state, active/background selection and identity. Label and identity are copied from snapshots | Consolidate peer fields into one record. Obtain active/background from authoritative focus/surface state | peers.c, client_identity.c, gem_lifecycle_native.c |
| 77 SESSION_TAG | application.c, lifecycle.c | Owner updates a scalar GEM policy tag, used for APP/ACC and termination consent | Consolidate with metadata publication using opaque data. Interpret GEM policy in libaes | peers.c, lifecycle.c |
| 78 PEER_RAISE | application.c | Authorized caller changes another endpoint's stacking and focus, subject to capture and display exclusion | Consolidate with activation where the target is an endpoint. Preserve group order | peers.c, focus.c |

### Windows and focus

| Selector | Production consumer | Current authority and data boundary | Proposed destination and reason | Regression fixtures |
| --- | --- | --- | --- | --- |
| 3 WINDOW_CREATE | gemwindows.c | Allocates a bounded owned object and short visible identifier. Returns private handle | Consolidate allocation and initial geometry. Return identifiers with creation | windows.c, window_api.c |
| 4 WINDOW_CONFIGURE | gemwindows.c | Applies scalar geometry and reroutes hit testing and damage | Consolidate in one atomic geometry update | windows.c, controls.c, visibility.c |
| 5 WINDOW_DESTROY | gemwindows.c | Retires owned window and releases routing and queue state | Retain explicit retirement | windows.c, focus.c, pointer.c |
| 6 WINDOW_SHOW | gemwindows.c | Shows owned window and updates global stack | Consolidate visibility with open-time geometry publication | visibility.c, window_api.c |
| 7 WINDOW_HIDE | gemwindows.c | Hides without freeing the object, clears focus/capture as needed | Consolidate in the same visibility transition | visibility.c, focus.c |
| 8 WINDOW_RAISE | gemwindows.c | Moves owned window to front and may activate it | Consolidate into ordered placement with a defined activation result | visibility.c, notices.c |
| 9 WINDOW_LOWER | gemwindows.c | Moves owned window behind others and resolves focus | Consolidate into ordered placement | visibility.c, focus.c |
| 15 FOCUS_QUERY | gemwindows.c, frames.c | Returns scalar focus state against window identity | Consolidate with window snapshot | focus.c, gem_focus.c |
| 34 WINDOW_IDENTIFY | gemwindows.c | Translates owned native handle to globally visible short identifier | Remove as a round trip. Return both identities at creation. Keep global allocation until there is an equivalent shared directory | windows.c, window_at.c |
| 37 WINDOW_OUTSET | gemwindows.c | Sets outer hit/render margins for owned window | Consolidate with bounded geometry. Derive asymmetric frame layout in libaes | background.c, window_at.c |
| 38 WINDOW_POLICY | gemwindows.c | Controls native activation behavior for owned window | Move GEM activation policy to libaes. Retain the minimum input routing contract | focus.c, controls.c, input_history.c |
| 41 STACK_QUERY | gemwindows.c | Copies top/bottom stack snapshot into validated scalar outputs | Consolidate into an ordered snapshot with one copyout record | notices.c, window_api.c |
| 42 WINDOW_INFO | gemwindows.c | Copies visible state, owner and neighbors for a public identifier | Consolidate record fields with stack/focus snapshot | notices.c, window_api.c |
| 55 WINDOW_CONTENT | gemwindows.c | Defines owned content rectangle via insets for input routing | Consolidate with geometry using explicit content bounds | controls.c, gem_tracking.c |
| 57 WINDOW_CORNER | gemwindows.c | Defines owned sizing hit extent | Move GEM gadget classification to libaes once routed input preserves exclusive drag/cancel semantics | controls.c, gem_tracking.c |
| 59 WINDOW_AT | gemwindows.c | Hit-tests shared visible stack. Returns short global ID | Retain shared hit testing for overlapping windows and foreign owners | window_at.c, gem_windows.c |
| 63 WINDOWS_RESET | gemwindows.c | Bulk owner cleanup for wind_new, also reached during accessory close | Consolidate with bounded owner retirement. Preserve atomic removal before callbacks or redraw observation | window_api.c, gem_lifecycle_native.c |

### Display, surfaces and capture

| Selector | Production consumer | Current authority and data boundary | Proposed destination and reason | Regression fixtures |
| --- | --- | --- | --- | --- |
| 35 DISPLAY_LOCK | gemwindows.c, frames.c, forms.c, desktop.c, shell_buffer.c, shell_metadata.c and other paint paths | Recursive display exclusion, with blocking and poll behavior. Releases on owner death | Retain lease semantics during x32 cutover. Review physical presentation ownership with CDIS | display.c, gem_update.c, exit_unwind.c |
| 36 WINDOW_REGION | gemwindows.c, frames.c | Copies indexed visibility rectangles from shared clip and stack state | Consolidate with background visibility snapshot. Keep iteration order stable for one update epoch | regions.c, window_api.c |
| 47 MOUSE_LOCK | forms.c, formbutton.c, fsel.c, menubar.c, popup.c, draw.c, gemwindows.c | Recursive pointer capture with blocking and fresh-grab semantics | Consolidate pointer and key ownership only where their lifetimes can share a lease model | mouse_control.c, gem_mouse.c, gem_menubar.c |
| 48 KEYBOARD_LOCK | forms.c, fsel.c | Owner controls modal keyboard routing and release | Consolidate alongside pointer capture while supporting independent release | focus.c, gem_forms.c, file_selector.c |
| 49 DISPLAY_REDRAW | gemwindows.c, draw.c, forms.c, frames.c | Display owner invalidates a rectangular area and triggers shared damage | Consolidate with damage publication. Review compositor ownership with CDIS | object_draw.c, gem_draw.c |
| 50 SURFACE_REGISTER | menubar.c | Changes menu surface registration subject to display and capture ownership | Consolidate uninstall and publication under the surface lifetime contract | surfaces.c, gem_menubar.c |
| 51 SURFACE_STATUS | menubar.c, draw.c | Reports owned/dirty state, optionally consumes flags, or re-dirties the surface | Consolidate as a surface state snapshot and explicit damage acknowledgement | surfaces.c, gem_menubar.c |
| 53 SURFACE_BEGIN | menubar.c | Reserves staged painter/height under display exclusion | Consolidate staged surface updates only if clipping works during staging | surfaces.c, object_draw.c |
| 54 SURFACE_END | menubar.c | Commits or cancels that painter's staged state | Consolidate with surface publication and preserve rollback on failed paint | surfaces.c, gem_menubar.c |
| 60 BACKGROUND | desktop.c | Registers/removes bottom owner, reads state, or acknowledges/retries paint | Consolidate with surface lifetime/damage. Desktop object trees stay in libaes | background.c, window_desktop_api.c |
| 61 BACKGROUND_REGION | desktop.c | Copies indexed visible bottom-surface rectangles | Consolidate into the same visibility snapshot as window regions | background.c, regions.c |
| 62 DISPLAY_INFO | desktop.c, gemwindows.c | Four scalar values combine physical dimensions with work insets and bottom owner | Move physical dimensions to CDIS/VDI. Snapshot GUI ownership and insets together | window_desktop_api.c, window_api.c |

### Input outside the #930 wait contract

| Selector | Production consumer | Current authority and data boundary | Proposed destination and reason | Regression fixtures |
| --- | --- | --- | --- | --- |
| 33 INPUT_STATE | events.c, gemwindows.c | Registered client reads current position/buttons/modifiers by copyout | Retain one coherent non-consuming input snapshot | input_state.c, gem_input.c |
| 46 INPUT_INTERVAL | events.c | Reads or updates shared click interval used by kernel predicates. AES maps rate indices | Retain kernel duration if needed by #930. Keep rate translation in libaes | gem_buttons.c, input_history.c |
| 56 CONTROL_READ | gemwindows.c, draw.c | Owner copies native control data before consuming it | Consolidate routed input records. Move gadget recognition to libaes where ordering and capture permit | controls.c, gem_tracking.c |
| 58 POINTER_STYLE | graphics.c | Copies bounded cursor form and applies gated shape/visibility | Keep owner decision in input coordination. Move device/rendering handoff to display owner | pointer_style.c, graphics.c |
| 71 KEYMAP_LOOKUP | desk/x32/desklibaes.c | Scalar lookup through the BIOS keyboard map | Move to BIOS/XBIOS after verifying that replacement preserves shifted desktop shortcuts | keymap.c, x32 desktop keyboard coverage |

### Queue and notice operations

| Selector | Production consumer | Current authority and data boundary | Proposed destination and reason | Regression fixtures |
| --- | --- | --- | --- | --- |
| 30 STREAM_WRITE | application.c, menubar.c, gemwindows.c | Checks live destination and sender authority. Copies a bounded packet before appending with provenance | Generic endpoint transport candidate. Retain kernel-derived sender identity and atomic append | streams.c, stream_lifetime.c, gem_messages.c |
| 31 STREAM_READ | lifecycle.c | Owner copies bytes and optional origin before consuming | Consolidate read paths around one checked transfer with origin and an exact head token | streams.c, receipt_runtime.c |
| 88 STREAM_PEEK | lifecycle.c | Copies head content without consuming, allowing AES lifecycle interception | Consolidate with conditional consume of the exact snapshot. Keep AP_TERM/AC_CLOSE decoding in libaes | lifecycle.c, stream_lifetime.c |
| 89 STREAM_PENDING | lifecycle.c | Scalar queued-byte observation for lifecycle ordering | Consolidate into queue head snapshot. Preserve receipt and lifecycle ordering | lifecycle.c, stream_lifetime.c |
| 39 NOTICE_PEEK | gemwindows.c | Copies next native notice identity without clearing it | Consolidate with event snapshot and exact acknowledgement | notices.c, gem_messages.c |
| 40 NOTICE_PUBLISH | gemwindows.c | Owner converts exact pending notice to queued payload. Backpressure leaves the notice pending | Retain atomic queue commit with an exact token. Encode WM_* in libaes | notices.c, gem_messages.c |

### Accessory entries and live settings

| Selector | Production consumer | Current authority and data boundary | Proposed destination and reason | Regression fixtures |
| --- | --- | --- | --- | --- |
| 72 ENTRY_PUBLISH | application.c | Copies a bounded entry into an empty slot owned by the registering client | Consolidate as endpoint metadata or move directory to the runtime owner. Preserve distinct entries per owner | entries.c, gem_menubar.c |
| 73 ENTRY_OWNER | menubar.c, lifecycle.c | Returns current session handle for slot | Consolidate owner and payload snapshot. Preserve stale-slot protection | entries.c, lifecycle.c |
| 74 ENTRY_READ | menubar.c | Copies payload only from the expected owner | Consolidate with slot snapshot while retaining owner validation at dispatch | entries.c, gem_menubar.c |
| 64 SETTING | gemwindows.c | Global bounded defaults with paired updates under display ownership and unset bits | Move live defaults to userspace. Keep local WF_COLOR overrides separate and retain coherent WF_DCOLOR | application.c, window_api.c |
| 65 CONTEXT | shell_buffer.c, shell_metadata.c | Bounded shared binary copy/size and atomic replacement. Three live slots | Move live state to userspace. Preserve 4192-byte initial shell contents, growth to 32767, prefix writes, atomic desktop command/directory, and the empty scrap path | contexts.c, shell_buffer.c, shell_metadata.c, gem_chain.c |

## Later selectors and the shared migration scope

| Selector | Production path | Scope |
| --- | --- | --- |
| 93 LAUNCH_ATTACH | children.c observed/console launch | #1118 removes loader invocation from GUI authority. Terminal association is coordinated with #1110 |
| 94 STREAM_RECEIPT | children.c CH_EXIT publication | #1118 changes binding from private observer tags to retained process descriptor descriptions. GEM encoding stays in libaes |
| 95 ENDPOINT_BARRIER | lifecycle.c | Audit acquire/release and shutdown ordering with #915 queue consolidation |
| 96 STREAM_BATCH | lifecycle.c via transport.h, desk/x32/desklibaes.c | Audit staged shutdown publication, drain boundary and reply recovery. Desktop accesses it directly |
| 97 ENDPOINT_FD | application.c | Preserve #930's pollable endpoint contract. Two actions acquire/release the descriptor |

The #915 reduction target should be established from the remaining independent
operations after the window, receipt and surface contracts are reviewed.
Remaining candidates include the BIOS keymap lookup and repeated observations
in publication paths. A shared record can eliminate repeated observations and
publication steps.

Libaes uses a boot-volume file lock and two checked generations for writable
WF_DCOLOR storage. Existing GEMDOS Fopen, Fread, Fwrite, Fclose and Fsync supply
the I/O. Native FAT preserves FreeMiNT's explicit deny-share and O_CREAT bits
and reuses the ordinary descriptor retirement path. The RAM filesystem
covers read-only or unavailable boot media and supplies shared runtime
storage that works with the desktop absent. The persistent EMUDESK.INF
retains its independent format and ownership.

## #1118 first implementation boundaries

### Generalize Pfork before changing libaes

`bdos/proc_clone.c` rejects a non-sole caller in both `return_clone` and
`proc_clone_prepare_saved_return`. `return_clone` also rejects ASPACE
peers. `bdos/kproc.c:kproc_clone_private_runtime` assumes the head THREAD
is the sole thread and the source PROCESS owns the root's mappings.
`bdos/kaspace.c:kaspace_private_source_owned` independently checks scope
members and attachment leases. Removing only the front-end restrictions
would still reject eligible roots and leave the ownership model unresolved.

Use the saved syscall's executing THREAD and retain the calling PROCESS and
source ASPACE through construction. The child gets a single fresh THREAD
with the saved register, stack and signal continuation and a child return
of zero. Preserve the parent PID return and its independent wait right.
Other THREADs' stacks may be present as virtual memory, but their scheduler
identities, pending waits and cleanup scopes belong to their original owners.
Keep the existing PROCESS-local descriptor/CWD snapshot and check TLS on
each architecture's saved-return path.

`kaspace_clone` already excludes root mutations and active copy leases
during COW construction. Generalization needs a consistent policy for which
common and peer-owned mappings are visible to the caller, which explicit
shares survive, and which remain private COW. Reconcile this with source
metadata capture, page faults and publication validation. Check that the
owning peer can exit or unmap without invalidating the child's captured
private copy. Keep the saved-return test probe's current behavior separate
from the public fork change. Review Pvfork's calling-THREAD wait and committed
replacement release separately.

After multithreaded fork, only the invoking THREAD survives in the child.
Copied runtime locks can still carry vanished owner state. Coordinate
pt/libc's fork-to-exec contract and any atfork hooks with the SDK before
advertising post-fork library calls. Test raw fork continuation and
`Pexecve(200)` failure without relying on child-side allocation or arbitrary
libaes calls.

### Process descriptors and publication

Use a private XFS device description with one retained canonical
`PROCESS_OBSERVER`. Use `cuis_endpoint_fd` as evidence that an anonymous
XFS device can integrate with generic poll. Its current endpoint publication
is separate from PROCESS admission. The process descriptor needs a
reservation/install step in the same no-fail publication boundary as the
child. Reserve the local handle, description and observer before admission.
When the ABI uses an output record, retain checked output authority through
publication and complete copyout before the child becomes runnable.
On earlier failure, release the reservation and staged observer.

Proposed read contract for review: accept exactly one fixed-width
`PROCESS_COMPLETION` record. Return EAGAIN while running. After publication,
readiness is level-triggered and a successful read returns the size of that
same immutable record on every read. A copyout fault leaves it observable.
Use existing completion publication and `fpoll_notify` in KPROC. Duplicate
descriptors share the description, with independent close rights. Default
the creation descriptor to close-on-exec and close-on-fork. Exclude it from
the observed child's inheritance even when its resource snapshot is otherwise
complete. Final close drops observation. Pwaitpid independently owns reaping.
Review exact error codes and public layout with the SDK.

### Observed launch and recovery

Today `attach_launch_owned` in `aes/cuis_session.c` binds a receipt to an
unstarted PROCESS under GUI exclusion and then commits runnable publication.
`lib/aes/children.c` scans bound receipts using PROCESS_EXEC_SNAPSHOT, encodes
CH_EXIT, and drives PREPARE/COMMIT/ACK/RECLAIM. Endpoint polling discovers
those rights through `receipt_wait_handles`. This arrangement gives the
publisher a view of all relevant completion orders.

Replace it with a preauthorized endpoint reservation before ordinary launch
and bind the resulting retained process description by exact reservation
generation. A PID or recycled local FD number is insufficient. While the
endpoint has an unresolved launch reservation, hold CH_EXIT delivery for
that endpoint since the missing completion may precede an already-bound
one. Test an early completion, a later completion, and delayed binding in
that order. Resume publication by canonical completion ordinal when the
reservation resolves. Continue unrelated endpoint traffic while ordering is
held.

Before enabling runnable launch, review the recovery handoff that makes the
exact descriptor binding or prepublication abort discoverable by another
THREAD after publisher cancellation. The handoff needs to outlive the
launching THREAD, distinguish an unstarted reservation from an admitted
child, and prevent later FD reuse from binding a different PROCESS. A
descriptor returned only in the publisher's return register cannot supply
that guarantee. Test cancellation on each side of admission and binding,
and endpoint retirement during the same interval. Keep the ordering barrier
bounded and ensure that recovery can release it even when the creator never
returns to libaes.

### Launch attributes, terminal and deferred successor

`Pexecve(0/100/200)` already carries captured path and vectors. Extend
the existing vector loader with reviewed typed launch attributes for
child-only CWD/default drive, startup accessory role and the optional exact
counted command tail. Keep the calling PROCESS's CWD unchanged. Preserve
synchronous setup and loader errors. Ordinary runnable creation can return
a descriptor at admission. Deferred successors need a distinct operation
that validates the replacement before exchanging it, and activates only at
final predecessor PROCESS retirement.

CUIS currently attaches the console owner and clears GUI routing state
before the child starts. Move terminal setup to inherited/redirected
descriptors or generic launch attributes with #1110. If using a fork-to-exec
continuation, it must report setup or loader failure to the parent via a
close-on-exec handshake that distinguishes success from failure and child
abandonment. A target executable must never start when setup fails.
Test nested leases, update-lock ownership, and both failed and successful
classic BIOS/GEMDOS console I/O.

### Cutover and verification order

1. Land saved-return and root ownership support with x32, ARM MMU and m68k
   MMU coverage for anchor, non-anchor and shared-ASPACE callers, concurrent
   sibling mapping activity, rollback and one surviving child THREAD.
2. Prove descriptor installation and completion in those native lanes,
   including headless builds, full status, reaping before read, duplication,
   inheritance, close during wait, failure injection and owner exit. Extend
   `tools/test-process-observer.py` and descriptor/poll regressions.
3. Prove descriptor-based receipt ordering and recovery. Extend
   `tools/test-cuis-receipts.py`, `tools/test-cuis-observers.py`,
   `tests/cuis/gem_launch.c` and the native child-completion fixtures.
4. Switch shell callers and test `gem_argv.c`, `gem_explicit.c`,
   `gem_chain.c`, native desktop/RCS and terminal lanes. Preserve CH_EXIT
   and no-CH_EXIT behavior, SW_DEFDIR, accessory role before preinitializers,
   binary tail and failed successor replacement.
5. Remove S_PROCEXEC dispatch, discovery and the request ABI after its
   consumers switch. Keep canonical observers, lifecycle and the internal
   loader transaction. Check the old call/discovery returns EINVFN.
6. Review the #915 ABI with explicit signatures, semantic counts and an
   ownership map before the GUI cutover. Run sanitizer, malformed-argument,
   fault/retirement and concurrency tests. Repeat the native GEM clients,
   desktop/RCS, non-GUI builds and legacy ROM lanes. ARM SVC #21, m68k native
   CUIS traps and ParaTOS adapters should consume the same fixed-width semantic
   ABI after the x32 contract is accepted.
