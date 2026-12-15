# Accessibility

## Floating drag pill

`DragPill` renders optional floating capsule(s) in `SceneRoot::Overlays` inside the focused window's client content area for joystick-style window movement. It is opt-in (`[appearance.drag_pill].enabled = false`) and applies to both tiled and floating windows.

### Placement contract

Each enabled edge in `[appearance.drag_pill].edges` (`top`, `bottom`, `left`, `right`) is an independent slot inset by `gap` logical pixels from the focused window's client content box (`wlr_scene_node_coords` + `currentSize()`, below any compositor titlebar and inside any border). `Top` and `Bottom` orient horizontally; `Left` and `Right` orient vertically. Each slot's hit box is clamped to the content box, and slots whose length or thickness cannot fit inside the content box are omitted.

Placing pills inside the client content area is a deliberate invariant: the pointer never leaves the focused window to reach its pill, so `input.focus.follows_mouse` cannot shift focus to a neighboring window while approaching a pill, and placement needs no screen-edge clearance or neighbor-overlap probing.

### Subsystem boundary

- **Pure layer (`umbriel_pure`)**: `src/scene/drag_pill_geometry.{h,cpp}` owns edge layout (`computeDragPillForEdge`), the isotropic radial joystick transfer curve (`dragPillJoystickDelta`), and elastic stretch (`computeStretchedDragPill`). It has no compositor state and is unit-tested directly.
- **Core layer (`umbriel_core_dep`)**: `src/scene/drag_pill.{h,cpp}` owns the `Animatable` overlay widget (`AnimationPhase::Overlays`), lazily allocating up to four `Slot` subtrees (shadow + 1 px dark outline + inner capsule) in `SceneRoot::Overlays`. `DragPill` does not include `server/server.h`, `overview/`, or `input/`; `Server::syncDragPill()` evaluates compositor-wide suppression and passes only the focused `View*`.

### Reconciliation and lifecycle

`DragPill` is self-reconciling rather than driven by scattered focus/layout/animation push hooks:

- `Output::onFrame()` calls `m_server->syncDragPill()` once per frame after `tickAnimations()`, `refreshReveal()`, and `updateFullscreenStack()`, and *before* `commitRenderedState()`. Reading live `wlr_scene_node_coords()` keeps pills locked to scrolling-strip slides, workspace slides, and snap-back animations.
- `Cursor::pressSsdFrame()` and `Cursor::handleAxis()` call `m_server->syncDragPill()` immediately before `hitTestEdge()` so a click or wheel event between frames cannot hit stale geometry or a destroyed `View*`.
- `Server::reloadConfig()` calls `syncDragPill()` so config toggles and edge changes take effect immediately.
- Suppression hides all slots when `enabled` is false, the focused view is null/unmapped/fullscreen, the session is locked, overview is active, or `Cursor::hasManualDrag()` is true (ordinary `Mod`+drag, titlebar drag, or resize). Maximized windows keep their pills visible so click/wheel gestures remain usable, while left-click joystick movement is blocked.

Opacity fades reuse `animation.border` duration and curve. Resting slots use `colors.border.unfocused` at `[appearance.drag_pill].opacity` (default `0.3`, scaling the outline and shadow proportionally), while hovered or actively dragged slots switch to `colors.border.focused` at active opacity. `DragPill` retains `const Output* m_output` across fade-outs so `animatesOn(output)` wakes only that output and `Server::syncDragPill()` schedules a frame even when `focused` becomes null. `Server::syncDragPill()` validates `pill.output()` against `m_outputs` before calling `scheduleFullFrame()`, `Server::removeOutput()` calls `m_dragPill->onOutputRemoved(output)` to snap and disable fading slots on hot-unplug, and `Server::~Server()` unregisters and resets `m_dragPill` before destroying `m_scene`.

### Input and joystick grab

Left-clicking an active pill without the compositor modifier checks `double_click` (default `window-toggle-maximize`, reusing `kDoubleClickMsec`/`kDoubleClickSlop` via `m_lastPillClick`), and otherwise—unless the window is maximized—starts `Cursor::beginMove()` with `MoveOptions{.deferUntilThreshold = true, .joystick = true, .carryTabGroup = true}`, then calls `pill->beginDrag(edge)` and `m_server->syncDragPill()`. `middle_click`, `right_click`, `scroll_up`, and `scroll_down` reuse `parseActionKey()` and `Server::executeAction()` (wheel events accumulate notches in `m_wheelAccum[0]` and consume the event when bound). `beginDrag()` fades out all other enabled slots while the grabbed slot stretches elastically toward the pointer. While `MoveGrab` is active, `Cursor::processMotion()` routes motion through the grab and bypasses `follows_mouse`. `Cursor::effectiveDragPointer()` feeds the joystick-scaled pointer position—clamped via `View::grabbableOrigin()` against the `usableAreaAt()` of the output closest to the scaled pointer (`wlr_output_layout_closest_point`)—into move, drop-target, drop-zone, and finish paths so tossed windows stop at the screen boundary while tiled drops and cross-output moves match the visual window position. `Cursor::resetMode()` calls `pill->clearDrag()` followed by `m_server->syncDragPill()` so non-dragged slots fade back in even after a sub-threshold click-release.

### Verification

`tests/unit/drag_pill_geometry.cpp` (`drag-pill-geometry`) covers inside-content-edge placement, hit-box clamping, tiny-window omission, custom metrics, the radial joystick curve, and elastic stretch. `tests/unit/config_load.cpp` (`config-load`) covers `[appearance.drag_pill]` defaults and `edges` parsing.
