#include "left_sidebar.h"
#include "settings_page.h"
#include "sidebar_shell.h"
#include "system_page.h"
#include "wallpaper_page.h"

#include <sstream>

using namespace std;
using namespace sidebar;

struct LeftSidebar::Impl : SidebarDelegate {
    Controls &host;
    int pendingTargetRow = -1;
    float standardHeight = 0.f;
    bool systemGesture = false;
    bool systemEntry = false;
    string pendingSection;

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
            .localSearch = true,
        };
        shell = make_unique<SidebarShell>(host, wayland, context, std::move(cfg), *this, target);
        settingsPage = make_unique<SettingsPage>(*shell, host, host.index, 0);
        wallpaperPage = make_unique<WallpaperPage>(*shell, host, 1);
        systemPage = make_unique<SystemPage>(*shell, host, 0);
        settingsPage->onOpenWallpaper = [this] { shell->selectPageIndex(1, true); };
        wallpaperPage->onOpenSettings = [this] { openSection("wallpaper"); };
        shell->reloadLayoutSettings();
    }

    ~Impl() override {
        systemPage.reset();
        wallpaperPage.reset();
        settingsPage.reset();
        shell.reset();
    }

    void openSection(string_view key) {
        if (shell->activePageIndex() != 0)
            shell->selectPageIndex(0, true);
        else if (shell->hasQuery())
            shell->clearSearch();
        pendingSection = key;
        shell->ensureSectionExpanded(0, key, true);
        shell->markDirty();
    }

    // The gallery is a content browser, not a second settings provider.
    int pageCount() const override { return 2; }

    PageMeta pageMeta(int pageIdx) const override {
        const bool gallery = pageIdx == 1;
        return {.key = gallery ? "wallpaper" : "settings",
                .title = gallery ? "壁纸库" : "设置",
                .iconPath = gallery ? "icons/wallpaper.svg" : "icons/settings.svg",
                .retainedBody = true,
                .immediateTail = !gallery,
                .bodyInsetX = 8.f,
                .bodyW = kContentW - 16.f};
    }

    string pageBadge(int pageIdx) const override {
        return pageIdx == 0 && systemPage ? systemPage->badge() : string{};
    }

    vector<BottomAction> bottomActions(int pageIdx) const override {
        if (pageIdx == 1)
            return wallpaperPage ? wallpaperPage->bottomActions() : vector<BottomAction>{};
        if (!shell)
            return {};
        istringstream words{string(shell->foldedQuery())};
        bool modified = false;
        string rest;
        for (string term; words >> term;) {
            if (term == "@modified")
                modified = true;
            else {
                if (!rest.empty())
                    rest += ' ';
                rest += term;
            }
        }
        return {{"modified", "icons/check.svg", "已修改", modified, false, [this, modified, rest] {
            shell->filterSettings(modified ? rest : rest.empty() ? "@modified" : "@modified " + rest);
        }}};
    }

    bool isTailSection(int page, string_view key) const override {
        if (page != 0 || !systemPage)
            return false;
        for (const auto &sec : systemPage->defaultSubSections())
            if (sec.key == key)
                return true;
        return false;
    }

    vector<SubSectionDef> defaultSubSections(int pageIdx) const override {
        if (pageIdx == 1 && wallpaperPage)
            return wallpaperPage->defaultSubSections();
        if (pageIdx != 0 || !settingsPage || !systemPage)
            return {};
        auto sections = settingsPage->defaultSubSections();
        auto system = systemPage->defaultSubSections();
        sections.insert(sections.end(), system.begin(), system.end());
        return sections;
    }

    float buildImmediatePage(int pageIdx, Node &body, Renderer &r, float viewH, string_view q) override {
        if (pageIdx != 0)
            return 0.f;
        const float end = systemPage->build(body, r, viewH, q, standardHeight);
        if (end <= 0.f && standardHeight <= 0.f && !q.empty()) {
            shell->drawLine(body, r, q == "@modified" ? "没有已修改的设置" : "无匹配设置",
                            16.f, 32.f, kContentW - 32.f, 14.f, FontWeight::Normal, true);
        }
        return max(standardHeight, end);
    }

    float layoutRetainedPage(int pageIdx, Node &retainedHost, Renderer &r, float viewH, float scrollY,
                             string_view foldedQuery, bool &moving) override {
        if (pageIdx == 1)
            return wallpaperPage->layoutAndDraw(retainedHost, r, viewH, scrollY, foldedQuery, moving);
        standardHeight = settingsPage->layoutAndDraw(retainedHost, r, viewH, scrollY, foldedQuery, moving);
        return standardHeight;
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
        if (shell->activePageIndex() != 0)
            return;
        systemPage->onAfterRebuild();
        if (!pendingSection.empty())
            shell->scrollToSection(exchange(pendingSection, {}), true);
    }

    void updateOverlays(float topChromeH, float viewH, bool &moving) override {
        if (shell->activePageIndex() == 0)
            systemPage->updateOverlays(topChromeH, viewH, moving);
    }

    void onSearchQueryChanged(string_view) override {
        if (systemPage)
            systemPage->dismissDropdown();
    }

    void onPageSwitched(int oldPage, int newPage) override {
        systemEntry = false;
        pendingSection.clear();
        if (oldPage == 0) {
            settingsPage->hide();
            systemPage->dismissDropdown();
            systemPage->onPointerLeave();
        } else {
            wallpaperPage->hide();
        }
        onOpen(newPage);
    }

    void onSectionCollapsed(int pageIdx, string_view secKey) override {
        if (pageIdx == 1)
            wallpaperPage->onSectionCollapsed(secKey);
        else {
            settingsPage->onSectionCollapsed(secKey);
            systemPage->onSectionCollapsed(secKey);
        }
    }

    void onPrepareBegin(bool &moving, bool &needRebuild) override {
        if (shell->activePageIndex() == 0)
            systemPage->onPrepareBegin(moving, needRebuild);
    }

    void onOpen(int pageIdx) override {
        systemGesture = false;
        const int target = exchange(pendingTargetRow, -1);
        if (pageIdx == 1) {
            settingsPage->hide();
            wallpaperPage->onOpen();
        } else {
            wallpaperPage->hide();
            settingsPage->onOpen(target);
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
        if (shell->activePageIndex() == 1)
            return wallpaperPage->handlePointer(e, contentX, topChromeH, viewH);
        using P = PointerEvent::Type;
        if (e.type == P::Button && e.pressed) {
            systemGesture = e.sy >= topChromeH + standardHeight - shell->scrollY();
            if (systemGesture) {
                settingsPage->dismissDropdown();
                if (settingsPage->hasInlineEditor())
                    settingsPage->exitInlineEditor();
            } else {
                systemPage->dismissDropdown();
            }
        }
        if (e.type == P::Button) {
            if (systemGesture)
                return systemPage->handlePointer(e, contentX, topChromeH, viewH);
            return settingsPage->handlePointer(e, contentX, topChromeH, viewH);
        }
        const bool handled = settingsPage->handlePointer(e, contentX, topChromeH, viewH);
        return systemPage->handlePointer(e, contentX, topChromeH, viewH) || handled;
    }

    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH) override {
        if (shell->activePageIndex() == 1)
            return wallpaperPage->handleWheel(delta, sx, sy, contentX, topChromeH);
        return systemPage->handleWheel(delta, sx, sy, contentX, topChromeH) ||
               settingsPage->handleWheel(delta, sx, sy, contentX, topChromeH);
    }

    bool handleKey(const KeyboardEvent &e) override {
        if (shell->activePageIndex() == 1)
            return wallpaperPage->handleKey(e);
        if (systemPage->hasDropdownOpen())
            return systemPage->handleKey(e);
        return settingsPage->handleKey(e);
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
        return shell->activePageIndex() == 1 ? wallpaperPage->hasDropdownOpen()
                                             : settingsPage->hasDropdownOpen() || systemPage->hasDropdownOpen();
    }
    void exitInlineEditor() override { settingsPage->exitInlineEditor(); }
    void dismissDropdown() override {
        if (shell->activePageIndex() == 1)
            wallpaperPage->dismissDropdown();
        else {
            settingsPage->dismissDropdown();
            systemPage->dismissDropdown();
        }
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
bool LeftSidebar::isOpenPage(string_view page) const {
    if (page == "system")
        return d->systemEntry && d->shell->isOpenPage("settings");
    return d->shell->isOpenPage(page);
}
string_view LeftSidebar::activePage() const { return d->shell->activePageKey(); }

void LeftSidebar::open(string_view page, int targetRow) {
    d->pendingTargetRow = targetRow;
    d->systemEntry = page == "system";
    d->pendingSection.clear();
    d->shell->open(d->systemEntry ? "settings" : page);
    if (d->systemEntry)
        d->openSection("displays");
}

void LeftSidebar::selectPage(string_view page) {
    if (isClosing()) {
        open(page, -1);
        return;
    }
    if (page == "system")
        d->openSection("displays");
    else
        d->shell->selectPage(page);
    d->systemEntry = page == "system";
}

void LeftSidebar::focusSettingsRow(int targetRow) {
    d->systemEntry = false;
    if (d->shell->hasQuery())
        d->shell->clearSearch();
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
