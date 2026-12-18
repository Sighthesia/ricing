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
    // Theme floor fallbacks; a wallpaper palette replaces these with mSurface.
    Color floorDark = hex("#1c1b1f");
    Color floorLight = hex("#F2F0F5");
    bool operator==(const WallpaperConfig &) const = default;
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
    bool finished = false;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    std::string name;
    void onFrameCallbackDone() override;
};
