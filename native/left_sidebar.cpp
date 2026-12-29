#include "left_sidebar.h"
#include "settings_page.h"
#include "sidebar_shell.h"

using namespace std;
using namespace sidebar;

struct LeftSidebar::Impl : SidebarDelegate {
    Controls &host;
    int pendingTargetRow = -1;

    // shell is created first, then pages referencing shell; declare shell before pages
    // and destroy pages before shell in ~Impl() so teardown order stays strict.
    unique_ptr<SidebarShell> shell;
    unique_ptr<SettingsPage> settingsPage;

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
        shell->reloadLayoutSettings();
    }

    ~Impl() override {
        settingsPage.reset();
        shell.reset();
    }

    // --- SidebarDelegate ---
    int pageCount() const override { return 1; }

    PageMeta pageMeta(int /*pageIdx*/) const override {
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

    vector<SubSectionDef> defaultSubSections(int pageIdx) const override {
        if (pageIdx == 0 && settingsPage)
            return settingsPage->defaultSubSections();
        return {};
    }

    float layoutRetainedPage(int pageIdx, Node &retainedHost, Renderer &r, float viewH, float scrollY,
                             string_view foldedQuery, bool &moving) override {
        if (pageIdx == 0 && settingsPage)
            return settingsPage->layoutAndDraw(retainedHost, r, viewH, scrollY, foldedQuery, moving);
        return 0.f;
    }

    void hideRetainedPages() override {
        if (settingsPage)
            settingsPage->hide();
    }

    vector<SearchHit> searchPage(int pageIdx, string_view foldedQuery) override {
        if (pageIdx == 0 && settingsPage)
            return settingsPage->searchHits(foldedQuery);
        return {};
    }

    void onJumpToHit(const SearchHit &hit) override {
        if (hit.pageIdx == 0 && settingsPage && hit.rowIndex >= 0)
            settingsPage->focusRow(hit.rowIndex);
    }

    void onSectionCollapsed(int pageIdx, string_view secKey) override {
        if (pageIdx == 0 && settingsPage)
            settingsPage->onSectionCollapsed(secKey);
    }

    void onOpen(int pageIdx) override {
        const int target = exchange(pendingTargetRow, -1);
        if (pageIdx == 0 && settingsPage)
            settingsPage->onOpen(target);
    }

    void onClose() override {
        if (settingsPage)
            settingsPage->onClose();
    }

    void onLookChanged(const SidebarColors &colors) override {
        if (settingsPage)
            settingsPage->onLookChanged(colors);
    }

    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH) override {
        if (shell->activePageIndex() == 0 && settingsPage)
            return settingsPage->handlePointer(e, contentX, topChromeH, viewH);
        return false;
    }

    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH) override {
        if (shell->activePageIndex() == 0 && settingsPage)
            return settingsPage->handleWheel(delta, sx, sy, contentX, topChromeH);
        return false;
    }

    bool handleKey(const KeyboardEvent &e) override {
        if (shell->activePageIndex() == 0 && settingsPage)
            return settingsPage->handleKey(e);
        return false;
    }

    void onPointerLeave() override {
        if (settingsPage)
            settingsPage->onPointerLeave();
    }

    bool hasInlineEditor() const override { return settingsPage && settingsPage->hasInlineEditor(); }
    bool hasDropdownOpen() const override { return settingsPage && settingsPage->hasDropdownOpen(); }
    void exitInlineEditor() override {
        if (settingsPage)
            settingsPage->exitInlineEditor();
    }
    void dismissDropdown() override {
        if (settingsPage)
            settingsPage->dismissDropdown();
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
    d->shell->refresh();
}

void LeftSidebar::setInsets(int top, int bottom) { d->shell->setInsets(top, bottom); }
void LeftSidebar::setKeyboardFocused(bool focused) { d->shell->setKeyboardFocused(focused); }
void LeftSidebar::yieldEditor() { d->shell->releaseEditor(); }
long long LeftSidebar::due() const { return d->shell->due(); }
void LeftSidebar::tick() { d->shell->tick(); }
void LeftSidebar::pointer(const PointerEvent &e) { d->shell->pointer(e); }
void LeftSidebar::keyboard(const KeyboardEvent &e) { d->shell->keyboard(e); }
