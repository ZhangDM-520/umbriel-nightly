# nightly integration manifest

`nightly` is rebuilt, not appended to. Reset to `upstream/main`, merge the members below in this order with `--no-ff`, then commit this file last. This file exists only on `nightly`; drop it before any upstream-facing use.

The 2026-12-17 manifest tracks 25 fork members and two upstream PRs on upstream `d58c4eb2`. Each member merged individually against the pinned base.

| #  | Branch                                | PR          | Owner        | Note                                                                             |
| -- | ------------------------------------- | ----------- | ------------ | -------------------------------------------------------------------------------- |
| 3  | `feat/scratchpad-blur-strength`       | —           | `scratchpad` | clean                                                                            |
| 27 | `title-bar-overlay`                   | —           | `titlebar`   | clean; base of the overlay stack                                                 |
| 5  | `rejected/titlebar-adaptive-color`    | closed #735 | `titlebar`   | clean; stacked on 27                                                             |
| 6  | `render-scale`                        | #573        | `render`     | clean                                                                            |
| 7  | `downsample-box`                      | #575        | `render`     | clean; stacked on 6                                                              |
| 14 | `feat/resize-physics`                 | —           | `drag`       | clean; ships `drag/resize_physics`                                               |
| 16 | `fix/resize-lag`                      | —           | `drag`       | **C8**; rebased on #1023                                                         |
| 17 | `feat/scratchpad-restore-fade`        | —           | `scratchpad` | **C9**                                                                           |
| 19 | `feat/scratchpad-drop-adopt`          | —           | `scratchpad` | **C11**                                                                          |
| 31 | `rejected/scrolling-underfull-align`  | #713        | `layout`     | new member 2026-12-09; ships `underfull_strip = "start"` to the sibling fixtures |
| 21 | `fix/floating-drag-restore-animation` | —           | `drag`       | rebased on #1023                                                                 |
| 25 | `perf/overview-local`                 | —           | —            | **C19**                                                                          |
| 30 | `xwayland-gtk-frame-extents`          | —           | —            | clean                                                                            |
| 32 | `feat/g2-squircle-corners`            | #1113       | `render`     | G2 L4 corner coverage                                                            |
| 34 | `fix/scratchpad-launcher-token`       | —           | `scratchpad` | **C20**                                                                          |
| 35 | `feat/floating-drag-pill-inside`      | —           | `drag`       | —                                                                                |
| 36 | `feat/floating-window-placement`      | —           | `layout`     | —                                                                                |
| 37 | `feat/launcher-process-handoff`       | —           | —            | —                                                                                |
| 39 | `fix/mixed-directional-focus`         | —           | `focus`      | —                                                                                |
| 40 | `fix/overview-card-drag-navigation`   | —           | `overview`   | —                                                                                |
| 41 | `fix/tiled-release-stacking`          | —           | `drag`       | —                                                                                |
| 42 | `feat/tiled-corner-mask`              | —           | `render`     | —                                                                                |
| 43 | `feat/titlebar-action-gestures`       | —           | `titlebar`   | —                                                                                |
| 44 | `fix/declarative-cursor-resolution`   | —           | `input`      | —                                                                                |
| 45 | `fix/overview-floating-overhang-fade` | —           | `overview`   | —                                                                                |

## Upstream-PR

| PR    | Ref                | Note                                                 |
| ----- | ------------------ | ---------------------------------------------------- |
| #1172 | `upstream/pr/1172` | supersedes retired `fix/tiled-drag-detach-animation` |
| #1120 | `upstream/pr/1120` | —                                                    |

## Pinned inputs

