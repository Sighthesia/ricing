#pragma once
#include "controls.h"
#include "fullscreen_reveal.h"
#include "niri.h"
#include "panel.h"
#include "wallpaper.h"
#include <functional>

// Shared bar configuration, telemetry thread and single-instance device controls
// owned once per process and referenced by every per-output Bar surface.
class BarHost {
    long long nextSample = 0;

  public:
    BarSettings settings;
    StatusSource source{settings};
    Controls controls;
    Status latestStatus;
    std::string systemScheme;
    bool layoutMode = false;
    std::function<void()> onLayoutModeChanged;
    std::function<void(const std::string &instanceKey, int section, int index)> onMoveWidget;

    BarHost(WaylandConnection &, RenderContext &, AppIndex &, bool managed);
    void setLayoutMode(bool enabled);
    bool hasBluetooth() const;
    bool updateBluetooth(std::string_view);
    bool reconfigure(std::string_view body, bool &moved, bool &sectionsChanged, bool &visualChanged);
    bool applyStandalone(const BarSettings &next, bool &moved, bool &sectionsChanged, bool &visualChanged);
    bool tick();
    int timeoutMs() const;
    int topInset() const { return settings.bottom ? 0 : settings.height + settings.margin; }
    int bottomInset() const { return settings.bottom ? settings.height + settings.margin : 0; }
};

class BarScene;
class Bar final : public Surface {
    zwlr_layer_surface_v1 *role = nullptr;
    BarHost &host;
    wl_output *targetOutput_ = nullptr;
    std::string output_;
    bool hostPinned = false, panelPinned = false;
    bool exclusiveReleased = false, reclaimHold = false;
    bool shoulderOverlayLeft = false, shoulderOverlayRight = false;
    bool lastLeftSidebarOpen = false, lastRightSidebarOpen = false;
    struct RegionKey {
        uint32_t width = 0, height = 0;
        bool bottom = false, full = true, owned = false, applied = false;
        bool operator==(const RegionKey &) const = default;
    } inputRegion;
    std::function<void()> onOutput;
    std::function<WallpaperBackdropSnapshot()> wallpaperBackdrop_;

  public:
    FullscreenReveal reveal;

  private:
    std::unique_ptr<BarScene> scene;
    void applyGeometry();
    void onFrameCallbackDone() override;
    void syncInputRegion(bool force = false);
    void syncPinned();
    void handleCollapse(bool collapsed, const char *reason);
    void logReveal(const char *reason) const;

  public:
    static constexpr int kOuterGlowBleed = 40;
    static constexpr int kDefaultShoulderAllowance = 32;
    Bar(WaylandConnection &, RenderContext &, Niri &, AppIndex &, BarHost &, wl_output *targetOutput = nullptr,
        std::string outputName = {});
    int barHeight() const { return host.settings.height; }
    int maxShoulderRadius() const {
        return (!host.settings.floating && host.settings.cornerRadius > 0)
                   ? std::min(host.settings.cornerRadius, host.settings.height)
                   : 0;
    }
    int freeEdgeExtent() const { return kOuterGlowBleed + std::max(kDefaultShoulderAllowance, maxShoulderRadius()); }
    int outerGlowOffsetY() const { return host.settings.bottom ? freeEdgeExtent() : 0; }
    BarHost &sharedHost() { return host; }
    const BarHost &sharedHost() const { return host; }
    wl_output *targetOutput() const { return targetOutput_; }
    std::pair<int, int> outputExtent() const;
    bool reduceMotion() const;
    const std::string &outputName() const { return output_; }
    void setOutputName(std::string name);
    void setOutputChangedHandler(std::function<void()> cb) { onOutput = std::move(cb); }
    void setWallpaperBackdropProvider(std::function<WallpaperBackdropSnapshot()> cb) {
        wallpaperBackdrop_ = std::move(cb);
    }
    const std::function<WallpaperBackdropSnapshot()> &wallpaperBackdropProvider() const { return wallpaperBackdrop_; }
    void setFullscreenState(bool enabled, bool fullscreen, bool pinnedByHost);
    void setLocalOverlayState(bool panelOpen, bool coverActive);
    void setShoulderOverlayOcclusion(bool left, bool right);
    bool shoulderOverlayOccludedLeft() const { return shoulderOverlayLeft; }
    bool shoulderOverlayOccludedRight() const { return shoulderOverlayRight; }
    void setExclusiveReleased(bool released);
    bool standdownCleared() const { return reveal.progress <= 0.001f; }
    void onPointerEnter(float distance);
    void onPointerMove(float distance);
    void onPointerLeave();
    void onLayoutChanged(bool moved);
    bool revealed() const { return reveal.revealed; }
    void invalidate();
    void wakeRipple();
    void triggerClockRollover(clock_easter::Tier tier);
    ~Bar() override;
    bool initialize() override;
    void pointer(const PointerEvent &);
    void tick();
    int timeoutMs() const;
    bool toggle = false, presented = false, finished = false;
};
