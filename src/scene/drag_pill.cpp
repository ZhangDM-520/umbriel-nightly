#include "scene/drag_pill.h"

#include "config/config.h"
#include "scene/color.h"
#include "view/view.h"

#include <algorithm>

// clang-format off
#include "wlr.h"
// clang-format on

namespace umbriel {

  namespace {
    constexpr float kActiveAlpha = 0.95F;
    constexpr float kOutlineRestAlpha = 0.50F;
    constexpr float kOutlineActiveAlpha = 0.75F;
    constexpr float kShadowRestAlpha = 0.35F;
    constexpr float kShadowActiveAlpha = 0.50F;
    constexpr float kShadowSigma = 5.0F;
    constexpr int kOutlinePad = 1;
    constexpr int kShadowPad = 6;

    constexpr std::array<DragPillEdge, 4> kAllEdges{
        DragPillEdge::Top,
        DragPillEdge::Bottom,
        DragPillEdge::Right,
        DragPillEdge::Left,
    };

    bool boxEqual(const wlr_box& a, const wlr_box& b) {
      return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
    }

    bool edgeEnabled(const Config::Appearance::DragPill::Edges& edges, DragPillEdge edge) {
      switch (edge) {
      case DragPillEdge::Top:
        return edges.top;
      case DragPillEdge::Bottom:
        return edges.bottom;
      case DragPillEdge::Right:
        return edges.right;
      case DragPillEdge::Left:
        return edges.left;
      }
      return false;
    }
  } // namespace

  DragPill::DragPill(wlr_scene_tree* parent) : m_parent(parent) {}

  DragPill::~DragPill() {
    for (auto& slot : m_slots) {
      if (slot.tree != nullptr) {
        wlr_scene_node_destroy(&slot.tree->node);
        slot.tree = nullptr;
        slot.shadow = nullptr;
        slot.outline = nullptr;
        slot.visual = nullptr;
      }
    }
  }

  void DragPill::ensureSlotScene(Slot& slot) {
    if (slot.tree != nullptr) {
      return;
    }
    slot.tree = wlr_scene_tree_create(m_parent);
    constexpr float kClear[4] = {0.0F, 0.0F, 0.0F, 0.0F};
    slot.shadow = wlr_scene_shadow_create(slot.tree, 1, 1, 1, kShadowSigma, kClear);
    slot.outline = wlr_scene_rect_create(slot.tree, 1, 1, kClear);
    slot.outline->accepts_input = false;
    slot.visual = wlr_scene_rect_create(slot.tree, 1, 1, kClear);
    slot.visual->accepts_input = false;
    wlr_scene_node_set_enabled(&slot.tree->node, false);
  }

  void DragPill::fadeSlotTo(Slot& slot, double target) {
    const auto& animation = config().animation;
    const auto& border = animation.border;
    if (animation.enabled && border.enabled && border.durationMs > 0) {
      slot.opacity.retarget(target, border.durationMs, border.curve);
    } else {
      slot.opacity = AnimatedValue{target};
    }
  }

  void DragPill::placeSlotAbove(Slot& slot, View* target) {
    if (slot.tree == nullptr) {
      return;
    }
    wlr_scene_tree* viewTree = target != nullptr ? target->sceneTree() : nullptr;
    wlr_scene_tree* viewParent = viewTree != nullptr ? viewTree->node.parent : nullptr;
    wlr_scene_tree* desiredParent = viewParent != nullptr ? viewParent : m_parent;
    if (slot.tree->node.parent != desiredParent) {
      wlr_scene_node_reparent(&slot.tree->node, desiredParent);
      slot.appliedBox = std::nullopt;
    }
    if (viewTree != nullptr && slot.tree->node.parent == viewParent) {
      wlr_scene_node_place_above(&slot.tree->node, &viewTree->node);
    }
  }

