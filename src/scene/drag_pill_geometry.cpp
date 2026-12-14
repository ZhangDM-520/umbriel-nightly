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

    DragPillLayout layoutForEdge(
        DragPillEdge edge, const wlr_box& windowBox, const wlr_box& outputBox, int length, int thickness, int gap
    ) {
      const int outRight = outputBox.x + outputBox.width;
      const int outBottom = outputBox.y + outputBox.height;
      const int winRight = windowBox.x + windowBox.width;
      const int winBottom = windowBox.y + windowBox.height;
      const int centerX = windowBox.x + windowBox.width / 2;
      const int centerY = windowBox.y + windowBox.height / 2;

      wlr_box visual{};
      wlr_box hit{};
      if (edge == DragPillEdge::Top || edge == DragPillEdge::Bottom) {
        visual.width = length;
        visual.height = thickness;
        visual.x = clampSpan(
            centerX - visual.width / 2, visual.width, outputBox.x + kDragPillHitPadMain, outRight - kDragPillHitPadMain
        );
        if (edge == DragPillEdge::Top) {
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
            centerY - visual.height / 2,
            visual.height,
            outputBox.y + kDragPillHitPadMain,
            outBottom - kDragPillHitPadMain
        );
        if (edge == DragPillEdge::Right) {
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
      return DragPillLayout{.edge = edge, .visual = visual, .hit = hit};
    }

    // Bounding box covering both the pill hit box and the gap corridor from the window edge to the pill.
    wlr_box reachBoxForEdge(DragPillEdge edge, const wlr_box& windowBox, const wlr_box& hit) {
      const int winRight = windowBox.x + windowBox.width;
      const int winBottom = windowBox.y + windowBox.height;
      switch (edge) {
      case DragPillEdge::Top:
        return {hit.x, hit.y, hit.width, std::max(hit.height, windowBox.y - hit.y)};
      case DragPillEdge::Bottom:
        return {hit.x, winBottom, hit.width, std::max(hit.height, (hit.y + hit.height) - winBottom)};
      case DragPillEdge::Right:
        return {winRight, hit.y, std::max(hit.width, (hit.x + hit.width) - winRight), hit.height};
      case DragPillEdge::Left:
        return {hit.x, hit.y, std::max(hit.width, windowBox.x - hit.x), hit.height};
      }
      return hit;
    }

    bool overlapsAny(const wlr_box& box, std::span<const wlr_box> occluders) {
      wlr_box overlap{};
      for (const auto& occ : occluders) {
        if (wlr_box_intersection(&overlap, &box, &occ)) {
          return true;
        }
      }
      return false;
    }
  } // namespace

  std::optional<DragPillLayout> computeDragPillLayout(
      const wlr_box& windowBox,
      const wlr_box& outputBox,
      DragPillMetrics metrics,
      std::span<const wlr_box> occluders,
      bool requireClear
  ) {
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

    if (requireClear) {
      for (const auto& candidate : candidates) {
        if (candidate.clearance < minClearance) {
          continue;
        }
        const DragPillLayout layout = layoutForEdge(candidate.edge, windowBox, outputBox, length, thickness, gap);
        const wlr_box reach = reachBoxForEdge(candidate.edge, windowBox, layout.hit);
        if (!overlapsAny(reach, occluders)) {
          return layout;
        }
      }
      return std::nullopt;
    }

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

    return layoutForEdge(chosen, windowBox, outputBox, length, thickness, gap);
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
