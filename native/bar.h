#pragma once
#include "controls.h"
#include "fullscreen_reveal.h"
#include "niri.h"
#include "panel.h"
#include <functional>

class BarScene;
class Bar final : public Surface {
    zwlr_layer_surface_v1 *role = nullptr;
    BarSettings settings;
    StatusSource source{settings};
    std::string output_;
    bool hostPinned = false, panelPinned = false;
    struct RegionKey {
        uint32_t width = 0, height = 0;
        bool bottom = false, full = true, owned = false, applied = false;
        bool operator==(const RegionKey &) const = default;
    } inputRegion;
    std::function<void()> onOutput;

  public:
    Controls controls;
    FullscreenReveal reveal;

  private:
    std::unique_ptr<BarScene> scene;
    long long nextSample = 0;
    void applyGeometry();
    void onFrameCallbackDone() override;
    void syncInputRegion(bool force = false);
    void syncPinned();
    void handleCollapse(bool collapsed, const char *reason);
    void logReveal(const char *reason) const;

  public:
    Bar(WaylandConnection &, RenderContext &, Niri &, AppIndex &, bool managed);
    bool reduceMotion() const;
    const std::string &outputName() const { return output_; }
    void setOutputChangedHandler(std::function<void()> cb) { onOutput = std::move(cb); }
    void setFullscreenState(bool enabled, bool fullscreen, bool pinnedByHost);
    void setLocalOverlayState(bool panelOpen, bool coverActive);
    void onPointerEnter(float distance);
    void onPointerMove(float distance);
    void onPointerLeave();
    bool revealed() const { return reveal.revealed; }
    bool hasBluetooth() const;
    bool updateBluetooth(std::string_view);
    bool reconfigure(std::string_view);
    void invalidate();
    ~Bar() override;
    bool initialize() override;
    void pointer(const PointerEvent &);
    void tick();
    int timeoutMs() const;
    int topInset() const { return settings.bottom ? 0 : settings.height + settings.margin; }
    int bottomInset() const { return settings.bottom ? settings.height + settings.margin : 0; }
    bool toggle = false, presented = false, finished = false;
};