- `feat/scratchpad-blur-strength` at `2287fd6768f2fb86fe58ff5a1dc907ccc82d5037`
- `title-bar-overlay` at `8b47056673218c0841a4f56818bd1bfe5a86d727`
- `rejected/titlebar-adaptive-color` at `e6f6dba177c7cea2b85c826d27ce07a21cf75251`
- `render-scale` at `43372f7e1df752d47e4c38270ed90998f2fc7f55`
- `downsample-box` at `527cc297890f3237ea519a82ddc576946e7a9169`
- `feat/resize-physics` at `714e0bf02d8b7d0d889a211ebaad3fda43883dd3`
- `fix/resize-lag` at `045485b3ebbe2aae605532986af02500dc30968e`
- `feat/scratchpad-restore-fade` at `e03c40665a8f888775791d5b528bdb6978ccffa5`
- `feat/scratchpad-drop-adopt` at `aa5c034436ccb2573108c173f31863ef8ae9899f`
- `rejected/scrolling-underfull-align` at `0505e0c08cccf55a6ad8a12da2d6d751615e18e1`
- `fix/floating-drag-restore-animation` at `bc684b734e8a4f0c6f6d60cd3c0da40a5f31956c`
- `perf/overview-local` at `256fcf392cd472ae5a0bbf414c7fe219b0147d8a`
- `xwayland-gtk-frame-extents` at `7600985d4ed3ef6290a0b64564ab214c5d5d95fd`
- `feat/g2-squircle-corners` at `e9a973d20dd840168635e885e6f4e1a288d33d53`
- `fix/scratchpad-launcher-token` at `dbc140f098fc4e72ed2b17e8e37ac53128da8592`
- `feat/floating-drag-pill-inside` at `e963ebc0961b40c14cdd195718d8ce07e2052852`
- `feat/floating-window-placement` at `a7f837c66b0c36f1ac76feacf35cf1089092f3d4`
- `feat/launcher-process-handoff` at `65a85e4879191e63ba9e69c1ba495f0bbdf75a80`
- `fix/mixed-directional-focus` at `ca74e4bc4a8f38698e621fed7afffc910cd8411c`
- `fix/overview-card-drag-navigation` at `3eca7944849398e94eba28068da3c762d8d42671`
- `fix/tiled-release-stacking` at `09c8c67ff63012fde10aac7a8af25a1fe1b0099c`
- `feat/tiled-corner-mask` at `9b9cebbb0d3b88df574187743571db72bd485492`
- `feat/titlebar-action-gestures` at `18f1999ee0dd5816f64d7ce67509fbfcb35c885f`
- `fix/declarative-cursor-resolution` at `b521fd310e52d1da098fabd5a2ecd7445d9f9a52`
- `fix/overview-floating-overhang-fade` at `59b3eab2d87ce12128fd19c5450378e93144880d`
- \#1172 at `f34581598e1ed9cdef759899e3b1e784085c1753`
- \#1120 at `f17e3ea3827130b8e07ca74c73e8a123814455a7`

## Conflicts

Ownership is decided against `upstream/main`, not against this branch. Every collision recorded here is between two accepted changes and belongs to this branch, because the members were rebased until each one merged into the pin cleanly. Stage explicit paths and leave member branches untouched.

Upstream split `Cursor` by concern, so every branch edit that used to sit in `src/input/cursor.cpp` now lives in `src/input/cursor_grab.cpp`. A rebase resolves those by re-homing the branch's own lines into the new file rather than by accepting either side wholesale.

### C8 — 16 × 14, the resize-physics lifecycle

A floating release must flush the last pointer target before it finishes the resize, and the physics teardown must still run after it.

- `cursor.cpp` — `flushResizeTarget()`, then `finishFloatingResize()`, then `endResizePhysics()`, inside the `floatingResize->view != nullptr` guard.
- `view.cpp`, `view_state.cpp` — `cancelResizeGrab()` supersedes the inline `cursor->resetMode()` block at both call sites.
- `view_role.cpp` — keep the pointer-resize settle and its `endResizePhysics()` call.
- `view_floating.cpp` — keep `clearPointerResizeSettling()` and the method itself.
- `view_lifecycle.cpp` — the adaptive title-bar `syncContent` and the resize commit tick are independent; both run.

### C9 — 17 × 3, `docs/user/animation.md`

The scratchpad transition cell carries both the restore fade and the nightly's `blur_strength` field: `Scratchpad show and hide, a window leaving for its workspace, and its backdrop`.

### C11 — 19 × 14, `src/workspace/scratchpad.cpp`

`isCarried()` is `Cursor::isDraggingView()` behind a null check, so it covers a drag but not a resize grab. The usable-area remap keeps the resize clause:

```cpp
        if (entry.scratchpad != name
            || entry.view == nullptr
            || isCarried(entry.view)
            || (cursor != nullptr && cursor->isResizingView(entry.view))) {
```

