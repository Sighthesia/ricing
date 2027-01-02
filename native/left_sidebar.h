#pragma once
#include "controls.h"
#include <memory>
#include <string_view>

// Unified settings and wallpaper browser. The legacy "system" entry jumps
// directly to the display controls within settings.
class LeftSidebar final {
    struct Impl;
    std::unique_ptr<Impl> d;

  public:
    LeftSidebar(Controls &host, WaylandConnection &wayland, RenderContext &context, wl_output *target = nullptr);
    ~LeftSidebar();

    bool initialize();
    wl_surface *wlSurface() const;
    wl_output *targetOutput() const;
    bool isClosing() const;
    bool isFinished() const;
    bool isOpenPage(std::string_view page) const;
    std::string_view activePage() const;

    void open(std::string_view page = "settings", int targetRow = -1);
    void selectPage(std::string_view page);
    void focusSettingsRow(int targetRow);
    void hide();
    void refresh();
    void preferencesChanged();
    void wallpaperCatalogChanged();
    void systemControlChanged();
    void setInsets(int top, int bottom);
    void setKeyboardFocused(bool focused);
    void yieldEditor();
    long long due() const;
    void tick();
    void pointer(const PointerEvent &e);
    void keyboard(const KeyboardEvent &e);
};
