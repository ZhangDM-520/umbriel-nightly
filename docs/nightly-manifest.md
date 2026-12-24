# nightly integration manifest

`nightly` is rebuilt, not appended to. Reset to `upstream/main`, merge the members below in this order with `--no-ff`, then commit this file last. This file exists only on `nightly`; drop it before any upstream-facing use.

The 2026-12-24 manifest tracks 26 fork members and one upstream PR. `feat/scratchpad-drop-adopt` (`#19`) was updated to `53e03049f`, and `fix/spread-cancel-focus` (`#55`) was removed; `fix/resize-lag` remains explicitly excluded.

This replay starts from `upstream/main` at `e78179c96b0b0568d473abc6535d860fd915c090`.

| #  | Branch                                | PR          | Owner        | Note                                                |
| -- | ------------------------------------- | ----------- | ------------ | --------------------------------------------------- |
| 27 | `title-bar-overlay`                   | —           | `titlebar`   | clean; base of the overlay stack                    |
| 5  | `rejected/titlebar-adaptive-color`    | closed #735 | `titlebar`   | stacked on 27 (`ssd_frame.cpp` wrap)                |
| 6  | `render-scale`                        | #573        | `render`     | clean                                               |
| 7  | `downsample-box`                      | #575        | `render`     | clean; stacked on 6                                 |
| 14 | `feat/resize-physics`                 | —           | `drag`       | clean; ships `drag/resize_physics`                  |
| 17 | `feat/scratchpad-restore-fade`        | —           | `scratchpad` | **C9**                                              |
| 19 | `feat/scratchpad-drop-adopt`          | —           | `scratchpad` | **C11**; updated 2026-12-24                         |
| 31 | `rejected/scrolling-underfull-align`  | #713        | `layout`     | clean                                               |
| 21 | `fix/floating-drag-restore-animation` | —           | `drag`       | clean                                               |
| 30 | `xwayland-gtk-frame-extents`          | —           | —            | clean                                               |
| 34 | `fix/scratchpad-launcher-token`       | —           | `scratchpad` | **C20**                                             |
| 35 | `feat/floating-drag-pill-inside`      | —           | `drag`       | **C26**                                             |
| 36 | `feat/floating-window-placement`      | —           | `layout`     | clean                                               |
| 37 | `feat/launcher-process-handoff`       | —           | —            | comment union in `activation.cpp`                   |
| 39 | `fix/mixed-directional-focus`         | —           | `focus`      | clean                                               |
| 40 | `fix/overview-card-drag-navigation`   | —           | `overview`   | clean                                               |
| 42 | `feat/tiled-corner-mask`              | —           | `render`     | clean                                               |
| 43 | `feat/titlebar-action-gestures`       | —           | `titlebar`   | **C27**                                             |
| 45 | `fix/overview-floating-overhang-fade` | —           | `overview`   | clean                                               |
| 46 | `fix/mod-hover-resize-zone`           | —           | `input`      | clean                                               |
| 48 | `feat/overview-shadow-color`          | —           | `overview`   | clean; added 2026-12-21                             |
| 49 | `fix/screenshot-touchpad-gesture`     | —           | `input`      | clean; updated 2026-12-23                           |
| 51 | `fix/unmap-shadow-linger`             | —           | `render`     | clean; added 2026-12-22                             |
| 52 | `fix/unified-fractional-presentation` | —           | `render`     | union with `downsample-box`; added 2026-12-22       |
| 53 | `feat/content-opacity`                | —           | `render`     | `config_load.cpp` test union; added 2026-12-22      |
| 54 | `feat/window-opacity-actions`         | —           | `render`     | union with `feat/content-opacity`; added 2026-12-23 |

## Upstream-PR

| PR    | Ref                | Note    |
| ----- | ------------------ | ------- |
| #1120 | `upstream/pr/1120` | **C25** |

## Pinned inputs

- `title-bar-overlay` at `68d64ee6fdad4fa5b7701d376cad82c643f34d00`
- `rejected/titlebar-adaptive-color` at `c6b92c24e01990814e646b5994ec6f8bfa211370`
- `render-scale` at `413fb222849258055089a7a0d3025eb70cc5ba4b`
- `downsample-box` at `7ce752f2b12d8218d0105f16c37b75881cc69007`
- `feat/resize-physics` at `714e0bf02d8b7d0d889a211ebaad3fda43883dd3`
- `feat/scratchpad-restore-fade` at `0843f501f7b97e45a4447b110d625d1f62f70e39`
- `feat/scratchpad-drop-adopt` at `53e03049f9264d13b66658c32b52e0bc1deabddb`
- `rejected/scrolling-underfull-align` at `b80b2279ade54ef717324e0230d1ed509582f46b`
- `fix/floating-drag-restore-animation` at `bc684b734e8a4f0c6f6d60cd3c0da40a5f31956c`
- `xwayland-gtk-frame-extents` at `c677e2c3effd4c99c24f2898c2d19b167673b248`
- `fix/scratchpad-launcher-token` at `01014853f88d3609bce9dbe79044bea6e4c251cb`
- `feat/floating-drag-pill-inside` at `e9deebf054895e8ffffae531fc44e76bf6bd6be3`
- `feat/floating-window-placement` at `0d46555c532eac057075621d4ea893a3e10753dc`
- `feat/launcher-process-handoff` at `1e0920831a339787f64fc2b5ca338aa010fe3095`
- `fix/mixed-directional-focus` at `ca74e4bc4a8f38698e621fed7afffc910cd8411c`
- `fix/overview-card-drag-navigation` at `a683098488fa8da850fb2b95052254eac0fbf4c4`
- `feat/tiled-corner-mask` at `420e868ad3db923efb69c936d3b410c4ab0d68cf`
- `feat/titlebar-action-gestures` at `a4e020ecc37fbc5df8eac07a1921f854d28e9471`
- `fix/overview-floating-overhang-fade` at `82c30c3a9b5ebd5eddd84104b6977443ead8623c`
- `fix/mod-hover-resize-zone` at `fc36f5daced147d58eba0213c6ea223269916068`
- `feat/overview-shadow-color` at `87b9cda4d0092bb0c27070992dc41ce4f0b652f0`
- `fix/screenshot-touchpad-gesture` at `3ca8052daec7dffac1e1c9b5eae207928a8d8f6e`
- `fix/unmap-shadow-linger` at `593613737e288bef9733e5549bd5a1e3d2f1d653`
- `fix/unified-fractional-presentation` at `f344e241e254dddbdb5194fa034886914facd276`
- `feat/content-opacity` at `f755b003b153c0637279c5300f89c8659ba1ebcf`
- `feat/window-opacity-actions` at `33a8410db78ad700488794329c2bee9ca9848e35`
- \#1120 at `f17e3ea3827130b8e07ca74c73e8a123814455a7`

