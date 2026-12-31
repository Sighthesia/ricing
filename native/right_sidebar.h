#pragma once
#include "controls.h"
#include <memory>
#include <string_view>

// Right-aligned multi-page system sidebar built on the shared SidebarShell.
// Hosts 6 pages (notifications, audio, network, bluetooth, battery, calendar)
// with unified top cross-page search + selectable scope strip, collapsible
// rail (170px <-> 70px), collapsible/reorderable sections, fling layer, and
// horizontal slide-in sub-drawers.
class RightSidebar final {
    struct Impl;
    std::unique_ptr<Impl> d;

  public:
    RightSidebar(Controls &host, WaylandConnection &wayland, RenderContext &context, wl_output *target = nullptr);
    ~RightSidebar();

    bool initialize();
    wl_surface *wlSurface() const;
    wl_output *targetOutput() const;
    bool isClosing() const;
    bool isFinished() const;
    bool isOpenPage(std::string_view page) const;
    std::string_view activePage() const;

    void open(std::string_view page);
    void selectPage(std::string_view page);
    void hide();
    void refresh();
    void triggerClockRollover(clock_easter::Tier tier);
    void setInsets(int top, int bottom);
    void setKeyboardFocused(bool focused);
    void yieldEditor();
    long long due() const;
    void tick();
    void pointer(const PointerEvent &e);
    void keyboard(const KeyboardEvent &e);
};