  void DragPill::reparentSlotToFallback(Slot& slot) {
    if (slot.tree == nullptr || slot.tree->node.parent == m_parent) {
      return;
    }
    int oldPx = 0;
    int oldPy = 0;
    if (slot.tree->node.parent != nullptr) {
      wlr_scene_node_coords(&slot.tree->node.parent->node, &oldPx, &oldPy);
    }
    wlr_scene_node_reparent(&slot.tree->node, m_parent);
    if (slot.appliedBox.has_value()) {
      const wlr_box layoutBox{
          .x = slot.appliedBox->x + oldPx,
          .y = slot.appliedBox->y + oldPy,
          .width = slot.appliedBox->width,
          .height = slot.appliedBox->height,
      };
      slot.appliedBox = std::nullopt;
      applyVisual(slot, layoutBox);
    }
  }

  void DragPill::disableIfFadedOut(Slot& slot) {
    if (!slot.visible && !slot.opacity.animating() && slot.tree != nullptr && slot.opacity.current() <= 0.001) {
      wlr_scene_node_set_enabled(&slot.tree->node, false);
      reparentSlotToFallback(slot);
    }
  }

  void DragPill::hideSlot(Slot& slot, DragPillEdge edge) {
    if (!slot.visible && !slot.layout.has_value()) {
      return;
    }
    slot.visible = false;
    slot.layout = std::nullopt;
    if (slot.tree != nullptr) {
      fadeSlotTo(slot, 0.0);
      if (slot.opacity.animating()) {
        applyColor(slot, edge);
      }
      disableIfFadedOut(slot);
    }
  }

  bool DragPill::visible() const {
    return std::ranges::any_of(m_slots, [](const Slot& s) { return s.visible; });
  }

  bool DragPill::hasActiveAnimations() const {
    return std::ranges::any_of(m_slots, [](const Slot& s) { return s.opacity.animating(); });
  }

  void DragPill::sync(View* focusedView) {
    const auto& pillCfg = config().appearance.dragPill;
    if (!pillCfg.enabled || focusedView == nullptr || !focusedView->mapped() || focusedView->currentFullscreen()) {
      hide();
      return;
    }
    if (m_draggedEdge.has_value() && m_target == focusedView) {
      placeSlotAbove(m_slots[slotIndex(*m_draggedEdge)], focusedView);
      return;
    }
    int sx = 0;
    int sy = 0;
    if (focusedView->sceneTree() == nullptr || !wlr_scene_node_coords(&focusedView->sceneTree()->node, &sx, &sy)) {
      hide();
      return;
    }
    const auto size = focusedView->currentSize();
    const wlr_box contentBox{
        .x = sx,
        .y = sy,
        .width = size.width,
        .height = size.height,
    };
    const DragPillMetrics metrics{
        .length = pillCfg.length,
        .thickness = pillCfg.thickness,
        .gap = pillCfg.gap,
    };

    const bool targetChanged = m_target != focusedView;
    m_target = focusedView;
    m_output = focusedView->currentOutput();
    if (targetChanged) {
      m_hoveredEdge = std::nullopt;
      m_draggedEdge = std::nullopt;
    }

    for (const DragPillEdge edge : kAllEdges) {
      Slot& slot = m_slots[slotIndex(edge)];
      if (!edgeEnabled(pillCfg.edges, edge)) {
        hideSlot(slot, edge);
        continue;
      }
      const auto layout = computeDragPillForEdge(contentBox, edge, metrics);
      if (!layout) {
        hideSlot(slot, edge);
        continue;
      }
      if (slot.visible
          && !targetChanged
          && slot.layout.has_value()
          && boxEqual(slot.layout->visual, layout->visual)) {
        placeSlotAbove(slot, focusedView);
        applyVisual(slot, slot.layout->visual);
        applyColor(slot, edge);
        continue;
      }
      const bool appearing = !slot.visible || targetChanged;
      if (m_hoveredEdge == edge) {
        m_hoveredEdge = std::nullopt;
      }
      ensureSlotScene(slot);
      placeSlotAbove(slot, focusedView);
      slot.layout = *layout;
      slot.visible = true;
      wlr_scene_node_set_enabled(&slot.tree->node, true);
      applyVisual(slot, slot.layout->visual);
      if (appearing) {
        if (targetChanged) {
          slot.opacity = AnimatedValue{0.0};
        }
        fadeSlotTo(slot, 1.0);
      }
      applyColor(slot, edge);
    }
  }

