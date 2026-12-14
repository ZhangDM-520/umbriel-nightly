#pragma once

#include <cstdint>
#include <optional>
#include <span>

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
    DragPillEdge edge = DragPillEdge::Top;
    wlr_box visual{};
    wlr_box hit{};
  };

  struct DragPillDelta {
    double dx = 0.0;
    double dy = 0.0;
  };

  constexpr int kDragPillHitPadMain = 12;
  constexpr int kDragPillHitPadCross = 8;
  constexpr int kDragPillMinClearance = 48;
  constexpr int kDragPillMaxStretch = 20;

  // Choose an edge (Top -> Bottom -> Right -> Left) with sufficient clearance to the output boundary.
  // When `requireClear` is false, falls back to the edge with the most clearance.
  // When `requireClear` is true, requires both sufficient screen-edge clearance and no overlap with `occluders`
  // along the pill's reach corridor from the window edge, returning std::nullopt if no edge qualifies.
  std::optional<DragPillLayout> computeDragPillLayout(
      const wlr_box& windowBox,
      const wlr_box& outputBox,
      DragPillMetrics metrics = {},
      std::span<const wlr_box> occluders = {},
      bool requireClear = false
  );

  // Gentler radial joystick transfer curve scaled by `sensitivity` (default 1.0):
  // ~14.5 px at 10 px, ~122 px at 50 px, ~370 px at 100 px.
  DragPillDelta dragPillJoystickDelta(double dx, double dy, double sensitivity = 1.0);

  // Elastic stretch of the pill visual box toward the cursor offset from the drag anchor.
  wlr_box computeStretchedDragPill(const DragPillLayout& rest, double dx, double dy);

} // namespace umbriel
