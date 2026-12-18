#include "scene/drag_pill_geometry.h"

#include <algorithm>
#include <cmath>

namespace umbriel {

  std::optional<DragPillLayout>
  computeDragPillForEdge(const wlr_box& contentBox, DragPillEdge edge, DragPillMetrics metrics) {
    if (contentBox.width <= 0 || contentBox.height <= 0) {
      return std::nullopt;
    }

    const int length = std::max(12, metrics.length);
    const int thickness = std::max(2, metrics.thickness);
    const int gap = std::max(0, metrics.gap);

    wlr_box visual{};
    wlr_box hit{};

    if (edge == DragPillEdge::Top || edge == DragPillEdge::Bottom) {
      if (contentBox.width < length || contentBox.height < thickness) {
        return std::nullopt;
      }
      visual.width = length;
      visual.height = thickness;
      visual.x = contentBox.x + (contentBox.width - visual.width) / 2;
      if (edge == DragPillEdge::Top) {
        visual.y = std::clamp(contentBox.y + gap, contentBox.y, contentBox.y + contentBox.height - visual.height);
      } else {
        visual.y = std::clamp(
            contentBox.y + contentBox.height - gap - visual.height,
            contentBox.y,
            contentBox.y + contentBox.height - visual.height
        );
      }
      hit = {
          visual.x - kDragPillHitPadMain,
          visual.y - kDragPillHitPadCross,
          visual.width + 2 * kDragPillHitPadMain,
          visual.height + 2 * kDragPillHitPadCross,
      };
    } else {
      if (contentBox.height < length || contentBox.width < thickness) {
        return std::nullopt;
      }
      visual.width = thickness;
      visual.height = length;
      visual.y = contentBox.y + (contentBox.height - visual.height) / 2;
      if (edge == DragPillEdge::Left) {
        visual.x = std::clamp(contentBox.x + gap, contentBox.x, contentBox.x + contentBox.width - visual.width);
      } else {
        visual.x = std::clamp(
            contentBox.x + contentBox.width - gap - visual.width,
            contentBox.x,
            contentBox.x + contentBox.width - visual.width
        );
      }
      hit = {
          visual.x - kDragPillHitPadCross,
          visual.y - kDragPillHitPadMain,
          visual.width + 2 * kDragPillHitPadCross,
          visual.height + 2 * kDragPillHitPadMain,
      };
    }

    wlr_box clampedHit{};
    if (!wlr_box_intersection(&clampedHit, &hit, &contentBox)) {
      clampedHit = visual;
    }

    return DragPillLayout{
        .visual = visual,
        .hit = clampedHit,
    };
  }

  DragPillDelta dragPillJoystickDelta(double dx, double dy, double sensitivity) {
    const double r = std::hypot(dx, dy);
    if (r <= 1e-9) {
      return {};
    }
    const double clampedSens = std::clamp(sensitivity, 0.25, 5.0);
    const double scale = clampedSens * (1.0 + 2.5 * (r / (r + 120.0)));
    return {dx * scale, dy * scale};
  }

  wlr_box computeStretchedDragPill(const DragPillLayout& rest, double dx, double dy) {
    const int sx = static_cast<int>(std::lround(kDragPillMaxStretch * std::tanh(dx / 60.0)));
    const int sy = static_cast<int>(std::lround(kDragPillMaxStretch * std::tanh(dy / 60.0)));
    wlr_box box = rest.visual;
    if (sx >= 0) {
      box.width += sx;
    } else {
      box.x += sx;
      box.width -= sx;
    }
    if (sy >= 0) {
      box.height += sy;
    } else {
      box.y += sy;
      box.height -= sy;
    }
    return box;
  }

} // namespace umbriel
