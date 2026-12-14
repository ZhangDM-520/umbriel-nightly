#include "scene/drag_pill.h"

#include "config/config.h"
#include "output/output.h"
#include "scene/color.h"
#include "view/view.h"

// clang-format off
#include <algorithm>
#include "wlr.h"
// clang-format on

namespace umbriel {

  namespace {
    constexpr float kRestAlpha = 0.70F;
    constexpr float kActiveAlpha = 0.95F;
    constexpr float kOutlineRestAlpha = 0.50F;
    constexpr float kOutlineActiveAlpha = 0.75F;
    constexpr float kShadowRestAlpha = 0.35F;
    constexpr float kShadowActiveAlpha = 0.50F;
    constexpr float kShadowSigma = 5.0F;
    constexpr int kOutlinePad = 1;
    constexpr int kShadowPad = 6;

    bool boxEqual(const wlr_box& a, const wlr_box& b) {
      return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
    }
  } // namespace

  DragPill::DragPill(wlr_scene_tree* parent) : m_parent(parent) {}

  DragPill::~DragPill() {
    if (m_tree != nullptr) {
      wlr_scene_node_destroy(&m_tree->node);
      m_tree = nullptr;
      m_shadow = nullptr;
      m_outline = nullptr;
      m_visual = nullptr;
    }
  }

  void DragPill::ensureScene() {
    if (m_tree != nullptr) {
      return;
    }
    m_tree = wlr_scene_tree_create(m_parent);
    constexpr float kClear[4] = {0.0F, 0.0F, 0.0F, 0.0F};
    m_shadow = wlr_scene_shadow_create(m_tree, 1, 1, 1, kShadowSigma, kClear);
    m_outline = wlr_scene_rect_create(m_tree, 1, 1, kClear);
    m_outline->accepts_input = false;
    m_visual = wlr_scene_rect_create(m_tree, 1, 1, kClear);
    m_visual->accepts_input = false;
    wlr_scene_node_set_enabled(&m_tree->node, false);
  }

  void DragPill::fadeTo(double target) {
    const auto& animation = config().animation;
    const auto& border = animation.border;
    if (animation.enabled && border.enabled && border.durationMs > 0) {
      m_opacity.retarget(target, border.durationMs, border.curve);
    } else {
      m_opacity = AnimatedValue{target};
    }
  }

  void DragPill::disableIfFadedOut() {
    if (!m_visible && !m_opacity.animating() && m_tree != nullptr && m_opacity.current() <= 0.001) {
      wlr_scene_node_set_enabled(&m_tree->node, false);
    }
  }

  void DragPill::sync(View* focusedView, std::span<const wlr_box> occluders, bool requireClear) {
    const auto& pillCfg = config().appearance.dragPill;
    if (!pillCfg.enabled
        || focusedView == nullptr
        || !focusedView->mapped()
        || focusedView->currentFullscreen()
        || focusedView->maximizedToEdges()
        || focusedView->scheduledMaximized()
        || focusedView->floatingMaximized()) {
      hide();
      return;
    }
    if (m_dragging && m_target == focusedView && m_layout.has_value()) {
      return;
    }
    Output* output = focusedView->currentOutput();
    if (output == nullptr) {
      hide();
      return;
    }
    int sx = 0;
    int sy = 0;
    if (focusedView->sceneTree() == nullptr || !wlr_scene_node_coords(&focusedView->sceneTree()->node, &sx, &sy)) {
      hide();
      return;
    }
    const auto size = focusedView->currentSize();
    const int border = focusedView->decorationBorderWidth();
    const int titleH = focusedView->titleBarHeight();
    const wlr_box windowBox{
        .x = sx - border,
        .y = sy - titleH - border,
        .width = size.width + 2 * border,
        .height = size.height + titleH + 2 * border,
    };
    const DragPillMetrics metrics{
        .length = pillCfg.length,
        .thickness = pillCfg.thickness,
        .gap = pillCfg.gap,
    };
    const auto layout = computeDragPillLayout(windowBox, output->layoutBox(), metrics, occluders, requireClear);
    if (!layout) {
      hide();
      return;
    }

    if (m_visible
        && m_target == focusedView
        && m_layout.has_value()
        && m_layout->edge == layout->edge
        && boxEqual(m_layout->visual, layout->visual)) {
      applyColor();
      return;
    }

    const bool appearing = !m_visible || m_target != focusedView;
    ensureScene();
    m_target = focusedView;
    m_layout = *layout;
    m_visible = true;
    wlr_scene_node_set_enabled(&m_tree->node, true);
    applyVisual(m_layout->visual);
    if (appearing) {
      m_opacity = AnimatedValue{0.0};
      fadeTo(1.0);
    }
    applyColor();
  }

