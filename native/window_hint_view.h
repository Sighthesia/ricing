#pragma once
#include "apps.h"
#include "device_state.h"
#include "feedback.h"
#include "panel.h"
#include "style.h"
#include <cstdint>
#include <functional>
#include <memory>

// Native C++23 / Noctalia implementation of Quickshell's BarWindowHintContent +
// BarWindowHintStrip + BarWindowHintLabel + BarWindowHintEmpty + WindowHintMenuLogic.
// Owned persistently by Flyout while Control::Hint is active so in-place snapshot
// updates preserve workspace crossings, focus-frame 2-leg journeys, dual-speed
// vertical trail wakes, active-row ghost exits, and rubber-band scrolling.
class WindowHintView {
  public:
    static constexpr float kColumnWidth = 180.f;
    static constexpr float kActiveColumnWidth = 360.f;
    static constexpr float kColumnGutter = 6.f;
    static constexpr float kPanelWidth = 2.f * kColumnWidth + 2.f * kColumnGutter + kActiveColumnWidth; // 732
    static constexpr float kSurfaceInset = 8.f;
    static constexpr float kFaceWidth = kPanelWidth + kSurfaceInset * 2.f; // 748

    WindowHintView(const AppIndex &index, int barHeight, std::function<void(uint64_t)> onActivate);
    ~WindowHintView();
    WindowHintView(const WindowHintView &) = delete;
    WindowHintView &operator=(const WindowHintView &) = delete;

    // Mount scene graph into Flyout's bodyLayer (after Flyout rebuilds).
    void mount(Node &bodyLayer, Renderer &r, const lazer::Look &look, float faceWidth, bool reduce);
    // Detach scene pointers before Flyout clears its scene tree.
    void detach();
    bool mounted() const;

    // Update live snapshot in place without tearing down in-flight animations.
    void setHint(const WindowHintState &hint, Renderer *r, const lazer::Look &look, bool reduce);
    void setBarHeight(int barHeight);

    // Desired body height (including 8px top/bottom surface insets).
    float desiredBodyHeight() const;
    float desiredFaceWidth(float maxScreenW) const;

    // Advance all clocks, strip layout, focus frame, trail wake, geometric masks,
    // row enter/exit/reorder animations, and scroll physics. Returns true while animating.
    bool prepare(Renderer &r, const lazer::Look &look, bool reduce);

    // Handle pointer events in bodyLayer-local coordinates (0,0 = top-left of bodyLayer).
    // Returns true if the scene needs redraw/update.
    bool pointerMove(float bx, float by);
    bool pointerLeave();
    bool pointerButton(float bx, float by, uint32_t button, bool pressed);
    bool pointerWheel(float bx, float by, float deltaY, bool reduce);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
