#include "scene/drag_pill_geometry.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace umbriel {

  namespace {
    constexpr int kEdgeInset = 2;

    int clampSpan(int pos, int size, int minPos, int maxPos) {
      if (maxPos - minPos <= size) {
        return minPos + (maxPos - minPos - size) / 2;
      }
      return std::clamp(pos, minPos, maxPos - size);
    }
  } // namespace

  std::optional<DragPillLayout>
  computeDragPillLayout(const wlr_box& windowBox, const wlr_box& outputBox, DragPillMetrics metrics) {
    if (windowBox.width <= 0 || windowBox.height <= 0 || outputBox.width <= 0 || outputBox.height <= 0) {
      return std::nullopt;
    }

    const int length = std::max(12, metrics.length);
    const int thickness = std::max(2, metrics.thickness);
    const int gap = std::max(0, metrics.gap);
    const int minClearance = std::max(kDragPillMinClearance, gap + thickness + 30);

    const int outRight = outputBox.x + outputBox.width;
    const int outBottom = outputBox.y + outputBox.height;
    const int winRight = windowBox.x + windowBox.width;
    const int winBottom = windowBox.y + windowBox.height;

    struct Candidate {
      DragPillEdge edge;
      int clearance;
    };
    const std::array<Candidate, 4> candidates{{
        {DragPillEdge::Top, windowBox.y - outputBox.y},
        {DragPillEdge::Bottom, outBottom - winBottom},
        {DragPillEdge::Right, outRight - winRight},
        {DragPillEdge::Left, windowBox.x - outputBox.x},
    }};

    DragPillEdge chosen = candidates[0].edge;
    bool found = false;
    for (const auto& candidate : candidates) {
      if (candidate.clearance >= minClearance) {
        chosen = candidate.edge;
        found = true;
        break;
      }
    }
    if (!found) {
      int bestClearance = candidates[0].clearance;
      for (const auto& candidate : candidates) {
        if (candidate.clearance > bestClearance) {
          bestClearance = candidate.clearance;
          chosen = candidate.edge;
        }
      }
    }

    wlr_box visual{};
    wlr_box hit{};
    const int centerX = windowBox.x + windowBox.width / 2;
    const int centerY = windowBox.y + windowBox.height / 2;

    if (chosen == DragPillEdge::Top || chosen == DragPillEdge::Bottom) {
      visual.width = length;
      visual.height = thickness;
      visual.x = clampSpan(
          centerX - visual.width / 2, visual.width, outputBox.x + kDragPillHitPadMain, outRight - kDragPillHitPadMain
      );
      if (chosen == DragPillEdge::Top) {
        visual.y = std::clamp(
            windowBox.y - gap - visual.height, outputBox.y + kEdgeInset, outBottom - visual.height - kEdgeInset
        );
      } else {
        visual.y = std::clamp(winBottom + gap, outputBox.y + kEdgeInset, outBottom - visual.height - kEdgeInset);
      }
      hit = {
          visual.x - kDragPillHitPadMain,
          visual.y - kDragPillHitPadCross,
          visual.width + 2 * kDragPillHitPadMain,
          visual.height + 2 * kDragPillHitPadCross,
      };
    } else {
      visual.width = thickness;
      visual.height = length;
      visual.y = clampSpan(
          centerY - visual.height / 2, visual.height, outputBox.y + kDragPillHitPadMain, outBottom - kDragPillHitPadMain
      );
      if (chosen == DragPillEdge::Right) {
        visual.x = std::clamp(winRight + gap, outputBox.x + kEdgeInset, outRight - visual.width - kEdgeInset);
      } else {
        visual.x = std::clamp(
            windowBox.x - gap - visual.width, outputBox.x + kEdgeInset, outRight - visual.width - kEdgeInset
        );
      }
      hit = {
          visual.x - kDragPillHitPadCross,
          visual.y - kDragPillHitPadMain,
          visual.width + 2 * kDragPillHitPadCross,
          visual.height + 2 * kDragPillHitPadMain,
      };
    }

    return DragPillLayout{
        .edge = chosen,
        .visual = visual,
        .hit = hit,
    };
  }

  DragPillDelta dragPillJoystickDelta(double dx, double dy, double sensitivity) {
    const double r = std::hypot(dx, dy);
    if (r <= 1e-9) {
      return {};
    }
    const double clampedSens = std::clamp(sensitivity, 0.25, 5.0);
    const double scale = clampedSens * (1.2 + 0.025 * r);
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
