#pragma once

#include "panel.h"
#include "render/core/color.h"
#include "render/core/texture_handle.h"
#include <functional>
#include <memory>
#include <string>
#include <utility>

struct WallpaperConfig {
    std::string path;
    std::string mode = "crop";
    bool light = false;
    bool reducedMotion = false;
    std::string parallax = "adaptive";           // "adaptive", "force", "off"
    bool parallaxHorizontal = true;              // used when parallax == "force"
    bool parallaxVertical = false;               // used when parallax == "force"
    std::string parallaxMode = "adaptive";       // "fixed", "adaptive"
    std::string parallaxSingleAlign = "center";  // "start", "center"
    std::string parallaxCurve = "smooth";        // "smooth" (OutCubic), "heavy" (heavy spring), "sync" (tight spring)
    int parallaxSpan = 4;                        // 2..8
    float parallaxZoom = 0.15f;                  // 0..0.30
    // Theme floor fallbacks; a wallpaper palette replaces these with mSurface.
    Color floorDark = hex("#1c1b1f");
    Color floorLight = hex("#F2F0F5");
    bool operator==(const WallpaperConfig &) const = default;
};

inline bool wallpaperParallaxEnabled(const WallpaperConfig &config) {
    if (config.reducedMotion || config.parallax == "off")
        return false;
    if (config.parallax == "force")
        return config.parallaxHorizontal || config.parallaxVertical;
    return true;
}

// Shared 1D parallax progress [0, 1] used by both WallpaperSurface and the
// settings wallpaper crop preview. When count <= 1 (single column or single
// effective workspace), honors parallaxSingleAlign ("center" -> 0.5, "start" -> 0).
inline float computeWallpaperParallaxProgress(const WallpaperConfig &config, int index, int count) {
    if (count <= 1)
        return config.parallaxSingleAlign == "center" ? 0.5f : 0.f;
    const int denom = config.parallaxMode == "adaptive" ? std::max(2, count) - 1
                                                        : std::clamp(config.parallaxSpan, 2, 8) - 1;
    return std::clamp(float(std::max(1, index) - 1) / float(denom), 0.f, 1.f);
}

// Effective minimum zoom factor (>= 1.0) for one parallax axis.
// In "adaptive" distribution mode, scales smoothly with item count so a single
// window / workspace never needlessly crops a screen-matched wallpaper (0% extra
// zoom), while 2 / 3 / 4+ items ramp gently up to the configured cap (`parallaxZoom`).
// In "fixed" distribution mode, applies the configured zoom directly.
inline float computeWallpaperParallaxMinZoom(const WallpaperConfig &config, int count) {
    if (!wallpaperParallaxEnabled(config))
        return 1.f;
    const float cap = std::clamp(config.parallaxZoom, 0.f, 0.30f);
    if (cap <= 0.001f)
        return 1.f;
    if (config.parallaxMode != "adaptive")
        return 1.f + cap;
    if (count <= 1)
        return 1.f;
    const float factor = count == 2 ? 0.55f : count == 3 ? 0.80f : 1.0f;
    return 1.f + cap * factor;
}

struct OverviewBackdropConfig {
    bool enabled = false;
    bool solid = false;
    float blur = 0.4f;
    float tint = 0.5f;
    std::string path;
    std::string mode = "crop";
    bool light = false;
    bool reducedMotion = false;
    Color floorDark = hex("#1c1b1f");
    Color floorLight = hex("#F2F0F5");
    bool operator==(const OverviewBackdropConfig &) const = default;
};

// Read-only GPU snapshot of the live desktop wallpaper on one output, allowing
// Bar's concave shoulders to composite directly against the desktop wallpaper
// (seeing straight through opaque maximize-to-edge windows with zero seam).
struct WallpaperBackdropSnapshot {
    bool valid = false;
    float screenW = 0.f, screenH = 0.f;
    Color floorColor{};
    int mode = 0; // 0=crop, 1=fit, 2=stretch, 3=tile, 4=center
    TextureId settledTex{};
    float settledTexW = 1.f, settledTexH = 1.f;
    float settledOpacity = 0.f;
    bool revealing = false;
    TextureId incomingTex{};
    float incomingTexW = 1.f, incomingTexH = 1.f;
    float revealRadius = 0.f, revealOriginX = 0.f, revealOriginY = 0.f;
    int parallaxMode = 0;
    int parallaxForceMask = 0;
    float parallaxMinZoomX = 1.f, parallaxMinZoomY = 1.f;
    float parallaxProgressX = 0.5f, parallaxProgressY = 0.5f;
    bool operator==(const WallpaperBackdropSnapshot &) const = default;
};

// One background layer surface per output. The theme floor is painted from the
// first frame; decoded wallpaper pixels arrive through the shared async texture
// cache, and a wallpaper change is handed over by a circular reveal measured
// from the surface centre (the boot reveal is the slow sweep, a live switch the
// short swap used by the Quick shell). `takeover` is the managed desktop path:
// the surface is held unmapped until the current wallpaper has settled so the
// first committed frame already matches what the host paints underneath.
class WallpaperSurface final : public Surface {
  public:
    WallpaperSurface(WaylandConnection &, RenderContext &, wl_output *targetOutput, std::string outputName,
                     const WallpaperConfig &, bool takeover = false);
    ~WallpaperSurface() override;
    bool initialize() override;
    wl_output *targetOutput() const { return output; }
    const std::string &outputName() const { return name; }
    void setOutputName(std::string value) { name = std::move(value); }
    void setConfig(const WallpaperConfig &);
    void setNextRevealOrigin(float x, float y);
    void clearNextRevealOrigin();
    void setParallaxTarget(int colIndex, int colCount, int workspaceIndex, int workspaceCount, bool immediate = false);
    std::pair<int, int> sourceSize() const;
    WallpaperBackdropSnapshot backdropSnapshot() const;
    std::function<void()> onSourceReady;
    std::function<void()> onBackdropUpdated;
    bool finished = false;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    std::string name;
    void onFrameCallbackDone() override;
};

// Per-output overview backdrop placed inside Niri's overview backdrop via
// `layer-rule { match namespace="^afloat-overview-backdrop$"; place-within-backdrop true; }`.
// Mirrors Quickshell's OverviewBackgroundWindow.qml: solid theme floor or
// GPU-blurred wallpaper (reusing AsyncTextureCache) with animated blur and tint.
class OverviewBackdropSurface final : public Surface {
  public:
    OverviewBackdropSurface(WaylandConnection &, RenderContext &, wl_output *targetOutput, std::string outputName,
                            const OverviewBackdropConfig &);
    ~OverviewBackdropSurface() override;
    bool initialize() override;
    wl_output *targetOutput() const { return output; }
    const std::string &outputName() const { return name; }
    void setOutputName(std::string value) { name = std::move(value); }
    void setConfig(const OverviewBackdropConfig &);
    bool finished = false;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    std::string name;
    void onFrameCallbackDone() override;
};
