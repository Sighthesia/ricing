#pragma once

#include "render/core/color.h"
#include "render/scene/custom_draw_node.h"
#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Screen-space glow pulse in output-local logical coordinates so every surface
// on that output reveals the exact slice of the same travelling wave at the
// same instant. Features a dynamic wide-to-narrow ring, flash crest + origin
// burst, soft atmospheric halo, and lingering edge afterglow on crossed rims.
class RipplePulseService {
  public:
    static constexpr int kMaxRings = 10;
    static constexpr float kSeedDiameter = 36.f;
    static constexpr float kPeakStroke = 140.f;
    static constexpr float kMinStroke = 14.f;
    static constexpr float kRadiusCurve = 2.2f;
    static constexpr float kEdgeTailMs = 950.f;

    struct Ring {
        std::string outputName; // empty means every output answers
        float originX = 0.f;
        float originY = 0.f;
        long long startedAtUs = 0;
        float durationMs = 950.f;
    };

    struct Sample {
        float originX = 0.f;
        float originY = 0.f;
        float outerRadius = 0.f;
        float stroke = 0.f;
        float elapsedMs = 0.f;
        float travelRadius = 0.f;
        float progress = 0.f;
        float durationMs = 950.f;
    };

    struct Palette {
        Color ring{};
        Color glow{};
        Color flash{};
    };

    bool enabled = true;
    bool suppressEffects = false;
    bool startupMuted = true;
    float durationMs = 950.f;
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

    static float totalLifeMs(float ringDurationMs);
    static bool matchesOutput(const Ring &ring, std::string_view outputName);
    static float coverRadius(float originX, float originY, float width, float height);
    static float travelRadius(float cover, float stroke = kPeakStroke);
    static float ringDiameter(float progress, float travelRadiusValue, float seedDiameter = kSeedDiameter);
    static float ringWidth(float progress);
    static Color ringColor(bool light, Color accent);
    static Palette paletteFor(bool light, Color accent);

  private:
    std::vector<Ring> rings;
};

// Renders up to RipplePulseService::kMaxRings simultaneous dynamic rings,
// flash crests, atmospheric glow, and lingering edge afterglow in one
// premultiplied-alpha GLES2 pass, optionally clipped to a rounded rectangle.
class RippleNode final : public CustomDrawNode {
  public:
    bool sync(const RipplePulseService &service, std::string_view outputName, float hostOriginX, float hostOriginY,
              float screenWidth, float screenHeight, float cornerRadius, bool light, Color accent, long long nowUs,
              float intensity = 1.f, float edgeStrength = 1.f,
              float hostRectX = 0.f, float hostRectY = 0.f, float hostRectW = 0.f, float hostRectH = 0.f,
              float outBleed = 0.f, float shoulderLeft = 0.f, float shoulderRight = 0.f,
              bool shoulderBottom = false);
    void clear();
    bool hasRings() const noexcept { return ringCount > 0; }
    void draw(RenderBackend &backend, const CustomDrawContext &context) const override;

  private:
    std::array<RipplePulseService::Sample, RipplePulseService::kMaxRings> samples{};
    int ringCount = 0;
    float hostOriginX = 0.f;
    float hostOriginY = 0.f;
    float cornerRadius = 0.f;
    float intensity = 1.f;
    float edgeStrength = 1.f;
    float hostRectX = 0.f;
    float hostRectY = 0.f;
    float hostRectW = 0.f;
    float hostRectH = 0.f;
    float outBleed = 0.f;
    float shoulderLeft = 0.f;
    float shoulderRight = 0.f;
    bool shoulderBottom = false;
    bool light = false;
    RipplePulseService::Palette palette{};
};
