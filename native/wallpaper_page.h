#pragma once
#include "sidebar_shell.h"
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sidebar {

// Wallpaper browser: current preview, favorites and virtualized library.
class WallpaperPage {
    struct Impl;
    std::unique_ptr<Impl> d;

  public:
    WallpaperPage(SidebarShell &shell, Controls &controls, int pageIndex);
    ~WallpaperPage();
    std::function<void()> onOpenSettings;

    std::vector<SubSectionDef> defaultSubSections() const;
    std::vector<BottomAction> bottomActions() const;

    float layoutAndDraw(Node &host, Renderer &r, float viewH, float scrollY, std::string_view foldedQuery,
                        bool &moving);
    void hide();
    void refresh();
    void onLookChanged(const SidebarColors &colors);
    void onOpen();
    void onClose();
    void onSectionCollapsed(std::string_view secKey);
    bool hasDropdownOpen() const;
    void dismissDropdown();

    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH);
    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH);
    bool handleKey(const KeyboardEvent &e);
    void onPointerLeave();
};

} // namespace sidebar
