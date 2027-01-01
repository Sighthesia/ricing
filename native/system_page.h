#pragma once

#include "sidebar_shell.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sidebar {

// Immediate-mode System Control Center page for LeftSidebar (page 2).
// Manages:
//   - "portals": xdg-desktop-portal routing (niri-portals.conf) & systemd user services
//   - "displays": Niri output mode/scale/transform/position/VRR with 10s rollback guard
//   - "input": Niri keyboard, touchpad, mouse & cursor settings (afloat-system.kdl)
//   - "layout": Niri gaps, center-focused-column, focus-ring & border settings
//   - "shortcuts": Parsed Niri keybindings (with conflict detection) & `niri validate`
class SystemPage {
    struct Impl;
    std::unique_ptr<Impl> d;

  public:
    SystemPage(SidebarShell &shell, Controls &controls, int pageIndex);
    ~SystemPage();

    std::vector<SubSectionDef> defaultSubSections() const;
    std::string badge() const;
    std::vector<BottomAction> bottomActions() const;

    float build(Node &body, Renderer &r, float viewH, std::string_view foldedQuery);
    void clearOverlayNodes();
    void onPrepareBegin(bool &moving, bool &needRebuild);
    void onAfterRebuild();
    void updateOverlays(float topChromeH, float viewH, bool &moving);
    void onSectionCollapsed(std::string_view secKey);
    bool hasDropdownOpen() const;
    void dismissDropdown();

    void onOpen();
    void onClose();
    void onLookChanged(const SidebarColors &colors);
    void onDataChanged();

    std::vector<SearchHit> searchHits(std::string_view foldedQuery) const;
    void focusSection(std::string_view sectionKey);

    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH);
    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH);
    bool handleKey(const KeyboardEvent &e);
    void onPointerLeave();
};

} // namespace sidebar
