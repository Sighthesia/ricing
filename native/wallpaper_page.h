#pragma once
#include "sidebar_shell.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sidebar {

// Retained-node, virtualized Wallpaper selector & switcher page for LeftSidebar.
// Hosts three collapsible, drag-reorderable sections synced with the left rail:
//   - "switcher": current wallpaper hero preview, prev/random/next bar, file/dir
//     pickers, canonical display-mode & auto-cycle dropdowns, and cycle order.
//   - "favorites": 2-column thumbnail grid of starred wallpapers.
//   - "library": directory toolbar (sort dropdown, recursive toggle, orientation
//     segmented bar, refresh) and virtualized 2-column thumbnail grid.
class WallpaperPage {
    struct Impl;
    std::unique_ptr<Impl> d;

  public:
    WallpaperPage(SidebarShell &shell, Controls &controls, int pageIndex);
    ~WallpaperPage();

    std::vector<SubSectionDef> defaultSubSections() const;
    std::string badge() const;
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
    void focusWallpaperPath(std::string_view path);
    std::vector<SearchHit> searchHits(std::string_view foldedQuery) const;

    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH);
    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH);
    bool handleKey(const KeyboardEvent &e);
    void onPointerLeave();
};

} // namespace sidebar
