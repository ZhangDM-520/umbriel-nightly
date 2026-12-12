# nightly integration manifest

`nightly` is rebuilt, not appended to. Reset to `upstream/main`, merge the members below in this order with `--no-ff`, then commit this file last. This file exists only on `nightly`; drop it before any upstream-facing use.

The 2026-12-12 replay pins 19 members on upstream `ae24886b`. Each member merged individually against the pinned base before the ordered replay.

| #  | Branch                                | PR          | Owner        | Note                                                                             |
| -- | ------------------------------------- | ----------- | ------------ | -------------------------------------------------------------------------------- |
| 3  | `feat/scratchpad-blur-strength`       | —           | `scratchpad` | clean                                                                            |
| 27 | `title-bar-overlay`                   | —           | `titlebar`   | clean; base of the overlay stack                                                 |
| 28 | `title-bar-overlay-drag-pill`         | —           | `titlebar`   | clean; stacked on 27                                                             |
| 5  | `rejected/titlebar-adaptive-color`    | closed #735 | `titlebar`   | clean; stacked on 28                                                             |
| 6  | `render-scale`                        | #573        | `render`     | clean                                                                            |
| 7  | `downsample-box`                      | #575        | `render`     | clean; stacked on 6                                                              |
| 14 | `feat/resize-physics`                 | —           | `drag`       | clean; ships `drag/resize_physics`                                               |
| 16 | `fix/resize-lag`                      | —           | `drag`       | **C8**; rebased on #1023                                                         |
| 17 | `feat/scratchpad-restore-fade`        | —           | `scratchpad` | **C9**                                                                           |
| 18 | `fix/overview-scratchpad-fade`        | #898        | `scratchpad` | clean                                                                            |
| 19 | `feat/scratchpad-drop-adopt`          | —           | `scratchpad` | **C11**                                                                          |
| 31 | `rejected/scrolling-underfull-align`  | #713        | `layout`     | new member 2026-12-09; ships `underfull_strip = "start"` to the sibling fixtures |
| 20 | `fix/tiled-drag-detach-animation`     | —           | `drag`       | rebased on #1023                                                                 |
| 21 | `fix/floating-drag-restore-animation` | —           | `drag`       | rebased on #1023                                                                 |
| 25 | `perf/overview-local`                 | —           | —            | **C19**                                                                          |
| 30 | `xwayland-gtk-frame-extents`          | —           | —            | clean                                                                            |
| 32 | `feat/g2-squircle-corners`            | #1113       | `render`     | G2 L4 corner coverage                                                            |
| 33 | `fix/floating-minimize-stacking`      | #1130       | `animation`  | keep the minimizing window visible during focus handoff                          |
| 34 | `fix/scratchpad-launcher-token`       | —           | `scratchpad` | **C20**                                                                          |

## Pinned inputs

- `feat/scratchpad-blur-strength` at `a30fcf9ca2b0e7ae0ab78e6a18b10733fa9f8a65`
- `title-bar-overlay` at `bd1c97684cce9aacf212429bc02835d3b917257a`
- `title-bar-overlay-drag-pill` at `94a8ece71568137bc51c31ef953c3f4fe8298df2`
- `rejected/titlebar-adaptive-color` at `4f2dae8a14d39ed47d69a302c7ded1c18f109914`
- `render-scale` at `e21aca9a9cab1b167cdd295f67586a02f77737aa`
- `downsample-box` at `6e17afff028e64dd3bb0c659d942b22e13d834bf`
- `feat/resize-physics` at `dd03df4c80daee3f158329f084419f5ef6c6d708`
- `fix/resize-lag` at `c04f6fde29ad9cf45b504f60c977ba251eaa9be3`
- `feat/scratchpad-restore-fade` at `c07e56fbde51841cf602c62795ca7b8f507c2c35`
- `fix/overview-scratchpad-fade` at `883dd8fa8d22a8680d7a488ddb62f0e69551100e`
- `feat/scratchpad-drop-adopt` at `cbc66f076a39fcbf9c73ab33c17c4e0b2ba35ef3`
- `rejected/scrolling-underfull-align` at `17d186cadabde9c1b923904c2c9fd6d792d0350e`
- `fix/tiled-drag-detach-animation` at `c127319747e8bbe558c206c8b87894c8fb1ab2cf`
- `fix/floating-drag-restore-animation` at `ef83ad07aebdf2f649ba72b5590692c0f4d7456a`
- `perf/overview-local` at `b50a83dced152c049b3e28ac2f8e870c2e4defb9`
- `xwayland-gtk-frame-extents` at `ecaa9b0f5cb67dd32f518683f9dda2a959fa6539`
- `feat/g2-squircle-corners` at `93e79c191643a1309b8600ca82f0da96a3e4ad80`
- `fix/floating-minimize-stacking` at `1bfebfd448237a26b47ebafddd53a728af449f9d`
- `fix/scratchpad-launcher-token` at `674aa298d71174fd0d809502d3f875e314d84b6d`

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

## Verification

Run the debug build, fresh Meson units and doc-sync, clang-format, clang-tidy, docs format, and the full headless harness at four instances. Stress new and materially changed checks and compare unexpected failures with pristine pinned upstream. The final source and fixture run passed 597 of 600 headless checks. The three failures reproduced on pristine `ae24886b` with the same signatures:

- `animation/drag_toggle` reported a re-tile width of 2 halfway through the animation.
- `output/two_output_containment` missed a frame change at the home strip edge.
- `protocol/color_management` reported an unexpected extended-linear transfer function on the probe surface.

Meson passed 196 of 197 runnable checks, including doc sync and the L4 corner test. The EGL import flag check failed on both trees. `eis-socket` and `global-shortcuts-store` could not link on either tree because of the host's GCC 17 `std::filesystem` ABI. The debug build, source and Markdown format checks, and clang-tidy passed.

The scratchpad opacity control failed the focused-ring and card-shadow checks. Removing either layer-client protocol binding failed the corresponding launcher or scale-hint check. Existing checks did not distinguish removal of the resize release flush. The C19 cache key and both C11 resize guards lack independent negative controls.

The targeted stress gate passed 120 runs across 15 checks with up to four concurrent compositor instances.

## Publication

The candidate is staged for review. The fork lease is `c83d77bbdb071abe54a3a5ce836a63ef765b05f0`.