  void DragPill::hide() {
    const bool wasVisible = m_visible;
    m_visible = false;
    m_hovered = false;
    m_dragging = false;
    m_target = nullptr;
    m_layout.reset();
    if (m_tree == nullptr || (!wasVisible && !m_opacity.animating())) {
      return;
    }
    if (wasVisible) {
      fadeTo(0.0);
    }
    applyColor();
    disableIfFadedOut();
  }

  bool DragPill::tickAnimations(double nowMsec) {
    if (!m_opacity.tick(nowMsec)) {
      disableIfFadedOut();
      return false;
    }
    applyColor();
    disableIfFadedOut();
    return m_opacity.animating();
  }

  void DragPill::setHovered(bool hovered) {
    if (!m_visible) {
      hovered = false;
    }
    if (m_hovered == hovered) {
      return;
    }
    m_hovered = hovered;
    if (m_visual != nullptr) {
      applyColor();
    }
  }

  void DragPill::setDragOffset(double dx, double dy) {
    if (!m_visible || !m_layout.has_value()) {
      return;
    }
    const bool wasDragging = m_dragging;
    m_dragging = true;
    applyVisual(computeStretchedDragPill(*m_layout, dx, dy));
    if (!wasDragging) {
      applyColor();
    }
  }

  void DragPill::clearDrag() {
    if (!m_dragging) {
      return;
    }
    m_dragging = false;
    if (m_visible && m_layout.has_value()) {
      applyVisual(m_layout->visual);
      applyColor();
    }
  }

  bool DragPill::hitTest(double x, double y) const {
    return m_visible && m_layout.has_value() && wlr_box_contains_point(&m_layout->hit, x, y);
  }

  void DragPill::applyVisual(const wlr_box& box) {
    if (m_visual == nullptr || m_outline == nullptr || m_shadow == nullptr) {
      return;
    }
    if (m_appliedBox.has_value() && boxEqual(*m_appliedBox, box)) {
      return;
    }
    m_appliedBox = box;

    const int w = std::max(1, box.width);
    const int h = std::max(1, box.height);
    const int radius = std::max(1, std::min(w, h) / 2);

    const int ow = w + 2 * kOutlinePad;
    const int oh = h + 2 * kOutlinePad;
    const int oRadius = std::max(1, std::min(ow, oh) / 2);

    const int sw = ow + 2 * kShadowPad;
    const int sh = oh + 2 * kShadowPad;
    wlr_scene_node_set_position(&m_shadow->node, box.x - kOutlinePad - kShadowPad, box.y - kOutlinePad - kShadowPad);
    wlr_scene_shadow_set_size(m_shadow, sw, sh);
    wlr_scene_shadow_set_corner_radius(m_shadow, oRadius);

    wlr_scene_node_set_position(&m_outline->node, box.x - kOutlinePad, box.y - kOutlinePad);
    wlr_scene_rect_set_size(m_outline, ow, oh);
    wlr_scene_rect_set_corner_radius(m_outline, oRadius);

    wlr_scene_node_set_position(&m_visual->node, box.x, box.y);
    wlr_scene_rect_set_size(m_visual, w, h);
    wlr_scene_rect_set_corner_radius(m_visual, radius);
  }

  void DragPill::applyColor() {
    if (m_visual == nullptr || m_outline == nullptr || m_shadow == nullptr) {
      return;
    }
    const bool active = m_hovered || m_dragging;
    const float fade = static_cast<float>(std::clamp(m_opacity.current(), 0.0, 1.0));

    float color[4]{};
    const float alpha = (active ? kActiveAlpha : kRestAlpha) * fade;
    premultiplied(color, config().colors.titleBar.text, alpha);
    const std::array<float, 4> key{color[0], color[1], color[2], color[3]};
    if (m_appliedColor.has_value() && *m_appliedColor == key) {
      return;
    }
    m_appliedColor = key;

    const float shadowAlpha = (active ? kShadowActiveAlpha : kShadowRestAlpha) * fade;
    const float shadowColor[4] = {0.0F, 0.0F, 0.0F, shadowAlpha};
    wlr_scene_shadow_set_color(m_shadow, shadowColor);

    const float outlineAlpha = (active ? kOutlineActiveAlpha : kOutlineRestAlpha) * fade;
    const float outlineColor[4] = {0.0F, 0.0F, 0.0F, outlineAlpha};
    wlr_scene_rect_set_color(m_outline, outlineColor);

    wlr_scene_rect_set_color(m_visual, color);
  }

} // namespace umbriel
