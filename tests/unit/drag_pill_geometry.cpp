#include "scene/drag_pill_geometry.h"

#include "check.h"

#include <cmath>
#include <numbers>

namespace {
  bool approx(double a, double b, double eps = 1e-6) { return std::abs(a - b) <= eps; }
} // namespace

UMBRIEL_TEST(insideEdgePlacementOrientsAndInsetsFromContentEdge) {
  const wlr_box content{400, 200, 600, 400};

  const auto top = umbriel::computeDragPillForEdge(content, umbriel::DragPillEdge::Top);
  CHECK(top.has_value());
  CHECK(top->visual.width == 52);
  CHECK(top->visual.height == 6);
  CHECK(top->visual.y == content.y + 12);

  const auto bottom = umbriel::computeDragPillForEdge(content, umbriel::DragPillEdge::Bottom);
  CHECK(bottom.has_value());
  CHECK(bottom->visual.width == 52);
  CHECK(bottom->visual.height == 6);
  CHECK(bottom->visual.y == content.y + content.height - 12 - 6);

  const auto left = umbriel::computeDragPillForEdge(content, umbriel::DragPillEdge::Left);
  CHECK(left.has_value());
  CHECK(left->visual.width == 6);
  CHECK(left->visual.height == 52);
  CHECK(left->visual.x == content.x + 12);

  const auto right = umbriel::computeDragPillForEdge(content, umbriel::DragPillEdge::Right);
  CHECK(right.has_value());
  CHECK(right->visual.width == 6);
  CHECK(right->visual.height == 52);
  CHECK(right->visual.x == content.x + content.width - 12 - 6);
}

UMBRIEL_TEST(hitBoxStaysInsideContentAndTinyWindowReturnsNullopt) {
  const wlr_box content{100, 100, 300, 200};
  const auto top =
      umbriel::computeDragPillForEdge(content, umbriel::DragPillEdge::Top, {.length = 52, .thickness = 6, .gap = 0});
  CHECK(top.has_value());
  CHECK(top->hit.y >= content.y);
  CHECK(top->hit.x >= content.x);

  const wlr_box tiny{100, 100, 30, 30};
  CHECK(!umbriel::computeDragPillForEdge(tiny, umbriel::DragPillEdge::Top).has_value());
  CHECK(!umbriel::computeDragPillForEdge(tiny, umbriel::DragPillEdge::Right).has_value());
}

UMBRIEL_TEST(customMetricsApplyGapAndSize) {
  const wlr_box content{400, 200, 600, 400};
  const auto layout =
      umbriel::computeDragPillForEdge(content, umbriel::DragPillEdge::Top, {.length = 64, .thickness = 8, .gap = 20});
  CHECK(layout.has_value());
  CHECK(layout->visual.width == 64);
  CHECK(layout->visual.height == 8);
  CHECK(layout->visual.y == content.y + 20);
}

UMBRIEL_TEST(joystickCurveIsGentleIsotropicAndScalesWithSensitivity) {
  const auto zero = umbriel::dragPillJoystickDelta(0.0, 0.0);
  CHECK(approx(zero.dx, 0.0));
  CHECK(approx(zero.dy, 0.0));

  const auto small = umbriel::dragPillJoystickDelta(10.0, 0.0);
  const double expectedSmall = 10.0 * (1.0 + 2.5 * (10.0 / 130.0));
  CHECK(approx(small.dx, expectedSmall));
  CHECK(approx(small.dy, 0.0));

  const auto large = umbriel::dragPillJoystickDelta(100.0, 0.0);
  const double expectedLarge = 100.0 * (1.0 + 2.5 * (100.0 / 220.0));
  CHECK(approx(large.dx, expectedLarge));
  CHECK(approx(large.dy, 0.0));

  const auto half = umbriel::dragPillJoystickDelta(100.0, 0.0, 0.5);
  CHECK(approx(half.dx, expectedLarge * 0.5));

  const double diag = 100.0 / std::numbers::sqrt2;
  const auto diagonal = umbriel::dragPillJoystickDelta(diag, diag);
  CHECK(approx(std::hypot(diagonal.dx, diagonal.dy), expectedLarge, 1e-4));

  const auto far = umbriel::dragPillJoystickDelta(10000.0, 0.0);
  CHECK(far.dx > 34000.0);
  CHECK(far.dx < 35000.0);
}

UMBRIEL_TEST(stretchExpandsTowardCursor) {
  const auto rest = umbriel::computeDragPillForEdge({400, 200, 600, 400}, umbriel::DragPillEdge::Top);
  CHECK(rest.has_value());

  const wlr_box right = umbriel::computeStretchedDragPill(*rest, 40.0, 0.0);
  CHECK(right.x == rest->visual.x);
  CHECK(right.width > rest->visual.width);
  CHECK(right.width <= rest->visual.width + umbriel::kDragPillMaxStretch);

  const wlr_box left = umbriel::computeStretchedDragPill(*rest, -40.0, 0.0);
  CHECK(left.x < rest->visual.x);
  CHECK(left.x + left.width == rest->visual.x + rest->visual.width);
}

int main() { return RUN_TESTS(); }
