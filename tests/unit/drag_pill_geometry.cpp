#include "scene/drag_pill_geometry.h"

#include "check.h"

#include <cmath>
#include <numbers>

namespace {
  bool approx(double a, double b, double eps = 1e-6) { return std::abs(a - b) <= eps; }
} // namespace

UMBRIEL_TEST(edgeSelectionTopPreferredAndHorizontal) {
  const wlr_box output{0, 0, 1920, 1080};
  const wlr_box window{400, 200, 600, 400};
  const auto layout = umbriel::computeDragPillLayout(window, output);
  CHECK(layout.has_value());
  CHECK(layout->edge == umbriel::DragPillEdge::Top);
  CHECK(layout->visual.width == 52);
  CHECK(layout->visual.height == 6);
  CHECK(layout->visual.y == window.y - 12 - 6);
}

UMBRIEL_TEST(edgeSelectionFallsBackToBottomThenRightThenLeft) {
  const wlr_box output{0, 0, 1920, 1080};

  // Top blocked -> Bottom (horizontal).
  const auto bottom = umbriel::computeDragPillLayout({400, 10, 600, 400}, output);
  CHECK(bottom.has_value());
  CHECK(bottom->edge == umbriel::DragPillEdge::Bottom);
  CHECK(bottom->visual.width > bottom->visual.height);

  // Top and Bottom blocked -> Right (vertical).
  const auto right = umbriel::computeDragPillLayout({400, 10, 600, 1060}, output);
  CHECK(right.has_value());
  CHECK(right->edge == umbriel::DragPillEdge::Right);
  CHECK(right->visual.width == 6);
  CHECK(right->visual.height == 52);

  // Top, Bottom, Right blocked -> Left (vertical).
  const auto left = umbriel::computeDragPillLayout({400, 10, 1510, 1060}, output);
  CHECK(left.has_value());
  CHECK(left->edge == umbriel::DragPillEdge::Left);
  CHECK(left->visual.width == 6);
  CHECK(left->visual.height == 52);
}

UMBRIEL_TEST(customMetricsApplyGapAndSize) {
  const wlr_box output{0, 0, 1920, 1080};
  const wlr_box window{400, 200, 600, 400};
  const auto layout = umbriel::computeDragPillLayout(window, output, {.length = 64, .thickness = 8, .gap = 20});
  CHECK(layout.has_value());
  CHECK(layout->edge == umbriel::DragPillEdge::Top);
  CHECK(layout->visual.width == 64);
  CHECK(layout->visual.height == 8);
  CHECK(layout->visual.y == window.y - 20 - 8);
}

UMBRIEL_TEST(joystickCurveIsGentleIsotropicAndScalesWithSensitivity) {
  const auto zero = umbriel::dragPillJoystickDelta(0.0, 0.0);
  CHECK(approx(zero.dx, 0.0));
  CHECK(approx(zero.dy, 0.0));

  const auto small = umbriel::dragPillJoystickDelta(10.0, 0.0);
  CHECK(approx(small.dx, 14.5));
  CHECK(approx(small.dy, 0.0));

  const auto large = umbriel::dragPillJoystickDelta(100.0, 0.0);
  CHECK(approx(large.dx, 370.0));
  CHECK(approx(large.dy, 0.0));

  const auto half = umbriel::dragPillJoystickDelta(100.0, 0.0, 0.5);
  CHECK(approx(half.dx, 185.0));

  const double diag = 100.0 / std::numbers::sqrt2;
  const auto diagonal = umbriel::dragPillJoystickDelta(diag, diag);
  CHECK(approx(std::hypot(diagonal.dx, diagonal.dy), 370.0, 1e-4));
}

UMBRIEL_TEST(stretchExpandsTowardCursor) {
  const wlr_box output{0, 0, 1920, 1080};
  const auto rest = umbriel::computeDragPillLayout({400, 200, 600, 400}, output);
  CHECK(rest.has_value());

  const wlr_box right = umbriel::computeStretchedDragPill(*rest, 40.0, 0.0);
  CHECK(right.x == rest->visual.x);
  CHECK(right.width > rest->visual.width);
  CHECK(right.width <= rest->visual.width + umbriel::kDragPillMaxStretch);

  const wlr_box left = umbriel::computeStretchedDragPill(*rest, -40.0, 0.0);
  CHECK(left.x < rest->visual.x);
  CHECK(left.x + left.width == rest->visual.x + rest->visual.width);
}

UMBRIEL_TEST(requireClearAvoidsOccludedEdgeAndHidesWhenNoneClear) {
  const wlr_box output{0, 0, 1920, 1080};
  const wlr_box window{400, 200, 600, 400};

  // Window sitting above `window` blocks Top; Bottom is clear.
  const wlr_box above{400, 50, 600, 145};
  const auto ignoredWhenDisabled = umbriel::computeDragPillLayout(window, output, {}, {&above, 1}, false);
  CHECK(ignoredWhenDisabled.has_value());
  CHECK(ignoredWhenDisabled->edge == umbriel::DragPillEdge::Top);

  const auto avoidsTop = umbriel::computeDragPillLayout(window, output, {}, {&above, 1}, true);
  CHECK(avoidsTop.has_value());
  CHECK(avoidsTop->edge == umbriel::DragPillEdge::Bottom);

  // Thin window sitting only in the gap corridor between `window` and its top pill also blocks Top.
  const wlr_box inGap{650, 194, 100, 4};
  const auto avoidsCorridor = umbriel::computeDragPillLayout(window, output, {}, {&inGap, 1}, true);
  CHECK(avoidsCorridor.has_value());
  CHECK(avoidsCorridor->edge == umbriel::DragPillEdge::Bottom);

  // Two side-by-side tiled windows with narrow outer gaps (10px < minClearance) and neighbor on Right -> hides.
  const wlr_box tiledLeft{10, 10, 945, 1060};
  const wlr_box tiledRight{965, 10, 945, 1060};
  const auto hidden = umbriel::computeDragPillLayout(tiledLeft, output, {}, {&tiledRight, 1}, true);
  CHECK(!hidden.has_value());
}

int main() { return RUN_TESTS(); }
