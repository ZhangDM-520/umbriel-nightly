# nightly integration manifest

`nightly` is rebuilt, not appended to. Reset to `upstream/main`, merge the members below in this order with `--no-ff`, then commit this file last. This file exists only on `nightly`; drop it before any upstream-facing use.

The 2026-12-19 manifest tracks 20 fork members and one upstream PR. `feat/scratchpad-blur-strength` (`3ed55a247`, #1142) and `#1172` (`fb7964da8`) are retired after landing upstream; `fix/declarative-cursor-resolution` was removed from `origin`; `fix/resize-lag` is explicitly excluded.

This replay starts from `upstream/main` at `34c6ef0820ada24ad8127f545ea5168ee01b6edc`.

| #  | Branch                                | PR          | Owner        | Note                                                                             |
| -- | ------------------------------------- | ----------- | ------------ | -------------------------------------------------------------------------------- |
| 27 | `title-bar-overlay`                   | —           | `titlebar`   | clean; base of the overlay stack                                                 |
| 5  | `rejected/titlebar-adaptive-color`    | closed #735 | `titlebar`   | stacked on 27                                                                    |
| 6  | `render-scale`                        | #573        | `render`     | clean                                                                            |
| 7  | `downsample-box`                      | #575        | `render`     | clean; stacked on 6                                                              |
| 14 | `feat/resize-physics`                 | —           | `drag`       | clean; ships `drag/resize_physics`                                               |
| 17 | `feat/scratchpad-restore-fade`        | —           | `scratchpad` | **C9**                                                                           |
| 19 | `feat/scratchpad-drop-adopt`          | —           | `scratchpad` | **C11**                                                                          |
| 31 | `rejected/scrolling-underfull-align`  | closed #713 | `layout`     | ships `underfull_strip = "start"` to the sibling fixtures                        |
| 21 | `fix/floating-drag-restore-animation` | —           | `drag`       | clean                                                                            |
| 30 | `xwayland-gtk-frame-extents`          | —           | —            | clean                                                                            |
| 34 | `fix/scratchpad-launcher-token`       | —           | `scratchpad` | **C20**                                                                          |
| 35 | `feat/floating-drag-pill-inside`      | —           | `drag`       | **C26**                                                                          |
| 36 | `feat/floating-window-placement`      | —           | `layout`     | clean                                                                            |
| 37 | `feat/launcher-process-handoff`       | —           | —            | comment union in `activation.cpp`                                                |
| 39 | `fix/mixed-directional-focus`         | —           | `focus`      | clean                                                                            |
| 40 | `fix/overview-card-drag-navigation`   | —           | `overview`   | clean                                                                            |
| 42 | `feat/tiled-corner-mask`              | —           | `render`     | clean                                                                            |
| 43 | `feat/titlebar-action-gestures`       | —           | `titlebar`   | **C27**                                                                          |
| 45 | `fix/overview-floating-overhang-fade` | —           | `overview`   | clean                                                                            |
| 46 | `fix/mod-hover-resize-zone`           | —           | `input`      | clean                                                                            |

## Upstream-PR

| PR    | Ref                | Note |
| ----- | ------------------ | ---- |
| #1120 | `upstream/pr/1120` | **C25** |

## Pinned inputs

- `title-bar-overlay` at `68d64ee6f`
- `rejected/titlebar-adaptive-color` at `ae220ec70`
- `render-scale` at `43372f7e1`
- `downsample-box` at `04d5bba5c`
- `feat/resize-physics` at `714e0bf02`
- `feat/scratchpad-restore-fade` at `0843f501f`
- `feat/scratchpad-drop-adopt` at `a0ff0d288`
- `rejected/scrolling-underfull-align` at `b80b2279a`
- `fix/floating-drag-restore-animation` at `bc684b734`
- `xwayland-gtk-frame-extents` at `c677e2c3e`
- `fix/scratchpad-launcher-token` at `dbc140f09`
- `feat/floating-drag-pill-inside` at `933202ad6`
- `feat/floating-window-placement` at `a7f837c66`
- `feat/launcher-process-handoff` at `65a85e487`
- `fix/mixed-directional-focus` at `ca74e4bc4`
- `fix/overview-card-drag-navigation` at `c87c22090`
- `feat/tiled-corner-mask` at `f069fbd2f`
- `feat/titlebar-action-gestures` at `a4e020ecc`
- `fix/overview-floating-overhang-fade` at `82c30c3a9`
- `fix/mod-hover-resize-zone` at `fc36f5dac`
- \#1120 at `f17e3ea3827130b8e07ca74c73e8a123814455a7`

## Conflicts

Ownership is decided against `upstream/main`, not against this branch. Every collision recorded here is between two accepted changes and belongs to this branch, because the members were rebased until each one merged into the pin cleanly. Stage explicit paths and leave member branches untouched.

This replay required unions at `#5` (`ssd_frame.cpp` line-wrap), **C9** (`docs/user/animation.md`), **C11** (`src/workspace/scratchpad.{h,cpp}` + `docs/user/animation.md`), **C20** (`tests/harness/clients/layer_client.cpp`), **C26** (`tests/meson.build`), `#37` (`src/server/activation.cpp` comment), **C27** (9 files across config/cursor/docs), and **C25** (`src/server/activation.{h,cpp}`).

### C9 — 17 × 14, `docs/user/animation.md`

Keep `[animation.windows_resize]` with `physics`, and no `effect` alongside `[animation.scratchpad]` with `Scratchpad show and hide, a window leaving for its workspace, and its backdrop` (`blur_strength` is now upstream).

### C11 — 19 × 14/17, `src/workspace/scratchpad.{h,cpp}`

`isCarried()` stays drag-only; usable-area remap and pad removal keep `isResizingView` alongside `isCarried`.

### C20 — launcher activation and fractional-scale harness support

`tests/harness/clients/layer_client.cpp` includes and binds both `wp_fractional_scale_manager_v1` and `xdg_activation_v1`.

### C25 — launcher process handoff and launch feedback

`Activation::TokenWatch` carries both pidfd-based process-liveness state and cursor-feedback scheduling. Claiming a launch closes the pidfd and clears pending feedback before assigning the origin. `src/server/activation.h` retains both `unordered_map` startup tracking and `vector` feedback tracking.

### C26 & C27 — drag pill, title-bar gestures, and adaptive colour

Keep adaptive title-bar fields, drag-pill actions, and title-bar actions together across `docs/user/title-bars.md`, `examples/config.toml`, `src/config/fields_general.cpp`, `src/config/change.cpp`, `src/input/cursor*`, and `tests/unit/config_change.cpp`. `optionalActionField()` derives a default from the concrete member when no explicit schema default is supplied; drag-pill `double_click` supplies its explicit default string. Blocked title bars do not execute middle/right click or double-click actions; left press still starts deferred-threshold move when no action fires.

## Publication

The fork lease for this replay is `fe7ee7245ae7fde4976855e6aca2bd75e6e04d5f`.
