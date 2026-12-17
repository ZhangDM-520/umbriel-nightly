#pragma once

#include "core/animation.h"
#include "scene/drag_pill_geometry.h"

#include <array>
#include <optional>

struct wlr_scene_rect;
struct wlr_scene_shadow;
struct wlr_scene_tree;

namespace umbriel {

  class Output;
  class View;

  // Single compositor-owned floating drag pill manager rendered directly above the focused window's scene tree.
  // Supports up to 4 independent edge slots (Top, Bottom, Right, Left) inset from the content edge.
  class DragPill final : public Animatable {
  public:
    explicit DragPill(wlr_scene_tree* parent);
    ~DragPill() override;

    DragPill(const DragPill&) = delete;
    DragPill& operator=(const DragPill&) = delete;

    void sync(View* focusedView);
    void hide();
    void onOutputRemoved(const Output* output);
    void updateHover(double x, double y, bool uncovered = true);
    void beginDrag(DragPillEdge edge);
    void setDragOffset(double dx, double dy);
    void clearDrag();

    bool visible() const;
    std::optional<DragPillEdge> hitTestEdge(double x, double y) const;
    View* targetView() const { return visible() ? m_target : nullptr; }
    const Output* output() const { return m_output; }

    AnimationPhase animationPhase() const override { return AnimationPhase::Overlays; }
    bool tickAnimations(double nowMsec) override;
    bool hasActiveAnimations() const override;
    bool animatesOn(const Output* output) const override {
      return m_output == output && hasActiveAnimations();
    }

  private:
    struct Slot {
      wlr_scene_tree* tree = nullptr;
      wlr_scene_shadow* shadow = nullptr;
      wlr_scene_rect* outline = nullptr;
      wlr_scene_rect* visual = nullptr;
      std::optional<DragPillLayout> layout;
      std::optional<wlr_box> appliedBox;
      std::optional<std::array<float, 4>> appliedColor;
      AnimatedValue opacity{0.0};
      bool visible = false;
    };

    static constexpr std::size_t slotIndex(DragPillEdge edge) { return static_cast<std::size_t>(edge); }

    void ensureSlotScene(Slot& slot);
    void placeSlotAbove(Slot& slot, View* target);
    void reparentSlotToFallback(Slot& slot);
    void applyVisual(Slot& slot, const wlr_box& box);
    void applyColor(Slot& slot, DragPillEdge edge);
    void fadeSlotTo(Slot& slot, double target);
    void hideSlot(Slot& slot, DragPillEdge edge);
    void disableIfFadedOut(Slot& slot);

    wlr_scene_tree* m_parent = nullptr;
    std::array<Slot, 4> m_slots{};
    View* m_target = nullptr;
    // Retained across fade-outs so `animatesOn(output)` wakes only that output and
    // `Server::syncDragPill()` can still schedule a frame when `focused` becomes null.
    const Output* m_output = nullptr;
    std::optional<DragPillEdge> m_hoveredEdge;
    std::optional<DragPillEdge> m_draggedEdge;
  };

} // namespace umbriel
