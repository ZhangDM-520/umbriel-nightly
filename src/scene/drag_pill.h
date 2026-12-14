#pragma once

#include "core/animation.h"
#include "scene/drag_pill_geometry.h"

#include <array>
#include <optional>
#include <span>

struct wlr_scene_rect;
struct wlr_scene_shadow;
struct wlr_scene_tree;

namespace umbriel {

  class Output;
  class View;

  // Single compositor-owned floating border pill rendered in SceneRoot::Overlays for the focused window.
  class DragPill final : public Animatable {
  public:
    explicit DragPill(wlr_scene_tree* parent);
    ~DragPill() override;

    DragPill(const DragPill&) = delete;
    DragPill& operator=(const DragPill&) = delete;

    void sync(View* focusedView, std::span<const wlr_box> occluders = {}, bool requireClear = false);
    void hide();
    void setHovered(bool hovered);
    void setDragOffset(double dx, double dy);
    void clearDrag();

    bool visible() const { return m_visible; }
    bool hitTest(double x, double y) const;
    View* targetView() const { return m_visible ? m_target : nullptr; }

    AnimationPhase animationPhase() const override { return AnimationPhase::Overlays; }
    bool tickAnimations(double nowMsec) override;
    bool hasActiveAnimations() const override { return m_opacity.animating(); }
    bool animatesOn(const Output* output) const override {
      (void)output;
      return m_opacity.animating();
    }

  private:
    void ensureScene();
    void applyVisual(const wlr_box& box);
    void applyColor();
    void fadeTo(double target);
    void disableIfFadedOut();

    wlr_scene_tree* m_parent = nullptr;
    wlr_scene_tree* m_tree = nullptr;
    wlr_scene_shadow* m_shadow = nullptr;
    wlr_scene_rect* m_outline = nullptr;
    wlr_scene_rect* m_visual = nullptr;
    View* m_target = nullptr;
    std::optional<DragPillLayout> m_layout;
    std::optional<wlr_box> m_appliedBox;
    std::optional<std::array<float, 4>> m_appliedColor;
    AnimatedValue m_opacity{0.0};
    bool m_visible = false;
    bool m_hovered = false;
    bool m_dragging = false;
  };

} // namespace umbriel
