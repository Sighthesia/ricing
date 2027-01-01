#pragma once

#include "panel.h"
#include "render/core/color.h"
#include "render/scene/custom_draw_node.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// GPU analytic-SDF quarter-circle corner wedge (opaque display bezel mask).
// Shared between Bar (for bar-owned corners) and ScreenCorners (for all other corners)
// so all four display corners render with identical curvature and fractional-scale AA.
class CornerWedgeNode final : public CustomDrawNode {
  public:
    void setParams(float radius, bool left, bool top, Color color = hex("#000000"));
    void draw(RenderBackend &backend, const CustomDrawContext &context) const override;

  private:
    float radius_ = 0.f;
    bool left_ = true;
    bool top_ = true;
    Color color_ = hex("#000000");
};

// Single-pass GPU analytic-SDF renderer for the bar body and its left/right
// concave corner shoulders. Rendering body + shoulders in one unified SDF pass
// eliminates any alpha double-blending or fractional-scale hairline seam at the
// bar edge and lets each shoulder radius morph smoothly (R <-> 0) into the bar.
class BarFillNode final : public CustomDrawNode {
  public:
    void setParams(float barHeight, float leftRadius, float rightRadius, bool bottom, Color color);
    void draw(RenderBackend &backend, const CustomDrawContext &context) const override;

  private:
    float barHeight_ = 0.f;
    float leftRadius_ = 0.f;
    float rightRadius_ = 0.f;
    bool bottom_ = false;
    Color color_{};
};

struct ScreenCornersConfig {
    int radius = 16; // <= 0 disables all screen corner surfaces
    bool barBottom = false;
    bool barFloating = false;
    bool barActive = true; // when true and !barFloating, Bar owns its 2 edge corners
    bool operator==(const ScreenCornersConfig &) const = default;
};

// Per-output fake rounded display bezel on ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY
// (exclusive_zone = -1, empty click-through input region). Covers whichever screen
// corners the Bar surface does not physically own, so all four display corners
// remain smoothly rounded even over fullscreen windows and maximized apps.
class ScreenCorners {
  public:
    static constexpr uint8_t kTopLeft = 1 << 0;
    static constexpr uint8_t kTopRight = 1 << 1;
    static constexpr uint8_t kBottomRight = 1 << 2;
    static constexpr uint8_t kBottomLeft = 1 << 3;
    static constexpr uint8_t kAllCorners = kTopLeft | kTopRight | kBottomRight | kBottomLeft;

    static uint8_t ownCornerMask(const ScreenCornersConfig &cfg);

    ScreenCorners(WaylandConnection &wayland, RenderContext &renderer);
    ~ScreenCorners();
    ScreenCorners(const ScreenCorners &) = delete;
    ScreenCorners &operator=(const ScreenCorners &) = delete;

    void setConfig(const ScreenCornersConfig &next);
    void syncOutputs();
    void removeOutput(wl_output *output);
    bool hasFinished() const;
    void clear();

  private:
    class CornerSurface;
    WaylandConnection &wayland_;
    RenderContext &renderer_;
    ScreenCornersConfig config_{};
    std::vector<std::unique_ptr<CornerSurface>> surfaces_;
};
