#pragma once

#include "panel.h"
#include "render/core/color.h"
#include <memory>
#include <string>

struct WallpaperConfig {
    std::string path;
    std::string mode = "crop";
    bool light = false;
    bool reducedMotion = false;
    bool parallax = true;
    std::string parallaxVertical = "auto"; // "auto", "off", "on"
    int parallaxSpan = 4;                  // 2..8
    float parallaxZoom = 0.15f;            // 0..0.30
    // Theme floor fallbacks; a wallpaper palette replaces these with mSurface.
    Color floorDark = hex("#1c1b1f");
    Color floorLight = hex("#F2F0F5");
    bool operator==(const WallpaperConfig &) const = default;
};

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
    void setParallaxTarget(int colIndex, int workspaceIndex, bool immediate = false);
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
