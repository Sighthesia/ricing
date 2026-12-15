#pragma once
#include "controls.h"
#include "niri.h"
#include "panel.h"

class BarScene;
class Bar final : public Surface {
    zwlr_layer_surface_v1 *role = nullptr;
    BarSettings settings;
    StatusSource source{settings};

  public:
    Controls controls;

  private:
    std::unique_ptr<BarScene> scene;
    long long nextSample = 0;
    void applyGeometry();
    void onFrameCallbackDone() override;

  public:
    Bar(WaylandConnection &, RenderContext &, Niri &, AppIndex &, bool managed);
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
