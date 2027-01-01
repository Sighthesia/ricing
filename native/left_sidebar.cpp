#include "left_sidebar.h"
#include "settings_page.h"
#include "sidebar_shell.h"
#include "system_page.h"
#include "wallpaper_page.h"

using namespace std;
using namespace sidebar;

struct LeftSidebar::Impl : SidebarDelegate {
    Controls &host;
    int pendingTargetRow = -1;

    // shell is created first, then pages referencing shell; declare shell before pages
    // and destroy pages before shell in ~Impl() so teardown order stays strict.
    unique_ptr<SidebarShell> shell;
    unique_ptr<SettingsPage> settingsPage;
    unique_ptr<WallpaperPage> wallpaperPage;
    unique_ptr<SystemPage> systemPage;

    Impl(Controls &h, WaylandConnection &wayland, RenderContext &context, wl_output *target) : host(h) {
        ShellConfig cfg{
            .edge = Edge::Left,
            .layerNamespace = "afloat-left-sidebar",
            .innerReserveW = 0.f,
            .railExpandedKey = "leftSidebarExpanded",
            .sectionLayoutKey = "leftSidebarSectionLayoutJson",
            .collapsedSectionsKey = "leftSidebarCollapsedSections",
            .allowFlingOverflow = false,
        };
        shell = make_unique<SidebarShell>(host, wayland, context, std::move(cfg), *this, target);
        settingsPage = make_unique<SettingsPage>(*shell, host, host.index, 0);
        wallpaperPage = make_unique<WallpaperPage>(*shell, host, 1);
        systemPage = make_unique<SystemPage>(*shell, host, 2);
        shell->reloadLayoutSettings();
    }

    ~Impl() override {
        systemPage.reset();
        wallpaperPage.reset();
        settingsPage.reset();
        shell.reset();
    }

    // --- SidebarDelegate ---
    int pageCount() const override { return 3; }

    PageMeta pageMeta(int pageIdx) const override {
        if (pageIdx == 1) {
            return {
                .key = "wallpaper",
                .title = "壁纸",
                .iconPath = "icons/wallpaper.svg",
                .allowUnclippedContent = false,
                .retainedBody = true,
                .bodyInsetX = kDefaultBodyInsetX,
                .bodyW = kDefaultBodyW,
            };
        }
        if (pageIdx == 2) {
            return {
                .key = "system",
                .title = "系统",
                .iconPath = "icons/niri.svg",
                .allowUnclippedContent = false,
                .retainedBody = false,
                .bodyInsetX = kDefaultBodyInsetX,
                .bodyW = kDefaultBodyW,
            };
        }
        return {
            .key = "settings",
            .title = "设置",
            .iconPath = "icons/settings.svg",
            .allowUnclippedContent = false,
            .retainedBody = true,
            .bodyInsetX = 8.f,
            .bodyW = kContentW - 16.f,
        };
    }

    std::string pageBadge(int pageIdx) const override {
        if (pageIdx == 1 && wallpaperPage)
            return wallpaperPage->badge();
        if (pageIdx == 2 && systemPage)
            return systemPage->badge();
        return {};
    }

    std::vector<BottomAction> bottomActions(int pageIdx) const override {
        if (pageIdx == 1 && wallpaperPage)
            return wallpaperPage->bottomActions();
        if (pageIdx == 2 && systemPage)
            return systemPage->bottomActions();
        return {};
    }

    vector<SubSectionDef> defaultSubSections(int pageIdx) const override {
        if (pageIdx == 0 && settingsPage)
            return settingsPage->defaultSubSections();
        if (pageIdx == 1 && wallpaperPage)
            return wallpaperPage->defaultSubSections();
        if (pageIdx == 2 && systemPage)
            return systemPage->defaultSubSections();
        return {};
    }

    float buildImmediatePage(int pageIdx, Node &body, Renderer &r, float viewH, string_view foldedQuery) override {
        if (pageIdx == 2 && systemPage)
            return systemPage->build(body, r, viewH, foldedQuery);
        return 0.f;
    }

    float layoutRetainedPage(int pageIdx, Node &retainedHost, Renderer &r, float viewH, float scrollY,
                             string_view foldedQuery, bool &moving) override {
        if (pageIdx == 0 && settingsPage) {
            if (wallpaperPage)
                wallpaperPage->hide();
            return settingsPage->layoutAndDraw(retainedHost, r, viewH, scrollY, foldedQuery, moving);
        }
        if (pageIdx == 1 && wallpaperPage) {
            if (settingsPage)
                settingsPage->hide();
            return wallpaperPage->layoutAndDraw(retainedHost, r, viewH, scrollY, foldedQuery, moving);
        }
        return 0.f;
    }

