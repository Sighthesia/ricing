#pragma once
#include "controls.h"
#include "editor_feedback.h"
#include "launcher_motion.h"
#include "sidebar_search.h"
#include "style.h"
#include "ui_controls.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/input.h"
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace sidebar {

struct SRect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

inline constexpr float kSectionHeaderH = lazer::sectionHeaderH;
inline constexpr float kSectionX = 12.f;
inline constexpr float kSectionW = kContentW - 24.f; // 376px
inline constexpr float kSectionSurfaceX = 0.f;
inline constexpr float kSectionSurfaceW = kContentW;
inline constexpr float kSectionGap = lazer::sectionGap;
inline constexpr float kDefaultBodyInsetX = kSectionX + 10.f; // 22px
inline constexpr float kDefaultBodyW = kSectionW - 20.f;      // 356px

// NotificationCenterLogic.js staggerEase: 42ms lead-in, 42ms step per slot, 300ms OutCubic.
inline float staggerEase(float progress, int slot) {
    if (progress >= 1.f)
        return 1.f;
    if (progress <= 0.f)
        return 0.f;
    const int s = std::clamp(slot, 0, 6);
    const float start = 0.07f + float(s) * 0.07f;
    const float local = (progress - start) / 0.50f;
    if (local <= 0.f)
        return 0.f;
    if (local >= 1.f)
        return 1.f;
    const float inv = 1.f - local;
    return 1.f - inv * inv * inv;
}

struct PageMeta {
    std::string key;
    std::string title;
    std::string iconPath;
    bool allowUnclippedContent = false;
    bool retainedBody = false;
    bool immediateTail = false;
    float bodyInsetX = kDefaultBodyInsetX;
    float bodyW = kDefaultBodyW;
};

struct SubSectionDef {
    std::string key;
    std::string label;
    std::string iconPath;
};

struct BottomAction {
    std::string id;
    std::string iconPath;
    std::string label;
    bool active = false;
    bool busy = false;
    std::function<void()> onInvoke;
};

struct SectionState {
    bool expanded = true;
    lazer::Tween openT{};
    lazer::Tween chevronT{};
    lazer::Tween railActiveT{};
    lazer::Tween railExpandedT{};
    long long flashStart = 0;
    SectionState() {
        openT.jump(1.f);
        chevronT.jump(0.f);
        railActiveT.jump(0.f);
        railExpandedT.jump(1.f);
    }
};

struct SectionMetric {
    std::string key;
    bool expanded = true;
    float topY = 0.f;
    float bottomY = 0.f;
    float headerCenterY = 0.f;
};

struct SectionBuild {
    Node *sec = nullptr;
    Node *drawer = nullptr;
    Node *body = nullptr;
    std::string key;
    float topY = 0.f;
    float openFrac = 1.f;
    float savedOx = 0.f, savedOy = 0.f;
    bool expanded = true;
};

struct SidebarColors {
    lazer::Look look{};
    Color panelBg{}, sectionBg{}, cardBg{}, actionBg{}, actionHover{}, primaryHover{}, dividerCol{}, inkColor{},
        secondary{}, accent{}, selectedFill{}, notifRailBg{}, greenCol{}, amberCol{}, errorCol{};
    bool reduce = false;
};

struct ShellConfig {
    Edge edge = Edge::Right;
    std::string layerNamespace = "afloat-notification-center";
    float innerReserveW = 0.f;
    std::string railExpandedKey = "notificationCenterSidebarExpanded";
    std::string sectionLayoutKey = "sidebarSectionLayoutJson";
    std::string collapsedSectionsKey = "rightSidebarCollapsedSections";
    bool allowFlingOverflow = false;
    bool localSearch = false;
};

class SidebarShell;

class SidebarDelegate {
  public:
    virtual ~SidebarDelegate() = default;

    virtual int pageCount() const = 0;
    virtual PageMeta pageMeta(int pageIdx) const = 0;
    virtual std::vector<SubSectionDef> defaultSubSections(int pageIdx) const = 0;
    virtual std::string pageBadge(int /*pageIdx*/) const { return {}; }
    // Within a hybrid page the retained and immediate sections each keep their own order.
    virtual bool isTailSection(int, std::string_view) const { return false; }
    virtual bool isSectionOrderPersisted(int /*pageIdx*/) const { return true; }
    virtual bool isFilterSubMenu(int /*pageIdx*/) const { return false; }
    virtual std::set<std::string> filterActiveSubKeys(int /*pageIdx*/) const { return {}; }
    virtual bool onFilterSubClick(int /*pageIdx*/, std::string_view /*subKey*/) { return false; }
    virtual std::vector<BottomAction> bottomActions(int /*pageIdx*/) const { return {}; }

    // Immediate-mode page body builder (used when !pageMeta.retainedBody and not cross-page search).
    virtual float buildImmediatePage(int /*pageIdx*/, Node & /*body*/, Renderer & /*r*/, float /*viewH*/,
                                     std::string_view /*foldedQuery*/) {
        return 0.f;
    }

    // Retained-mode page layout/draw (used when pageMeta.retainedBody and not cross-page search).
    // Returns total scrollable content height and updates shell section metrics.
    virtual float layoutRetainedPage(int /*pageIdx*/, Node & /*host*/, Renderer & /*r*/, float /*viewH*/,
                                     float /*scrollY*/, std::string_view /*foldedQuery*/, bool & /*moving*/) {
        return 0.f;
    }
    virtual void hideRetainedPages() {}

    // Optional page overlays mounted on contentNode (e.g. RightSidebar fling layer + slide-in sub-drawer).
    virtual void buildOverlays(Node & /*contentNode*/, Renderer & /*r*/, float /*topChromeH*/, float /*viewH*/) {}
    virtual void updateOverlays(float /*topChromeH*/, float /*viewH*/, bool & /*moving*/) {}
    virtual void clearOverlayNodes() {}

    // Cross-page search & hit jump.
    virtual void onBeforeCrossPageSearch() {}
    virtual std::vector<SearchHit> searchPage(int /*pageIdx*/, std::string_view /*foldedQuery*/) { return {}; }
    virtual void onSearchQueryChanged(std::string_view /*foldedQuery*/) {}
    virtual void onJumpToHit(const SearchHit & /*hit*/) {}

    // Lifecycle & state hooks.
    virtual void onPageSwitched(int /*oldPage*/, int /*newPage*/) {}
    virtual void onSectionCollapsed(int /*pageIdx*/, std::string_view /*secKey*/) {}
    virtual void onOpen(int /*pageIdx*/) {}
    virtual void onClose() {}
    virtual void onLookChanged(const SidebarColors & /*colors*/) {}
    virtual void onPrepareBegin(bool & /*moving*/, bool & /*needRebuild*/) {}
    virtual void onAfterRebuild() {}

    // Page-specific input delegation (content area below top chrome, or legacy editors).
    virtual bool hitTestOverlay(float /*contentLocalX*/, float /*sy*/, float /*topChromeH*/) const { return false; }
    virtual bool handlePointer(const PointerEvent & /*e*/, float /*contentX*/, float /*topChromeH*/, float /*viewH*/) {
        return false;
    }
    virtual bool handleWheel(float /*delta*/, float /*sx*/, float /*sy*/, float /*contentX*/, float /*topChromeH*/) {
        return false;
    }
    virtual bool handleKey(const KeyboardEvent & /*e*/) { return false; }
    virtual void onPointerLeave() {}

    // Escape cascade & single-editor arbitration hooks.
    virtual bool hasInlineEditor() const { return false; }
    virtual bool hasDropdownOpen() const { return false; }
    virtual bool hasSubDrawerOrConfirmOpen() const { return false; }
    virtual void exitInlineEditor() {}
    virtual void dismissDropdown() {}
    virtual void closeSubDrawerOrConfirm() {}
    virtual void releaseLegacyEditor() {}

    // Extra timer ticks (e.g. Calendar rolling clock, staggered Clear-All).
    virtual long long extraDue() const { return 0; }
    virtual void extraTick() {}
};

// Shared mirrored left/right layer-shell sidebar container.
class SidebarShell final : public Surface {
    struct Impl;
    std::unique_ptr<Impl> d;

  public:
    enum class EditorOwner { None, TopSearch, DispatcherField, LegacyPageClient };

    SidebarShell(Controls &host, WaylandConnection &wayland, RenderContext &context, ShellConfig config,
                 SidebarDelegate &delegate, wl_output *target = nullptr);
    ~SidebarShell() override;

    bool initialize() override;
    void onFrameCallbackDone() override;
    wl_output *targetOutput() const;
    Edge edge() const;
    bool isClosing() const;
    bool isFinished() const;
    int activePageIndex() const;
    std::string_view activePageKey() const;
    bool isOpenPage(std::string_view key) const;
    int pageIndexOf(std::string_view key) const;

    void open(std::string_view pageKey);
    void selectPage(std::string_view pageKey);
    void selectPageIndex(int idx, bool clearSearch = false);
    void hide();
    void refresh();
    void markDirty();
    void setInsets(int top, int bottom);
    void setKeyboardFocused(bool focused);
    long long due() const;
    void tick();
    void pointer(const PointerEvent &e);
    void keyboard(const KeyboardEvent &e);

    // Search & scope state accessors.
    std::string_view foldedQuery() const;
    bool hasQuery() const;
    bool inCrossPageSearch() const;
    void clearSearch(bool keepFocus = false);
    void filterSettings(std::string_view query);
    void focusSearch();

    // Editor / IME arbitration for pages.
    InputDispatcher &dispatcher();
    EditorOwner editorOwner() const;
    void focusDispatcherField(Input *field);
    void claimLegacyEditor();
    void releaseEditor();
    void syncKeyboardMode();

    // Theme & layout accessors for pages.
    const SidebarColors &colors() const;
    Controls &controls();
    const Controls &controls() const;
    Node &rootNode();
    Node *contentNode() const;
    float topChromeHeight() const;
    int topInset() const;
    float scrollY() const;
    float scrollTargetY() const;
    float maxScrollY() const;
    void setScrollTarget(float y, bool instant = false);
    void setScrollFollowBottom(float bottomY, float viewH);
    float pointerX() const;
    float pointerY() const;
    void registerWave(Node *node, float x, float y);
    void registerSpinner(Node *node);
    void addSpinner(Node &parent, float x, float y, float size);
    void toggleRail();

    // Shared section order, collapse, metrics & drag-reorder APIs.
    const std::vector<std::string> &sectionOrder(int pageIdx) const;
    bool isSectionExpanded(int pageIdx, std::string_view key) const;
    bool isSectionUserCollapsed(int pageIdx, std::string_view key) const;
    float sectionOpenFrac(int pageIdx, std::string_view key) const;
    float sectionChevronFrac(int pageIdx, std::string_view key) const;
    long long sectionFlashStart(int pageIdx, std::string_view key) const;
    void clearSectionFlash(int pageIdx, std::string_view key);
    void setSectionExpanded(int pageIdx, std::string_view key, bool expanded, bool persist = true);
    void ensureSectionExpanded(int pageIdx, std::string_view key, bool flash = false);
    void setSectionSearchMatched(int pageIdx, std::string_view key, bool matched);
    void scrollToSection(std::string_view key, bool flash = true);
    void setSectionMetrics(std::vector<SectionMetric> metrics);
    bool isDraggingSection(int pageIdx, std::string_view key) const;
    void beginHeaderReorder(int pageIdx, std::string_view key, float startY);
    void cancelReorder();

    // Immediate-mode section builders (used by RightSidebar pages).
    SectionBuild beginSection(Node &parent, Renderer &r, float y, std::string_view key, std::string_view title,
                              std::string_view iconRel, std::string_view summary = {},
                              std::optional<Color> summaryCol = std::nullopt, bool summaryMono = false,
                              bool draggable = true, float &originX = dummyOrigin(), float &originY = dummyOrigin());
    float finishSection(SectionBuild &sb, float bodyContentH, float viewH,
                        const std::function<void(float cutY)> &pruneBodyHits = {},
                        float &originX = dummyOrigin(), float &originY = dummyOrigin());

    // Shared header helper for retained-mode section headers (used by SettingsPage).
    struct RetainedHeaderHandles {
        Box *surface = nullptr;
        Box *hoverOverlay = nullptr;
        Box *dragHighlight = nullptr;
        Image *icon = nullptr;
        Label *title = nullptr;
        Label *summary = nullptr;
        Node *chevWrap = nullptr;
        Image *chevron = nullptr;
        std::array<Box *, 6> gripDots{};
        lazer::Pulse jumpFlash{};
    };
    void mountRetainedSectionHeader(Node &secNode, Renderer &r, std::string_view iconRel, bool draggable,
                                    RetainedHeaderHandles &out);
    void syncRetainedSectionHeader(Renderer &r, RetainedHeaderHandles &h, std::string_view title,
                                   std::string_view summary, std::optional<Color> summaryCol, float openFrac,
                                   bool dragging, float hoverFrac, float chevronFrac, long long &flashStart,
                                   float totalSectionH, bool &moving, bool summaryMono = false);

    // Reload persisted order/collapse keys (e.g. if page sub-sections change).
    void reloadLayoutSettings();

    // Shared text drawing helpers for consistent typography.
    Label *drawLine(Node &parent, Renderer &r, std::string_view text, float x, float cy, float maxWidth,
                    float size = 13.f, FontWeight weight = FontWeight::Normal, bool dim = false,
                    std::optional<Color> customColor = std::nullopt) const;
    Label *drawMonoLine(Node &parent, Renderer &r, std::string_view text, float x, float cy, float maxWidth,
                        float size = 11.f, FontWeight weight = FontWeight::Normal, bool dim = false,
                        std::optional<Color> customColor = std::nullopt, bool rightAlign = false) const;

  private:
    static float &dummyOrigin() {
        static float v = 0.f;
        return v;
    }
};

} // namespace sidebar
