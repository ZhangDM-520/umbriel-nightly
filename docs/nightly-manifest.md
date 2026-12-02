# nightly integration manifest

`nightly` is rebuilt, not appended to. Reset to `upstream/main`, merge the members below in this order with `--no-ff`, then commit this file last. This file exists only on `nightly`; drop it before any upstream-facing use.

The 2026-11-28 publication amendment retained 25 members from the replay on `upstream/main` at `48839a34`. The replay on `upstream/main` at `9300aa9d` has 23 members after retiring `scratchpad-close-animation` (#742, `a21c3787`) and `feat/match-is-maximized` (#917, `806b3141`), both merged upstream. Row numbers retain their publication IDs for the conflict recipes. The 23-member replay on `2ccaa789` retains the same manifest order and the standing conflict resolutions below.

The preceding 25-member replay used `upstream/main` at `b8f47045` and added the overlay stack after adaptive title-bar color. The 22-member replay uses the same base and replaces four retired drag and footprint branches with `perf/umbrielfx-bandwidth-rework` at `bd6889d5`.

The previous 23-member nightly appended `xwayland-gtk-frame-extents` at `5141ea10` directly to the 22-member tip `d5f9141f`.

The 24-member replay uses `upstream/main` at `ec129eb5`, retains the renderer work at `ff546665`, and integrates the separate alpha-spring branch at `a877d439`.

| #  | Branch                                | PR                    | Owner        | State             | Note                                                                                          |
| -- | ------------------------------------- | --------------------- | ------------ | ----------------- | --------------------------------------------------------------------------------------------- |
| 1  | `feat/cli-completions`                | #806                  | `cli`        | merged            | C7 retired at the branch. C23 adds arrange completion.                                        |
| 3  | `feat/scratchpad-blur-strength`       | —                     | `scratchpad` | **C15**           | shares `docs/user/animation.md` with 4 and 17                                                 |
| 4  | `floating-minimize-animation`         | #733                  | `minimize`   | **C1, C2**        | standing resolutions below                                                                    |
| 5  | `titlebar-adaptive-color`             | #735                  | `titlebar`   | merged            | shares `view_lifecycle.cpp` with 16                                                           |
| 27 | `title-bar-overlay`                   | —                     | `titlebar`   | **C21**           | stacked on 5                                                                                  |
| 28 | `title-bar-overlay-drag-pill`         | —                     | `titlebar`   | **C21**           | stacked on 27                                                                                 |
| 6  | `render-scale`                        | #573                  | `render`     | merged            |                                                                                               |
| 7  | `downsample-box`                      | #575                  | `render`     | **C17**           | builds on 6                                                                                   |
| 8  | `background-blur-protocol`            | #715                  | `blur`       | merged            | C3 resolved by rebase on 2026-11-19                                                           |
| 9  | `fix/drag-deform-settle-crop`         | #570                  | `drag`       | merged            | C4 resolved by rebase on 2026-11-19                                                           |
| 29 | `perf/umbrielfx-bandwidth-rework`     | #965                  | `perf`       | merged            | shared scratch pool, cache eviction, fused blur and bounded captures                          |
| 31 | `perf/alpha-spring-and-setter-guards` | #971                  | `perf`       | **C22**           | quantized alpha spring tails and focus dim seeded from vblank                                 |
| 12 | `upstream-rejected`                   | closed #559/#560/#713 | —            | merged            | shares `view_animation.cpp` with 4                                                            |
| 14 | `feat/resize-physics`                 | —                     | `drag`       | **C6, C8**        | rebased onto `ce2d8eed`; ships `drag/resize_physics`                                          |
| 16 | `fix/resize-lag`                      | —                     | `drag`       | **C8, C14**       | rebased onto `ce2d8eed`; overlaps resize physics                                              |
| 17 | `feat/scratchpad-restore-fade`        | —                     | `scratchpad` | **C9, C15**       | one commit; the empty-pad feature was dropped                                                 |
| 18 | `fix/overview-scratchpad-fade`        | #898                  | `scratchpad` | **C10, C15**      | refreshed for per-window border effects                                                       |
| 19 | `feat/scratchpad-drop-adopt`          | —                     | `scratchpad` | **C11, C14, C15** | stacked on 17; four commits                                                                   |
| 20 | `fix/tiled-drag-detach-animation`     | —                     | `drag`       | merged            | animates remaining tiles on detach; C16 updates the fixture                                   |
| 21 | `fix/floating-drag-restore-animation` | —                     | `drag`       | merged            | animates floating restore and preserves scratchpad grab positioning; C16 keeps the snap check |
| 23 | `feat/window-rule-colors`             | —                     | `rules`      | **C18**           | per-window title-bar colors                                                                   |
| 24 | `feat/window-rule-appearance`         | —                     | `rules`      | **C18**           | per-window title-bar style and drag opacity                                                   |
| 25 | `perf/overview-local`                 | —                     | —            | **C19**           | caches overview row mirrors and card layout                                                   |
| 30 | `xwayland-gtk-frame-extents`          | —                     | —            | merged            | honors GTK client-side frame extents on Xwayland                                              |

The `State` entries record the resolutions used during replay.

## Conflicts

Ownership is decided against `upstream/main`, not against this branch. A collision is **branch-owned** when the branch also fails to merge into `upstream/main`: that branch is stale against the base it targets, and the fix belongs on it. A branch that merges into `upstream/main` cleanly is **fresh**, so the collision it makes here is between two accepted changes and is this branch's job to union. C1, C2, C6, C8, C9, C10, C11, C14, C15 and C17 are fresh-side unions and this branch resolves them; C3, C4 and C5 were stale branches and were fixed at their owners; C7 was fixed at #806.

A branch-owned conflict stops the rebuild: write the report, leave the branch at the last clean merge, push nothing. That happened once in this round's preparation: `feat/resize-physics` @ `58260d32` no longer merged into `01a7828f` because upstream `2a6f837e` removed the scratchpad presentation from `View::setMaximized`, and the branch was rebased to `38d4bf31` rather than resolved here. A `resolve:` commit here is the recorded fallback only when the owner agrees it is mechanical, and it is replaced by the rebase once the owner lands one.

### C1 — 3 × 4, `docs/user/animation.md` (standing resolution, owned by this branch)

Both rewrite the `## Event tables` table; row 4 retypes every row to insert `windows_minimize` and widens the column. #733 has not absorbed the blur row, so this recurs every rebuild.

Recipe: keep row 4's whole table verbatim, then change the scratchpad row's middle cell so it reads `dim`, `blur`, `blur_strength`. Re-pad with `node tools/remark/format.mjs docs/user/animation.md`.

### C2 — 4 × 12, `src/view/view_animation.cpp`, two hunks

**Hunk 1, `View::cancelFadeAnimation`.** Union, and the order is load-bearing: `abandonMinimizeTransition()` calls `m_fade.snap(1.0)`, so `wasAnimating` must be captured **before** the minimize block:

```cpp
void View::cancelFadeAnimation() {
  const bool wasAnimating = m_fade.animating();
  // An unmap or a fresh map abandons a minimize transition. ...
  if (minimizeConcealing()) {
    abandonMinimizeTransition();
  }
  m_minimizePhase = MinimizePhase::None;
  m_fade.snap(1.0);
  setFadeAlpha(1.0F);
  releaseOpeningPresentation();
  if (wasAnimating) {
    syncAnimationEffects();
  }
}
```

**Hunk 2, the animation tick — take OURS, never theirs.** `upstream-rejected`'s side is empty, which reads as a deletion and is not one: the block is #570's deferred release re-home, and row 12 predates it. Accepting the empty side stops a drag release from ever landing its re-home. Verify with `grep -c m_releaseRehomeArmed src/view/view_animation.cpp` returning 2. Observed: deleting the `flushReleaseRehome()` call turns `drag/physics_release_settle` and `drag/settle_pinned_dialog` red.

### C3, C4 — resolved at their owners

`background-blur-protocol` and `fix/drag-deform-settle-crop` were rebased onto the base on 2026-11-19. C5 belonged to the retired footprint stack.

### C6 — 14 × this branch, resize physics union (standing resolution, owned by this branch)

Rebased onto `ce2d8eed`; the conflicts are unions with earlier members. The coalescing merge also retains `m_pointerResizeSettling` and its assignment in `finishFloatingResize` so resize physics waits for the outstanding configure.

- `view_lifecycle.cpp`: its `resetDragPhysics()` is a strict superset of the bare `m_dragPhysics = DragPhysics{}` (it also clears `m_dragResizeEdges` and unbinds the drag slot). Take its call, drop the bare assignment, and run #570's deferred re-home after it.
- `view.cpp`, `view_state.cpp`: it calls `cancelResizeGrab()` exactly where we call `flushReleaseRehome()` or `abandonMinimizeTransition()`. Union all of them; in `setFullscreen`, keep the minimize abandon block and the resize-grab block side by side.
- `view_animation.cpp`: take its tick structure (it handles grabs and resize edges) **and keep `progressed = true`** — `upstream-rejected` gates the effect sync on that flag and the branch predates the gate.
- `effect_registry.cpp`, `view.h`, `animation.md`: union. Keep the bounded-shader `else` branch and take its "dragged or resized" message; keep both method blocks; the table keeps C1 and C9's cells and gains `physics` on `windows_resize`.

### C8 — resize physics and per-frame resize targets

Keep `cancelResizeGrab()` and `applyFloatingResize()`. On release, flush the pending resize box before `finishFloatingResize()`, record whether the pointer configure is outstanding, then call `endResizePhysics()`. This releases only when resize axes are active and waits for an outstanding configure. In the animation tick, mark physics movement as progress so the renderer binds the deformation on its first active step. Preserve adaptive title-bar content sync in `View::handleCommit` and the `unmap_client` repaint commands and mapped guard.

### C9 — 17 × 3, 4 and 12, three files (standing resolution, owned by this branch)

`feat/scratchpad-restore-fade` is rebased on `ce2d8eed` and predates the minimize timeline (row 4) and the blur-strength row (row 3). It no longer carries the empty-pad feature, so the passive-backdrop sentences and the `transient/modal_follow` adjustment of the previous round are gone; only the restore fade remains. All hunks are unions.

- `docs/user/animation.md` — keep **our** event table, which carries `windows_minimize`, `physics` on `windows_resize` and `blur_strength` on `scratchpad`, and take only their scratchpad transition cell: `Scratchpad show and hide, a window leaving for its workspace, and its backdrop`. Re-pad with the formatter, which widens the third column.
- `src/view/view.h` — union. Their `beginScratchpadRestoreFade` keeps its position right after `animateFadeTo`; our minimize cluster follows it verbatim.
- `src/view/view_animation.cpp`, `View::syncAnimationEffects` — declare `const AnimationEvent fade = fadeEvent();` and keep **our** minimize branch on it: `if (fade == AnimationEvent::Scratchpad || !minimizeFadeActive())` binds, else `clearAnimationEffect(&target->node, fade)`. The name must be `fade`: the following `wlr_scene_node_set_animation` block reads it.
- `src/view/view_animation.cpp`, the animation tick — keep `progressed = true` first, take `animationEffect(fadeEvent())` for `m_customFade`, and keep **both** conditions in `builtInSlide`: `fadeEvent() == AnimationEvent::WindowsIn && !minimizeFadeActive()`.

Falsification: binding unconditionally (dropping the minimize branch) turns `animation/floating_minimize` red — "the window vanished instead of animating out". The `fadeEvent()` half is pinned by `animation/scratchpad_restore_fade` on its same-workspace and followed-move legs.

### C10 — 18 × 8, `src/overview/overview.cpp` (standing resolution, owned by this branch)

Keep `background-blur-protocol`'s `clientRegion` computation (it is read by `card.blur.update(...)` below), then apply the pad rule instead of a flat `1.0F`:

```cpp
card.blur.setAlpha(card.transient ? cardOpacity : 1.0F);
```

Falsification, honestly reported: pinning `card.blur.setAlpha(1.0F)` leaves all 33 `overview/` checks green. The union is still required for correctness — a pad card's backdrop blur must leave with it, and a client blur region must map into the card — so the follow-up belongs on the branch: pin the pad card's blur alpha mid-fade.

### C11 — 19 × 14, `src/workspace/scratchpad.cpp`, `refreshOutputGeometry` and `syncPads` (standing resolution, owned by this branch)

Row 19 routes "the pointer owns this view" through `isCarried()`, which is `Cursor::isDraggingView()` behind a null check. Row 14 had taught the same two predicates to spare a **resize grab** as well. A dragged view must not be reparented, and a resizing view must not have its box remapped underneath the grab.

- `refreshOutputGeometry` — restore the `Cursor* cursor` local the incoming commit deleted (row 19 removed it because `isCarried()` needs no cursor), then:

```cpp
        if (entry.scratchpad != name
            || entry.view == nullptr
            || isCarried(entry.view)
            || (cursor != nullptr && cursor->isResizingView(entry.view))) {
```

- `syncPads`, when a pad definition is removed:

```cpp
      if (Cursor* cursor = m_server->cursor(); cursor != nullptr) {
        const bool removesGrabbedView = std::ranges::any_of(views, [&](const View* view) {
          return isCarried(view) || cursor->isResizingView(view);
        });
        if (removesGrabbedView) {
          cursor->resetMode();
        }
      }
```

Do **not** widen `isCarried()` to cover resizing: it is also the admission and restore guard, where a resize grab is cancelled rather than the operation refused.

Falsification, honestly reported: the drag half is pinned by `scratchpad/drag_pad_actions`; **both resize halves are still unobserved**. Dropping both clauses leaves all 29 of `scratchpad/` and `drag/resize_physics` green, and only `-Werror` notices the orphaned `cursor` local. A usable-area change or a pad-definition reload during a resize grab is not covered anywhere. The follow-up belongs on `feat/resize-physics`.

### C12 — 17/18/19 × `docs/user/scratchpad.md` (historical recipe, close-animation now upstream)

All three rewrite the same sentence in `## Visibility and focus`. One sentence must carry the preview-card fade, the backdrop, and the no-gesture case:

> Opening the workspace overview fades every visible scratchpad and its backdrop out inside the workspace preview it covered, over the opening animation, then hides it without removing its stored windows. A gesture that never opens the overview leaves the pad as it was.

### C13 — 2 × 18, `src/workspace/scratchpad.h` (historical recipe, close-animation now upstream)

Add/add in the same public and private blocks. Keep row 2's close-snapshot API (`createCloseSnapshotLayer`, `trackCloseSnapshot`, `forgetCloseSnapshot`, `TrackedCloseSnapshot`, `m_trackedCloseSnapshots`) and row 18's overview API (`beginOverviewDismissal`, `commitOverviewDismissal`, `restoreOverviewDismissal`, `hasVisiblePad`, `backdropFadeOn`, `visibleMembersOn`, `OverviewHidden`, `m_overviewHidden`). Both inherit upstream's single `visibleOn(Output*)`, so there is no duplicate accessor this round.

### C14 — resize release and scratchpad adoption

Keep the current resize-lag frame coalescing and the scratchpad stack’s modal drop and carried-window guards. Flush resize targets before releasing resize physics. Clear a resize grab when the view can no longer participate, and preserve the scratchpad layout entry during a cross-workspace drag.

### C15 — refreshed per-pad backdrop state

Keep upstream #742's `backdropOwner`, `backdropFade` and `retargetFade` APIs. In `updateDimAndBlur`, use that backdrop’s alpha for the fade and apply the configured blur strength separately. Preserve the restore transition parameters and drop-adopt's carried-window flags on `restoreView`. The overview reads the shared `backdropFade` accessor. Preserve `visibleModalNameOn` and `isCarried` beside the per-pad fade helpers. Upstream #742 now resolves the snapshot fade inside `Workspace::syncCloseSnapshots()`.

### C16 — drag-animation harness fixtures

The tiled detach check uses `underfull_strip = "start"`, the current spelling from `upstream-rejected`. The older title-bar drop-zone check asserts the snapped restore box before the client commits, so its fixture disables `windows_resize`. The floating drag restore check exercises intermediate frames with resize animation enabled. The tiled-detach check resumes the clock while release settles before freezing it for the next measurement. The overview scratchpad-layout fixture uses clients that follow compositor resize requests, so its pixel checks measure tiled windows.

### C17 — render-scale guidance and box filtering

In the split guide, keep the direct-scanout link pointed at `display-features.md`. Retain the render-scale branch's expanded fullscreen and Xwayland guidance in `docs/user/outputs.md`, together with the downsample-box branch's filtering description and layer-rule guidance.

The resize-lag member's `docs/design/resize-lag.md` still mentioned the removed `wait_for_redraw` setting and helper. Remove those obsolete references in nightly until the member absorbs the correction.

### C18 — window-rule color and appearance overrides with adaptive title bars

Keep the resolved per-window palette alongside the adaptive bar color source and contrast sampling; use the palette in all adaptive color decisions and copy it into overview previews. Apply the resolved per-window style to layout, text and sample spans, and copy it into previews. Preserve both sets of rule fields and tests, retain scratchpad card fading, and use per-window drag opacity for dragged overview cards. The title-bar color manager pointer and rule palette use distinct members. Keep the distinct color and style override rows in the split appearance-rule guide alongside adaptive title-bar color-source guidance. The current rule branches cover title-bar colors and style plus drag opacity. Their unit cases use those fields.

### C19 — overview card caching with scratchpad dismissal

Keep the cache for ordinary cards, including per-window drag opacity. Refresh mirrored effects on ticks while a view animates and once more after it settles to clear finished slots. Transient scratchpad cards refresh their preview clip, opacity, shadow and hit bounds on every layout. Commit scratchpad dismissal when opening settles.

### C20 — blur, title-bar and drag-release fixtures

Keep the upstream default `blur_ignore_alpha = 0.5`. The #715 protocol checks use transparent fixtures and set `blur_ignore_alpha = 0.0` explicitly to exercise blur regions and popup teardown. In `layout/stacking_opening_size`, sample the visible title-bar fill between its text and buttons so adaptive title text cannot contaminate the color probe. In `drag/physics_release_settle`, freeze the clock before each drag so host scheduling delays cannot invoke the solver’s stall guard before the release samples.

### C21 — overlay chrome, rule style, and preview layout

Use the resolved per-window palette and style for overlay buttons and the drag pill. Overlay title bars sample window content for contrast and reserve no height. Their visual height and overlay flag travel into overview previews. Use rule height for the reserved inset on conventional title bars, including when calculating a floating window’s opening geometry. Keep the overlay, palette, and style rows in the appearance-rule guide.

C19 retains the scratchpad preview’s shared clip tree and per-card transient state while ordinary cards use the cache. Refresh transient card opacity, shadow, and hit bounds on every layout.

### C22 — alpha spring tails with minimize, deferred re-home, and resize physics

Finish the minimize timeline before evaluating the quantized focus, rule-opacity and modal-shade spring tails. Preserve the progress flags on these animation updates. Capture `wasAnimating` before abandoning minimize. Run deferred drag re-home before the gated effect sync, marking progress when the tree is re-homed. Keep the bounded deformation shader and advance the effect binding on the first drag or resize physics step.

Keep target-cell rounding for alpha springs, skip early termination when a layer or focus-dim effect preset is bound, and retain focus-dim seeding from the latest output vblank.

The scratch framebuffer pool replaces the retired branches’ offscreen buffer sets. Preserve the bounded effect culling and scanout contract in the design guide and document the shared pool’s allocation and eviction behavior.

### C23 — CLI completion and upstream workspace arrange

Upstream adds the single-argument `workspace-arrange` action while row 1 supplies exhaustive argument handling for shell completions. Offer the layout templates from the registry, excluding stacking as the parser does. The completion unit covers accepted templates and the single argument limit.

## Gate

The gate is local, and it is the only gate: `just build debug`, the unit binaries, the harness over every area a row touches, `just format-docs-check`, and `clang-tidy` with the lint recipe's own flags. Record the command and its output in the round's log, and report the reds that reproduce on `upstream/main` separately from the ones the round introduced.

**This fork runs no CI, by decision.** GitHub Actions is disabled on `ZhangDM-520/umbriel-nightly` — `gh workflow run` and the raw dispatch endpoint both answer HTTP 422 "Actions has been disabled for this repository", the workflows still report `active`, and `allowed_actions` is `local_only`. The owner's ruling on 2026-11-21: the fork's CI is not worth repairing, because this branch is never proposed from the fork — it exists to be rebuilt locally, and the work reaches CI through each member's own pull request upstream. So a claim about this branch is a claim about a local run, and nothing here is CI-vouched. Do not report a check as pending, and do not treat a missing run as a failure.

Two host traps make the local gate narrower than its recipe: `tests/eis-socket-test` and `tests/global-shortcuts-store-test` fail to link under the GCC 17 snapshot (`std::__shared_ptr<...::_Dir>` undefined), and `just lint` builds those first. Use `meson test --no-rebuild --exclude 'umbriel:eis-socket' --exclude 'umbriel:global-shortcuts-store'` and run `clang-tidy -p build-debug` directly. Build the test binaries with `ninja -k 0` so the two link failures do not hide the rest; a stale test binary reports a phantom doc-sync failure.

## Rules

- Fork-only. Never pushed upstream, never proposed.
- Member branches are the source of truth. A fix goes on the member branch; this branch carries merges and, only by recorded fallback, `resolve:` commits.
- A conflict pauses the rebuild. Write the report, leave the branch at the last clean merge, push nothing.
- Never `git add -A`. Never rewrite a member branch from here. One writer per checkout: `nightly` lives in its own worktree.
- Rebuild on `upstream/main`, never rebase onto `upstream-rejected`.
- A force-pushed member costs nothing: that is what the rebuild lifecycle is for.
- `Owner` names the thread that maintains the branch, not a person. The standing ownership contract — surface, gate, conflict shape, decision log — is `docs/branch-ownership.md`, committed beside this file by the same bookkeeping commit, because a rebuild starts from `upstream/main` and neither file exists there.
- A member that lands upstream is deleted from this table outright; do not keep its row as history. #745 and #820 went that way.
- A row stacked on another must follow it: row 19 is cut on row 17, so merging it after row 17 keeps its merge base inside this branch and the scratchpad and resize guards retain their documented unions.
- A collision is judged against `upstream/main`, not against this branch. Merge the member into `upstream/main` with `git merge-tree --write-tree`; a clean result makes the branch fresh and the collision here ours to union, and a colliding result makes it stale and sends the fix to its owner. A branch based on an older commit is still fresh if that merge is clean.