    void hideRetainedPages() override {
        if (settingsPage)
            settingsPage->hide();
        if (wallpaperPage)
            wallpaperPage->hide();
    }

    void clearOverlayNodes() override {
        if (systemPage)
            systemPage->clearOverlayNodes();
    }

    void onAfterRebuild() override {
        if (systemPage)
            systemPage->onAfterRebuild();
    }

    void updateOverlays(float topChromeH, float viewH, bool &moving) override {
        if (shell->activePageIndex() == 2 && systemPage)
            systemPage->updateOverlays(topChromeH, viewH, moving);
    }

    vector<SearchHit> searchPage(int pageIdx, string_view foldedQuery) override {
        if (pageIdx == 0 && settingsPage)
            return settingsPage->searchHits(foldedQuery);
        if (pageIdx == 1 && wallpaperPage)
            return wallpaperPage->searchHits(foldedQuery);
        if (pageIdx == 2 && systemPage)
            return systemPage->searchHits(foldedQuery);
        return {};
    }

    void onJumpToHit(const SearchHit &hit) override {
        if (hit.pageIdx == 0 && settingsPage && hit.rowIndex >= 0)
            settingsPage->focusRow(hit.rowIndex);
        else if (hit.pageIdx == 1 && wallpaperPage) {
            if (hit.sectionKey == "library" && !hit.itemKey.empty())
                wallpaperPage->focusWallpaperPath(hit.itemKey);
            else if (!hit.sectionKey.empty())
                shell->scrollToSection(hit.sectionKey, true);
        } else if (hit.pageIdx == 2 && systemPage && !hit.sectionKey.empty())
            systemPage->focusSection(hit.sectionKey);
    }

    void onPageSwitched(int oldPage, int newPage) override {
        if (oldPage == 0 && settingsPage)
            settingsPage->hide();
        if (oldPage == 1 && wallpaperPage)
            wallpaperPage->hide();
        if (oldPage == 2 && systemPage)
            systemPage->onClose();
        if (newPage == 0 && settingsPage)
            settingsPage->onOpen(-1);
        if (newPage == 1 && wallpaperPage)
            wallpaperPage->onOpen();
        if (newPage == 2 && systemPage)
            systemPage->onOpen();
    }

    void onSectionCollapsed(int pageIdx, string_view secKey) override {
        if (pageIdx == 0 && settingsPage)
            settingsPage->onSectionCollapsed(secKey);
        if (pageIdx == 1 && wallpaperPage)
            wallpaperPage->onSectionCollapsed(secKey);
        if (pageIdx == 2 && systemPage)
            systemPage->onSectionCollapsed(secKey);
    }

    void onPrepareBegin(bool &moving, bool &needRebuild) override {
        if (shell->activePageIndex() == 2 && systemPage)
            systemPage->onPrepareBegin(moving, needRebuild);
    }

    void onOpen(int pageIdx) override {
        const int target = exchange(pendingTargetRow, -1);
        if (pageIdx == 0 && settingsPage) {
            if (wallpaperPage)
                wallpaperPage->hide();
            settingsPage->onOpen(target);
        } else if (pageIdx == 1 && wallpaperPage) {
            if (settingsPage)
                settingsPage->hide();
            wallpaperPage->onOpen();
        } else if (pageIdx == 2 && systemPage) {
            if (settingsPage)
                settingsPage->hide();
            if (wallpaperPage)
                wallpaperPage->hide();
            systemPage->onOpen();
        }
    }

    void onClose() override {
        if (settingsPage)
            settingsPage->onClose();
        if (wallpaperPage)
            wallpaperPage->onClose();
        if (systemPage)
            systemPage->onClose();
    }

