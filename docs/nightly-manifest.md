# nightly integration manifest

`nightly` is rebuilt, not appended to. Reset to `upstream/main`, merge the members below in this order with `--no-ff`, then commit this file last. This file exists only on `nightly`; drop it before any upstream-facing use.

The 2026-12-26 replay tracks 25 fork members and one upstream PR. The retired screenshot touchpad gesture, spread cancel focus, and resize lag branches are excluded.

This replay starts from `upstream/main` at `e7d7b6b0c2e0dd0f61c88a542850234d0198743e`.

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
| 51 | `fix/unmap-shadow-linger`             | —           | `render`     | clean; added 2026-12-22                             |
| 52 | `fix/unified-fractional-presentation` | —           | `render`     | union with `downsample-box`; updated 2026-12-26     |
| 53 | `feat/content-opacity`                | —           | `render`     | `config_load.cpp` test union; added 2026-12-22      |
| 54 | `feat/window-opacity-actions`         | —           | `render`     | union with `feat/content-opacity`; added 2026-12-23 |

## Upstream-PR

| PR    | Ref                | Note    |
| ----- | ------------------ | ------- |
| #1120 | `upstream/pr/1120` | **C25** |

## Pinned inputs

- `title-bar-overlay` at `db62ada17fa1aa44a940445633c00ae9b5b9e5e1`
- `rejected/titlebar-adaptive-color` at `be49ab13af14559420ed480aa610584346cfba09`
- `render-scale` at `f401344f9a2354a8cc3075dca46ce14eaa18614d`
- `downsample-box` at `f6bac506b6ab022e1cc11fc83878318732965e0a`
- `feat/resize-physics` at `714e0bf02d8b7d0d889a211ebaad3fda43883dd3`
- `feat/scratchpad-restore-fade` at `0843f501f7b97e45a4447b110d625d1f62f70e39`
- `feat/scratchpad-drop-adopt` at `53e03049f9264d13b66658c32b52e0bc1deabddb`
- `rejected/scrolling-underfull-align` at `b80b2279ade54ef717324e0230d1ed509582f46b`
- `fix/floating-drag-restore-animation` at `bc684b734e8a4f0c6f6d60cd3c0da40a5f31956c`
- `xwayland-gtk-frame-extents` at `c677e2c3effd4c99c24f2898c2d19b167673b248`
- `fix/scratchpad-launcher-token` at `b678b587cc1e38f0c8e7860ac37cd3d709d7cb61`
- `feat/floating-drag-pill-inside` at `e9deebf054895e8ffffae531fc44e76bf6bd6be3`
- `feat/floating-window-placement` at `0d46555c532eac057075621d4ea893a3e10753dc`
- `feat/launcher-process-handoff` at `2341a4dd89b270a859fdaf59563bf73b156038ef`
- `fix/mixed-directional-focus` at `ca74e4bc4a8f38698e621fed7afffc910cd8411c`
- `fix/overview-card-drag-navigation` at `2fa0fcecd4b6684a22f164d9e7f7f0dcffc17639`
- `feat/tiled-corner-mask` at `420e868ad3db923efb69c936d3b410c4ab0d68cf`
- `feat/titlebar-action-gestures` at `a69974ab9702a1692c63c89b2d0adc20611a619e`
- `fix/overview-floating-overhang-fade` at `98c45c466c08f9fbd473bca327cf1dd17e0b4173`
- `fix/mod-hover-resize-zone` at `fc36f5daced147d58eba0213c6ea223269916068`
- `feat/overview-shadow-color` at `87b9cda4d0092bb0c27070992dc41ce4f0b652f0`
- `fix/unmap-shadow-linger` at `593613737e288bef9733e5549bd5a1e3d2f1d653`
- `fix/unified-fractional-presentation` at `88d2db28637a0355e82ea5b3fb0e3de4f4ea1d01`
- `feat/content-opacity` at `147f3e6c4f96df8e4337667da61c33387601a345`
- `feat/window-opacity-actions` at `33a8410db78ad700488794329c2bee9ca9848e35`
- \#1120 at `f17e3ea3827130b8e07ca74c73e8a123814455a7`

## Conflicts

The fork branches were checked individually against the pinned upstream base. Upstream PR #1120 conflicted in `src/server/activation.cpp`; resolve it in the nightly merge commit. The resolutions below document unions preserved by the integration.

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

### PR #1120 preflight exception

Resolve the upstream activation conflict in the nightly merge. Keep the upstream process header for the private launch-token environment and the cursor header for launch feedback. Preserve both feedback clearing and pidfd closure when a launch is claimed.

### Overview card drag × fractional strip presentation

Keep the renderer's stable anchor and report IPC window positions using the live scroll offset. The layout slot coordinates continue to follow vertical and horizontal strip gestures while a card is held.

## Publication

The fork lease for this replay is `9bf861118bcd1b200be9c4ee9903a4f2e2ccc002`.