  void DragPill::hide() {
    m_target = nullptr;
    m_hoveredEdge = std::nullopt;
    m_draggedEdge = std::nullopt;
    for (const DragPillEdge edge : kAllEdges) {
      Slot& slot = m_slots[slotIndex(edge)];
      reparentSlotToFallback(slot);
      hideSlot(slot, edge);
    }
    if (!hasActiveAnimations()) {
      m_output = nullptr;
    }
  }

  void DragPill::onOutputRemoved(const Output* output) {
    if (output == nullptr || m_output != output) {
      return;
    }
    m_output = nullptr;
    m_target = nullptr;
    m_hoveredEdge = std::nullopt;
    m_draggedEdge = std::nullopt;
    for (auto& slot : m_slots) {
      slot.visible = false;
      slot.layout = std::nullopt;
      slot.opacity = AnimatedValue{0.0};
      slot.appliedColor = std::nullopt;
      if (slot.tree != nullptr) {
        wlr_scene_node_set_enabled(&slot.tree->node, false);
        reparentSlotToFallback(slot);
      }
    }
  }

  void DragPill::updateHover(double x, double y, bool uncovered) {
    const auto next = uncovered ? hitTestEdge(x, y) : std::nullopt;
    if (m_hoveredEdge == next) {
      return;
    }
    const auto prev = m_hoveredEdge;
    m_hoveredEdge = next;
    if (prev.has_value()) {
      Slot& slot = m_slots[slotIndex(*prev)];
      if (slot.visible) {
        applyColor(slot, *prev);
      }
    }
    if (next.has_value()) {
      Slot& slot = m_slots[slotIndex(*next)];
      if (slot.visible) {
        applyColor(slot, *next);
      }
    }
  }

  void DragPill::beginDrag(DragPillEdge edge) {
    Slot& active = m_slots[slotIndex(edge)];
    if (!active.visible || !active.layout.has_value()) {
      return;
    }
    m_draggedEdge = edge;
    applyColor(active, edge);
    for (const DragPillEdge other : kAllEdges) {
      if (other != edge) {
        hideSlot(m_slots[slotIndex(other)], other);
      }
    }
  }

  void DragPill::setDragOffset(double dx, double dy) {
    if (!m_draggedEdge.has_value()) {
      return;
    }
    Slot& slot = m_slots[slotIndex(*m_draggedEdge)];
    if (!slot.visible || !slot.layout.has_value()) {
      return;
    }
    applyVisual(slot, computeStretchedDragPill(*slot.layout, dx, dy));
    applyColor(slot, *m_draggedEdge);
  }

  void DragPill::clearDrag() {
    if (!m_draggedEdge.has_value()) {
      return;
    }
    const DragPillEdge prev = *m_draggedEdge;
    m_draggedEdge = std::nullopt;
    Slot& slot = m_slots[slotIndex(prev)];
    if (slot.visible && slot.layout.has_value()) {
      applyVisual(slot, slot.layout->visual);
      applyColor(slot, prev);
    }
  }

  std::optional<DragPillEdge> DragPill::hitTestEdge(double x, double y) const {
    for (const DragPillEdge edge : kAllEdges) {
      const Slot& slot = m_slots[slotIndex(edge)];
      if (!slot.visible || !slot.layout.has_value()) {
        continue;
      }
      const wlr_box& hit = slot.layout->hit;
      if (x >= hit.x && x < hit.x + hit.width && y >= hit.y && y < hit.y + hit.height) {
        return edge;
      }
    }
    return std::nullopt;
  }