    void onLookChanged(const SidebarColors &colors) override {
        if (settingsPage)
            settingsPage->onLookChanged(colors);
        if (wallpaperPage)
            wallpaperPage->onLookChanged(colors);
        if (systemPage)
            systemPage->onLookChanged(colors);
    }

    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH) override {
        if (shell->activePageIndex() == 0 && settingsPage)
            return settingsPage->handlePointer(e, contentX, topChromeH, viewH);
        if (shell->activePageIndex() == 1 && wallpaperPage)
            return wallpaperPage->handlePointer(e, contentX, topChromeH, viewH);
        if (shell->activePageIndex() == 2 && systemPage)
            return systemPage->handlePointer(e, contentX, topChromeH, viewH);
        return false;
    }

    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH) override {
        if (shell->activePageIndex() == 0 && settingsPage)
            return settingsPage->handleWheel(delta, sx, sy, contentX, topChromeH);
        if (shell->activePageIndex() == 1 && wallpaperPage)
            return wallpaperPage->handleWheel(delta, sx, sy, contentX, topChromeH);
        if (shell->activePageIndex() == 2 && systemPage)
            return systemPage->handleWheel(delta, sx, sy, contentX, topChromeH);
        return false;
    }

    bool handleKey(const KeyboardEvent &e) override {
        if (shell->activePageIndex() == 0 && settingsPage)
            return settingsPage->handleKey(e);
        if (shell->activePageIndex() == 1 && wallpaperPage)
            return wallpaperPage->handleKey(e);
        if (shell->activePageIndex() == 2 && systemPage)
            return systemPage->handleKey(e);
        return false;
    }

    void onPointerLeave() override {
        if (settingsPage)
            settingsPage->onPointerLeave();
        if (wallpaperPage)
            wallpaperPage->onPointerLeave();
        if (systemPage)
            systemPage->onPointerLeave();
    }

    bool hasInlineEditor() const override {
        return shell->activePageIndex() == 0 && settingsPage && settingsPage->hasInlineEditor();
    }
    bool hasDropdownOpen() const override {
        if (shell->activePageIndex() == 0 && settingsPage)
            return settingsPage->hasDropdownOpen();
        if (shell->activePageIndex() == 1 && wallpaperPage)
            return wallpaperPage->hasDropdownOpen();
        if (shell->activePageIndex() == 2 && systemPage)
            return systemPage->hasDropdownOpen();
        return false;
    }
    void exitInlineEditor() override {
        if (settingsPage)
            settingsPage->exitInlineEditor();
    }
    void dismissDropdown() override {
        if (shell->activePageIndex() == 0 && settingsPage)
            settingsPage->dismissDropdown();
        else if (shell->activePageIndex() == 1 && wallpaperPage)
            wallpaperPage->dismissDropdown();
        else if (shell->activePageIndex() == 2 && systemPage)
            systemPage->dismissDropdown();
    }
};

LeftSidebar::LeftSidebar(Controls &host, WaylandConnection &wayland, RenderContext &context, wl_output *target)
    : d(make_unique<Impl>(host, wayland, context, target)) {}
LeftSidebar::~LeftSidebar() = default;

bool LeftSidebar::initialize() { return d->shell->initialize(); }
wl_surface *LeftSidebar::wlSurface() const { return d->shell->wlSurface(); }
wl_output *LeftSidebar::targetOutput() const { return d->shell->targetOutput(); }
bool LeftSidebar::isClosing() const { return d->shell->isClosing(); }
bool LeftSidebar::isFinished() const { return d->shell->isFinished(); }
bool LeftSidebar::isOpenPage(string_view page) const { return d->shell->isOpenPage(page); }
string_view LeftSidebar::activePage() const { return d->shell->activePageKey(); }

void LeftSidebar::open(string_view page, int targetRow) {
    d->pendingTargetRow = targetRow;
    d->shell->open(page);
}

void LeftSidebar::selectPage(string_view page) { d->shell->selectPage(page); }

void LeftSidebar::focusSettingsRow(int targetRow) {
    if (d->shell->isClosing()) {
        open("settings", targetRow);
        return;
    }
    if (d->shell->activePageIndex() != 0)
        d->shell->selectPage("settings");
    if (d->settingsPage && targetRow >= 0)
        d->settingsPage->focusRow(targetRow);
}

void LeftSidebar::hide() { d->shell->hide(); }
void LeftSidebar::refresh() { d->shell->refresh(); }

void LeftSidebar::preferencesChanged() {
    if (d->settingsPage)
        d->settingsPage->refresh();
    if (d->wallpaperPage)
        d->wallpaperPage->refresh();
    d->shell->refresh();
}

void LeftSidebar::wallpaperCatalogChanged() {
    if (d->wallpaperPage)
        d->wallpaperPage->refresh();
    d->shell->refresh();
}

void LeftSidebar::systemControlChanged() {
    if (d->systemPage)
        d->systemPage->onDataChanged();
    d->shell->refresh();
}

void LeftSidebar::setInsets(int top, int bottom) { d->shell->setInsets(top, bottom); }
void LeftSidebar::setKeyboardFocused(bool focused) { d->shell->setKeyboardFocused(focused); }
void LeftSidebar::yieldEditor() { d->shell->releaseEditor(); }
long long LeftSidebar::due() const { return d->shell->due(); }
void LeftSidebar::tick() { d->shell->tick(); }
void LeftSidebar::pointer(const PointerEvent &e) { d->shell->pointer(e); }
void LeftSidebar::keyboard(const KeyboardEvent &e) { d->shell->keyboard(e); }
