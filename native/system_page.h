#pragma once

#include "sidebar_shell.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sidebar {

// Specialized groups in the settings catalogue. The shell owns the scroll
// position and section headers; this provider owns drafts and their actions.
class SystemPage {
    struct Impl;
    std::unique_ptr<Impl> d;

  public:
    SystemPage(SidebarShell &shell, Controls &controls, int pageIndex);
    ~SystemPage();

    std::vector<SubSectionDef> defaultSubSections() const;
    std::string badge() const;

    float build(Node &body, Renderer &r, float viewH, std::string_view foldedQuery, float startY = 0.f);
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


    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH);
    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH);
    bool handleKey(const KeyboardEvent &e);
    void onPointerLeave();
};

} // namespace sidebar
