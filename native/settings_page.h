#pragma once
#include "apps.h"
#include "sidebar_shell.h"
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sidebar {

// Retained-node Settings page pluggable into SidebarShell (LeftSidebar page "settings").
// Renders standard settings sub-categories as collapsible, drag-reorderable full-bleed
// sections synced with the navigation rail sub-menu, preserving retained row nodes
// (sliders, toggles, inline dropdowns, IME text inputs, theme cards, wallpaper preview,
// and crescent revert buttons).
class SettingsPage {
  public:
    std::function<void()> onOpenWallpaper;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;

  public:
    SettingsPage(SidebarShell &shell, Controls &controls, const AppIndex &apps, int pageIndex);
    ~SettingsPage();

    std::vector<SubSectionDef> defaultSubSections() const;
    float layoutAndDraw(Node &host, Renderer &r, float viewH, float scrollY, std::string_view foldedQuery,
                        bool &moving);
    void hide();
    void refresh();
    void onLookChanged(const SidebarColors &colors);
    void onOpen(int targetRow = -1);
    void onClose();
    void onSectionCollapsed(std::string_view secKey);
    void focusRow(int rowIndex);

    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH);
    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH);
    bool handleKey(const KeyboardEvent &e);
    void onPointerLeave();

    bool hasInlineEditor() const;
    bool hasDropdownOpen() const;
    void exitInlineEditor();
    void dismissDropdown();
};

} // namespace sidebar
