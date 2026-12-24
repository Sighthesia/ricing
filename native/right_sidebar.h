#pragma once
#include "controls.h"
#include <string_view>

// Right-aligned mirrored two-layer system sidebar (Quick NotificationCenterOverlay
// + NotificationCenterPanel + SystemSidebar{Audio,Network,Bluetooth,Battery,Calendar}).
// Hosts 6 pages under pinned chrome with collapsible right rail (170px <-> 70px),
// dual-speed TrailIndicator, 600ms stagger wave on page switches, and mirrored
// OutQuint/InQuad two-layer slide reveal from the right screen edge.
class RightSidebar final : public Surface {
    struct Impl;
    std::unique_ptr<Impl> d;

  public:
    RightSidebar(Controls &host, WaylandConnection &wayland, RenderContext &context, wl_output *target = nullptr);
    ~RightSidebar() override;

    bool initialize() override;
    void onFrameCallbackDone() override;
    wl_output *targetOutput() const;
    bool isClosing() const;
    bool isFinished() const;
    bool isOpenPage(std::string_view page) const;
    std::string_view activePage() const;

    void open(std::string_view page);
    void selectPage(std::string_view page);
    void hide();
    void refresh();
    long long due() const;
    void tick();
    void pointer(const PointerEvent &e);
    void keyboard(const KeyboardEvent &e);
};