  bool DragPill::tickAnimations(double nowMsec) {
    bool anyAnimating = false;
    for (const DragPillEdge edge : kAllEdges) {
      Slot& slot = m_slots[slotIndex(edge)];
      if (!slot.opacity.animating()) {
        continue;
      }
      const bool stillAnimating = slot.opacity.tick(nowMsec);
      if (slot.tree != nullptr) {
        applyColor(slot, edge);
        disableIfFadedOut(slot);
      }
      anyAnimating = anyAnimating || stillAnimating;
    }
    if (!anyAnimating && !visible()) {
      m_output = nullptr;
    }
    return anyAnimating;
  }

  void DragPill::applyVisual(Slot& slot, const wlr_box& box) {
    if (slot.visual == nullptr || slot.outline == nullptr || slot.shadow == nullptr) {
      return;
    }
    int parentX = 0;
    int parentY = 0;
    if (slot.tree != nullptr && slot.tree->node.parent != nullptr) {
      wlr_scene_node_coords(&slot.tree->node.parent->node, &parentX, &parentY);
    }
    const wlr_box localBox{
        .x = box.x - parentX,
        .y = box.y - parentY,
        .width = box.width,
        .height = box.height,
    };
    if (slot.appliedBox.has_value() && boxEqual(*slot.appliedBox, localBox)) {
      return;
    }
    slot.appliedBox = localBox;
    const int w = std::max(1, localBox.width);
    const int h = std::max(1, localBox.height);
    const int radius = std::max(1, std::min(w, h) / 2);

    const int ow = w + 2 * kOutlinePad;
    const int oh = h + 2 * kOutlinePad;
    const int oRadius = std::max(1, std::min(ow, oh) / 2);

    const int sw = ow + 2 * kShadowPad;
    const int sh = oh + 2 * kShadowPad;
    wlr_scene_node_set_position(
        &slot.shadow->node, localBox.x - kOutlinePad - kShadowPad, localBox.y - kOutlinePad - kShadowPad
    );
    wlr_scene_shadow_set_size(slot.shadow, sw, sh);
    wlr_scene_shadow_set_corner_radius(slot.shadow, oRadius);

    wlr_scene_node_set_position(&slot.outline->node, localBox.x - kOutlinePad, localBox.y - kOutlinePad);
    wlr_scene_rect_set_size(slot.outline, ow, oh);
    wlr_scene_rect_set_corner_radius(slot.outline, oRadius);

    wlr_scene_node_set_position(&slot.visual->node, localBox.x, localBox.y);
    wlr_scene_rect_set_size(slot.visual, w, h);
    wlr_scene_rect_set_corner_radius(slot.visual, radius);
  }

  void DragPill::applyColor(Slot& slot, DragPillEdge edge) {
    if (slot.visual == nullptr || slot.outline == nullptr || slot.shadow == nullptr) {
      return;
    }
    const bool active = (m_hoveredEdge == edge) || (m_draggedEdge == edge);
    const float fade = static_cast<float>(std::clamp(slot.opacity.current(), 0.0, 1.0));
    const float restOpacity = static_cast<float>(std::clamp(config().appearance.dragPill.opacity, 0.0, 1.0));
    const auto& borderColors = config().colors.border;

    float color[4]{};
    const float alpha = (active ? kActiveAlpha : restOpacity) * fade;
    premultiplied(color, active ? borderColors.focused : borderColors.unfocused, alpha);
    const std::array<float, 4> key{color[0], color[1], color[2], color[3]};
    if (slot.appliedColor.has_value() && *slot.appliedColor == key) {
      return;
    }
    slot.appliedColor = key;

    const float shadowAlpha = (active ? kShadowActiveAlpha : (kShadowRestAlpha * restOpacity)) * fade;
    const float shadowColor[4] = {0.0F, 0.0F, 0.0F, shadowAlpha};
    wlr_scene_shadow_set_color(slot.shadow, shadowColor);

    const float outlineAlpha = (active ? kOutlineActiveAlpha : (kOutlineRestAlpha * restOpacity)) * fade;
    const float outlineColor[4] = {0.0F, 0.0F, 0.0F, outlineAlpha};
    wlr_scene_rect_set_color(slot.outline, outlineColor);

    wlr_scene_rect_set_color(slot.visual, color);
  }

} // namespace umbriel
