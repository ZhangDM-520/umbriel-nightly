# Branch ownership — the maintained branch contracts

Standing contract for the pull requests this fork carries. The machine-readable copy of these rows and each branch's gate lives in the maintainer's warehouse, together with `branch-status.sh`, the probe that reads it; this file is the reviewable copy that travels with the integration branch. Update both in the same round.

Upstream squashes every pull request (`d3c85928 … (#585)`), so a branch here is a queue of commits, not a history: rebasing is lossless and a force-push costs nothing that upstream keeps.

## The set

Nineteen members, on `upstream/main` at `ae24886b`. Fork-only threads carry the `rejected/` prefix; `fix/drag-deform-settle-crop` (#570) merged as `a69b8024` and `upstream-rejected` is dissolved.

| Branch                                | PR          | Kind    | Surface it owns                                                                      | Gate                                                                                                                               |
| ------------------------------------- | ----------- | ------- | ------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------- |
| `render-scale`                        | #573        | feature | per-output `render_scale`, client scale hints, the scene provider seam               | units `config-load` `config-schema` `config-resolve` `docs-actions`; checks `protocol/render_scale*` `render/`                     |
| `downsample-box`                      | #575        | feature | area filtering for minified scene buffers                                            | units as `render-scale`; checks `render/downsample_box` `protocol/render_scale*` `render/`                                         |
| `title-bar-overlay`                   | —           | feature | overlay title-bar placement and deferred gestures                                    | units `ssd-frame-geometry` `config-load` `ipc-commands`; checks `render/title_bar*` `input/title_bar_buttons`                      |
| `title-bar-overlay-drag-pill`         | —           | feature | the centre-top drag pill for an overlay bar                                          | checks `drag/` `input/title_bar*` `render/title_bar*`                                                                              |
| `rejected/titlebar-adaptive-color`    | closed #735 | feature | the bar judged against the content it covers                                         | checks `render/title_bar*` incl. adaptive and contrast                                                                             |
| `feat/resize-physics`                 | —           | feature | floating resize deformation, its config block, the drag sheet                        | units `drag-physics` `config-load` `docs-actions`; checks `drag/` `animation/`                                                     |
| `fix/resize-lag`                      | —           | fix     | pointer-resize presentation: the target box, traces, resize harness                  | units `floating` `presented-crop`; checks `animation/resize_lag` `animation/floating_resize` `input/client_resize_grab`            |
| `feat/scratchpad-restore-fade`        | —           | fix     | the restore fade for a window leaving a pad, on the modal pad                        | checks `animation/scratchpad_hide_fade`; `animation/` `scratchpad/`                                                                |
| `fix/overview-scratchpad-fade`        | #898        | fix     | a visible pad leaving as a card clipped to its preview, with input and cancel        | checks `overview/scratchpad_transition` `overview/scratchpad_blur` `overview/scratchpad_cancel` `overview/scratchpad_open_input`   |
| `feat/scratchpad-drop-adopt`          | —           | feature | adopting a dropped window, and keeping a carried one out of pad state                | checks `scratchpad/drag_into_pad` `scratchpad/drag_pad_actions`; `scratchpad/` `drag/` `transient/`                                |
| `rejected/scrolling-underfull-align`  | #713        | feature | the end-aligned underfull strip and its `underfull_strip` key                        | units `scrolling-layout` `config-load` `docs-actions` `config-schema`; checks `layout/`; stress `layout/scrolling_underfull_align` |
| `fix/tiled-drag-detach-animation`     | —           | fix     | animation of remaining tiles on drag detach                                          | check and stress `animation/tiled_drag_detach`                                                                                     |
| `fix/floating-drag-restore-animation` | —           | fix     | animated floating maximize and region restore, including scratchpad grab positioning | check and stress `animation/floating_drag_restore`                                                                                 |
| `feat/scratchpad-blur-strength`       | —           | feature | per-pad backdrop blur strength                                                       | checks `scratchpad/` `overview/`                                                                                                   |
| `perf/overview-local`                 | —           | perf    | cached overview row mirrors, card layout, and redundant-sync guards                  | checks `overview/`                                                                                                                 |
| `xwayland-gtk-frame-extents`          | —           | fix     | honour GTK client-side frame extents on Xwayland                                     | unit `xwayland-extents`; checks `xwayland/`                                                                                        |
| `feat/g2-squircle-corners`            | —           | feature | G2 L4 corner coverage and border overlap                                             | renderer effects unit and render corner checks                                                                                     |
| `fix/floating-minimize-stacking`      | —           | fix     | floating minimize fade during focus handoff                                          | `animation/floating_minimize`                                                                                                      |
| `fix/scratchpad-launcher-token`       | —           | fix     | first-map placement from layer-shell XDG activation tokens                           | `scratchpad/launcher_environment`                                                                                                  |

Every branch also runs `just format-docs-check` when it touches markdown and `clang-format --dry-run -Werror` over its changed sources. `just lint` needs the build directory the branch was configured in; a lint claim means `clang-tidy -p build-debug` ran on the changed files.

## Where each one is checked out

One writer per checkout; never reconcile in the main checkout.

| Branch                               | Checkout                         |
| ------------------------------------ | -------------------------------- |
| `render-scale`                       | `umbriel-pr573`                  |
| `downsample-box`                     | `umbriel-pr575`                  |
| `fix/overview-scratchpad-fade`       | `umbriel-pr898`                  |
| `feat/resize-physics`                | `umbriel-fix-resize-physics`     |
| `fix/resize-lag`                     | `umbriel-resize-lag`             |
| `perf/overview-local`                | `umbriel-overview-local`         |
| `title-bar-overlay` / `-drag-pill`   | `umbriel-title-bar-overlay-docs` |
| `rejected/titlebar-adaptive-color`   | `umbriel-pr735`                  |
| `feat/scratchpad-blur-strength`      | `umbriel-fix-blur-strength`      |
| `feat/scratchpad-drop-adopt`         | `umbriel-fix-scratchpad`         |
| `rejected/scrolling-underfull-align` | `umbriel-underfull`              |
| `xwayland-gtk-frame-extents`         | `umbriel-fix-xwayland`           |
| `nightly` (integration)              | `umbriel-nightly`                |

## Conflict surface

A clean pair today says nothing about a pair introduced tomorrow; re-run `git merge-tree --write-tree` over every pair before repeating a count claim. A conflict is always one of three shapes:

1. **Upstream drift in a shared header.** A rebase removes it.
2. **Upstream moved or redesigned the code the branch edits.** #570 hit the redesign form: upstream replaced `raiseTransientTree()` with `raiseInOrder()` + `collectTransientTree()`. `feat/resize-physics` hit it too and was rebased. No textual union compiles; a rebase is the only fix.
3. **A sibling fork branch, never upstream.** Those belong to the `nightly` replay, where both sides exist, not to the PR branch.

The 2026-12-12 round measured all 19 members against the pinned upstream. The integration recipes live in the nightly manifest.