Pad removal cancels both a resize of the pad workspace and a drag or resize of a member.

Do **not** widen `isCarried()` to cover resizing: it is also the admission and restore guard, where a resize grab is cancelled rather than the operation refused.

Falsification, honestly reported: the drag half is pinned by `scratchpad/drag_pad_actions`; both resize halves are still unobserved.

### C19 — 25 × 5, `src/overview/overview.cpp`

The pad-card alpha and the cached card layout are orthogonal. The card keeps `presentedOpacity = card.transient ? cardOpacity : view->presentedOpacity() * cardOpacity` (and writes `card.transient->opacity`), and the layout cache keys on that same `presentedOpacity`, so a fade invalidates the cache as it should. `finishAnimation` keeps the nightly's `applyProgress()` / `dropTransientCards()` / `commitOverviewDismissal()` sequence.

### C20 — launcher activation and fractional-scale harness support

The layer harness client includes and binds both protocols. Its registry handler keeps the fractional scale manager for scaled layers and XDG activation for inherited launcher token tests.

### C21 — underfull alignment and tiled-edge checks

Apply the retained branch's `underfull_strip = "start"` cutover to all remaining harness fixtures. The tiled-edge fixture still checks drag travel and the settled position.

### C22 — animated restore and the title-bar fixture

Compare title-bar and client alignment during the transition, then advance the frozen animation clock with the client still stopped. Check the same strict 480×300 size before and after client acknowledgment.

### C23 — L4 mask and title-bar probes

Keep the small- and large-radius glyph and control checks. Use a larger L4 contour for the outside-mask probes so they stay outside the frame above and below the title-bar seam at both scales.

The standing backdrop helper and title-bar fill pixel sample are carried forward.

### C24 — G2 corner source and downsample shader formatting

`link_tex_program()` carries the G2 corner source buffer and the downsample flag together. Keep `sizeof(corner_src)` and pass `downsample` as the fifth `tex_frag_src` format argument.

### C25 — launcher process handoff and launch feedback

`Activation::TokenWatch` carries both pidfd-based process-liveness state and cursor-feedback scheduling. Claiming a launch closes the pidfd and clears pending feedback before assigning the origin. The header retains both `unordered_map` startup tracking and `vector` feedback tracking.

### C26 — G2, downsample and drag pill schema coexistence

Keep the G2 corner source buffer and downsample format argument together. The appearance example and unit registry retain corner shape, adaptive title-bar fields, drag-pill actions and title-bar actions. `optionalActionField()` derives a default from the concrete member when no explicit schema default is supplied; drag-pill `double_click` supplies its explicit default string.

### C27 — title-bar gestures and adaptive colour

The title-bar branch replaces the hard-coded double-click toggle with configured actions, while adaptive title-bar colour settings stay intact. Blocked title bars do not execute middle/right click or double-click actions. Left press still starts the deferred-threshold move when no action fires.

### C28 — declarative cursor resolution and overview drag cleanup

Overview drag cancellation refreshes the interactive cursor through `refreshInteractiveCursor()` and calls `handleDataDragEnded()` so edge-scroll state cannot survive the drag. Keep the drag-navigation cleanup and row settlement calls from the overview member.

## Verification

Run the debug build, fresh Meson units and doc-sync, clang-format, clang-tidy, docs format, and affected headless harness groups. Stress the floating resize seam. Compare unrelated failures with the pinned upstream.

The 2026-12-16 replay build, format checks, Markdown checks, lint, and ten targeted Meson binaries passed. The affected animation, drag, scratchpad, floating-placement, overview, launcher, title-bar, G2 corner, and render-scale fixtures passed. The floating resize, resize lag, and resize physics checks each passed ten stress runs.

The full unit recipe stopped on the known host GCC 17 `std::filesystem` ABI link failure in `eis-socket` and `global-shortcuts-store`. The animation group had one documented unrelated failure, `animation/drag_toggle`, while its other 35 checks passed.

Existing checks still do not independently falsify the C8 release flush or physics teardown when removed one at a time. The integrated geometry, release, and resize fixtures remain the available regression gate.

## Publication

The fork lease for this replay is `c9fc89beb7e5732df49e5444e14205dbfbd4644b`.