## Conflicts

Ownership is decided against `upstream/main`, not against this branch. Every collision recorded here is between two accepted changes and belongs to this branch, because the members were rebased until each one merged into the pin cleanly. Stage explicit paths and leave member branches untouched.

This replay required unions at `#5` (`ssd_frame.cpp` line-wrap), **C9** (`docs/user/animation.md`), **C11** (`src/workspace/scratchpad.{h,cpp}` + `docs/user/animation.md`), **C20** (`tests/harness/clients/layer_client.cpp`), **C26** (`tests/meson.build`), `#37` (`src/server/activation.cpp` comment), **C27** (9 files across config/cursor/docs, plus `examples/config.toml` upstream comment), `#52` (`umbrielfx/render/fx_renderer/fx_pass.c` + `umbrielfx/types/scene/wlr_scene.c` with non-const `struct wlr_scene_buffer*`), `#53` (`tests/unit/config_load.cpp`), `#54` (`src/view/view.h`, `src/view/view_lifecycle.cpp`, `src/view/view_rules.cpp`, `src/view/view_animation.cpp`), and **C25** (`src/server/activation.{h,cpp}`, with `launcherScratchpadToken` as a `static` helper inside `struct Activation::TokenWatch`).

### C9 — 17 × 14, `docs/user/animation.md`

Keep `[animation.windows_resize]` with `physics`, and no `effect` alongside `[animation.scratchpad]` with `Scratchpad show and hide, a window leaving for its workspace, and its backdrop`.

### C11 — 19 × 14/17, `src/workspace/scratchpad.{h,cpp}`

`isCarried()` stays drag-only; usable-area remap and pad removal keep `isResizingView` alongside `isCarried`, and pad removal also checks `isResizingWorkspace`.

### C20 — launcher activation and fractional-scale harness support

`tests/harness/clients/layer_client.cpp` includes and binds both `wp_fractional_scale_manager_v1` and `xdg_activation_v1`.

### C25 — launcher process handoff and launch feedback

`Activation::TokenWatch` carries both pidfd-based process-liveness state and cursor-feedback scheduling. Claiming a launch closes the pidfd and clears pending feedback before assigning the origin. `src/server/activation.h` retains both `unordered_map` startup tracking and `vector` feedback tracking. `launcherScratchpadToken` is a `static` helper inside `struct Activation::TokenWatch`.

### C26 & C27 — drag pill, title-bar gestures, and adaptive colour

Keep adaptive title-bar fields, drag-pill actions, upstream `[appearance.shadow]`, and title-bar actions together across `docs/user/title-bars.md`, `examples/config.toml`, `src/config/fields_general.cpp`, `src/config/change.cpp`, `src/input/cursor*`, and `tests/unit/config_change.cpp`. `optionalActionField()` derives a default from the concrete member when no explicit schema default is supplied; drag-pill `double_click` supplies its explicit default string. Blocked title bars do not execute middle/right click or double-click actions; left press still starts deferred-threshold move when no action fires.

### `#52` × `#7` — `downsample-box` and unified fractional presentation

`umbrielfx/render/fx_renderer/fx_pass.c` keeps `has_sampling_clip` in `use_effects` without redeclaring `shader`. `umbrielfx/types/scene/wlr_scene.c` keeps non-const `struct wlr_scene_buffer* scene_buffer` in `snap_buffer_source_box()` along with both `downsample_box` and `continuous` / `sampling_clip_box`.

### `#54` × `#53` — `feat/window-opacity-actions` and `feat/content-opacity`

`src/view/view.h` keeps both `m_contentRuleOpacity` and `m_opacityOverride`, and `src/view/view_lifecycle.cpp` resets both. `src/view/view_rules.cpp` applies `m_opacityOverride` to both `m_ruleOpacity` and `m_contentRuleOpacity`. `src/view/view_animation.cpp`'s `applyOpacityTarget(target, contentTarget)` updates both animated values so opacity override actions take effect on window content and clearing restores each rule target.

## Publication

The fork lease for this replay is `c1301d486fb29656f5e426051615661431fcec17`.
