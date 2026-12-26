#pragma once

#include "render/core/color.h"
#include "render/scene/custom_draw_node.h"
#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Screen-space glow pulse ported from Quickshell's RipplePulseService.qml,
// RippleGlowLogic.js, and RippleGlow.qml. Rings live in output-local logical
// coordinates so every surface on that output reveals the exact slice of the
// same travelling ring at the same instant.
class RipplePulseService {
  public:
    static constexpr int kMaxRings = 10;
    static constexpr float kSeedDiameter = 12.f;
    static constexpr float kMaxRingStroke = 26.f;
    static constexpr float kRadiusCurve = 1.5f;
    static constexpr float kBleed = 0.22f;
    static constexpr float kBleedAlpha = 0.13f;

    struct Ring {
        std::string outputName; // empty means every output answers
        float originX = 0.f;
        float originY = 0.f;
        long long startedAtUs = 0;
        float durationMs = 700.f;
    };

    struct Sample {
        float originX = 0.f;
        float originY = 0.f;
        float diameter = 0.f;
        float stroke = 0.f;
    };

    bool enabled = true;
    bool suppressEffects = false;
    bool startupMuted = true;
    float durationMs = 700.f;
    std::function<void()> onChanged;

    bool trigger(std::string_view outputName, float originX, float originY);
    void clear();
    void setEnabled(bool nextEnabled);
    void setSuppressEffects(bool suppressed);
    void setStartupMuted(bool muted);
    void prune(long long nowUs);
    bool active(long long nowUs) const;
    bool activeFor(std::string_view outputName, long long nowUs) const;
    int collect(std::string_view outputName, float screenWidth, float screenHeight, long long nowUs,
                std::array<Sample, kMaxRings> &out) const;

    static bool matchesOutput(const Ring &ring, std::string_view outputName);
    static float coverRadius(float originX, float originY, float width, float height);
    static float travelRadius(float cover, float stroke = kMaxRingStroke);
    static float ringDiameter(float progress, float travelRadiusValue, float seedDiameter = kSeedDiameter);
    static float ringWidth(float diameter);
    static Color ringColor(bool light, Color accent);

  private:
    std::vector<Ring> rings;
};

// Renders up to RipplePulseService::kMaxRings simultaneous rings + radial
// bleed in one premultiplied-alpha GLES2 pass, optionally clipped to a rounded
// rectangle matching the host surface.
class RippleNode final : public CustomDrawNode {
  public:
    bool sync(const RipplePulseService &service, std::string_view outputName, float hostOriginX, float hostOriginY,
              float screenWidth, float screenHeight, float cornerRadius, bool light, Color accent, long long nowUs);
    void clear();
    bool hasRings() const noexcept { return ringCount > 0; }
    void draw(RenderBackend &backend, const CustomDrawContext &context) const override;

  private:
    std::array<RipplePulseService::Sample, RipplePulseService::kMaxRings> samples{};
    int ringCount = 0;
    float hostOriginX = 0.f;
    float hostOriginY = 0.f;
    float cornerRadius = 0.f;
    Color color{};
};
