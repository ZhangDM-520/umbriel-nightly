#pragma once

#include <cstdint>
#include <optional>

extern "C" {
#include <wlr/util/box.h>
}

namespace umbriel {

  enum class DragPillEdge : std::uint8_t {
    Top,
    Bottom,
    Right,
    Left,
  };

  struct DragPillMetrics {
    int length = 52;
    int thickness = 6;
    int gap = 12;
  };

  struct DragPillLayout {
    wlr_box visual{};
    wlr_box hit{};
  };

  struct DragPillDelta {
    double dx = 0.0;
    double dy = 0.0;
  };

  constexpr int kDragPillHitPadMain = 12;
  constexpr int kDragPillHitPadCross = 8;
  constexpr int kDragPillMaxStretch = 20;

  // Compute the pill layout inset inside `contentBox` along `edge`.
  // Top/Bottom orient horizontally; Left/Right orient vertically.
  // Returns std::nullopt if `contentBox` is too small to contain the pill.
  // Keeping pills inside the content box is an invariant (pinned by `drag-pill-geometry`):
  // the pointer never leaves the focused window to reach its pill, so `follows_mouse`
  // cannot shift focus and placement needs no screen-edge or neighbor-overlap probing.
  std::optional<DragPillLayout>
  computeDragPillForEdge(const wlr_box& contentBox, DragPillEdge edge, DragPillMetrics metrics = {});

  // Soft-capped radial joystick transfer curve scaled by `sensitivity` (default 1.0):
  // starts at 1.0x near the anchor and asymptotically caps at 3.5x
  // (~12 px at 10 px, ~87 px at 50 px, ~214 px at 100 px).
  DragPillDelta dragPillJoystickDelta(double dx, double dy, double sensitivity = 1.0);

  // Elastic stretch of the pill visual box toward the cursor offset from the drag anchor.
  wlr_box computeStretchedDragPill(const DragPillLayout& rest, double dx, double dy);

} // namespace umbriel
