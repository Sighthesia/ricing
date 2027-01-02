#include "sidebar_shell.h"
#include "config_snapshot.h"
#include "config_store.h"
#include "screen_corners.h"
#include "core/ui_phase.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace std;
using namespace lazer;

namespace sidebar {
namespace {

struct ShellAction {
    enum Type {
        None,
        Close,
        ToggleRail,
        NavPage,
        RailSubItem,
        BottomSlot,
        SectionHeader,
        SearchGroupToggle,
        SearchGroupGoto,
        SearchHitCard,
    } type = None;
    int id = 0;
    int sub = 0;
    string key;
    bool operator==(const ShellAction &) const = default;
};

struct ShellRegion {
    SRect rect{};
    ShellAction action{};
    Box *hover = nullptr;
    Node *overlay = nullptr;
    float radius = 0.f;
    enum Layer { Rail, Body } layer = Body;
    Tween level{};
    Pulse pulse{};
    Node *pressNode = nullptr;
    Tween pressT{};
};

struct WaveSlot {
    Node *node = nullptr;
    float baseX = 0.f;
    float baseY = 0.f;
    int slot = 0;
};

struct ScopeChipNode {
    Box *hoverBg = nullptr;
    Label *title = nullptr;
    Label *count = nullptr;
    Pulse flash{};
    Tween hoverT{}, pressT{}, dimT{};
    float x = 0.f, w = 0.f;
    int pageIdx = -1; // -1 = All
};

struct AnimatedBottomSlot {
    BottomAction meta;
    Tween slotT{};
    int order = 0;
};

} // namespace

struct SidebarShell::Impl {
    SidebarShell &self;
    Controls &host;
    ShellConfig cfg;
    SidebarDelegate &delegate;
    wl_output *output = nullptr;
    zwlr_layer_surface_v1 *role = nullptr;

    InputDispatcher dispatch;
    Node root;
    Node *contentNode = nullptr;
    Box *panelBgBox = nullptr;
    Node *scrollClip = nullptr;
    Node *immediateBody = nullptr;
    Node *retainedHost = nullptr;
    Node *railNode = nullptr;
    Box *railBgBox = nullptr;
    Node *railDynamic = nullptr;
    Box *railMark = nullptr;
    CornerWedgeNode *screenCornerTop = nullptr;
    CornerWedgeNode *screenCornerBottom = nullptr;

    // Persistent top search + selectable scope strip (never destroyed on rebuild).
    Node *topChrome = nullptr;
    Box *searchBand = nullptr;
    Input *searchInput = nullptr;
    EditorFeedback searchCaret{};
    Image *magnifier = nullptr;
    Box *clearBg = nullptr;
    Image *clearIcon = nullptr;
    Tween clearHover{}, clearPressed{};
    Box *scopeBand = nullptr;
    Box *scopeDivider = nullptr;
    Box *scopeMark = nullptr;
    vector<ScopeChipNode> scopeChips;
    launcher::Trail scopeTrail{};
    Tween scopeReveal{};
    bool topChromeMounted = false;
    bool iconsMounted = false;

    SidebarColors col{};
    vector<ShellRegion> regions;
    vector<WaveSlot> waveSlots;
    vector<Node *> spinNodes;
    long long spinStart = 0;
    optional<ShellAction> pressed, flash;
    long long flashStart = 0;

    // Navigation & section layout state.
    int pageIdx = 0;
    int pageSlideSign = 1;
    bool railExpanded = true;
    vector<vector<string>> sectionOrders;
    vector<CollapseStore> collapseStores;
    vector<map<string, SectionState>> sectionStates;
    vector<SectionMetric> sectionMetrics;
    vector<SectionMetric> tailMetrics;
    float retainedHeight = 0.f, tailHeight = 0.f;
    float railPitch = kRailSubRowH;
    float railScroll = 0.f, railOverflow = 0.f;
    string pendingJump;

    SearchScope initialScope() const {
        return cfg.localSearch ? SearchScope{false, pageIdx} : defaultSearchScope(delegate.pageCount(), pageIdx);
    }
    set<string> activeSubKeys;
    set<string> expandedSubKeys;
    bool railSubSnap = true;
    string jumpedSectionKey;
    bool jumpedSeen = false;
    long long jumpedStartUs = 0;

    // Drag-to-reorder state.
    struct ReorderDrag {
        bool active = false;
        bool fromRail = false;
        bool dragging = false;
        int page = 0;
        string key;
        float startY = 0.f;
        float subColTopY = 0.f;
    } reorder;

    // Search & scope state.
    SearchScope scope{true, 0};
    string rawQuery;
    string foldedQ;
    bool searchCacheDirty = true;
    vector<vector<SearchHit>> cachedHitsByPage;
    vector<SearchHit> flatCrossHits;
    int crossHighlight = -1;
    set<int> collapsedSearchGroups;
    int downScopeChip = -2;
    bool downClearSearch = false;
    bool editingSearchPointer = false;

    // Editor & keyboard focus state.
    EditorOwner editorOwner = EditorOwner::None;
    Input *activeFieldInput = nullptr;
    bool keyboardFocused = false;
    bool keyboardExclusive = false;

    // Contextual bottom rail slots.
    map<string, AnimatedBottomSlot> bottomSlots;
    int bottomOrderCounter = 0;

    // Motion & scroll state.
    Tween reveal{}, railW{}, waveT{};
    LazerScroll scrollT{};
    Tween vpBoxTopT{}, vpBoxBotT{}, vpBoxAlphaT{};
    vector<Tween> railSubT;
    launcher::Trail railTrail{};
    float maxScroll = 0.f;
    float followBottom = 0.f;
    bool hasFollowBottom = false;
    float px = -1.f, py = -1.f;
    uint32_t lastWheel = 0;
    int lastWheelDetent = 0;
    InputBounds lastInputBounds{};
    int insetTop = 48, insetBottom = 0;
    bool closing = false, finished = false, dirty = true, moving = false;
    int waveSlotCounter = 0;

    Impl(SidebarShell &s, Controls &h, ShellConfig c, SidebarDelegate &del, wl_output *out)
        : self(s), host(h), cfg(std::move(c)), delegate(del), output(out) {
        const int n = max(1, delegate.pageCount());
        sectionOrders.resize(size_t(n));
        collapseStores.resize(size_t(n));
        sectionStates.resize(size_t(n));
        railSubT.resize(size_t(n));
        cachedHitsByPage.resize(size_t(n));
        loadSettings();
        scope = initialScope();
        railW.jump(railExpanded ? kRailExpandedW : kRailCollapsedW);
        waveT.jump(1.f);
        scopeReveal.jump(0.f);
        for (int i = 0; i < n; ++i)
            railSubT[size_t(i)].jump(i == pageIdx ? 1.f : 0.f);

        // Persistent scene skeleton: root -> contentNode (z=1), railNode (z=2).
        contentNode = child<Node>(root);
        contentNode->setZIndex(1);
        contentNode->setClipChildren(!cfg.allowFlingOverflow);
        panelBgBox = box(*contentNode, hex("#1B1922"));
        panelBgBox->setZIndex(0);

        scrollClip = child<Node>(*contentNode);
        scrollClip->setZIndex(1);
        scrollClip->setClipChildren(true);
        immediateBody = child<Node>(*scrollClip);
        retainedHost = child<Node>(*scrollClip);
        retainedHost->setVisible(false);

        topChrome = child<Node>(*contentNode);
        topChrome->setZIndex(4);
        searchBand = box(*topChrome, lazer::railInk, 0.f);
        searchInput = child<Input>(*searchBand);
        searchInput->setControlHeight(40);
        searchInput->setFontSize(13);
        searchInput->setFrameVisible(false);
        searchInput->setClearButtonEnabled(false);
        searchCaret.mount(*searchInput, *searchBand, Look{});
        clearBg = box(*searchBand, hex("#FFFFFF18"), 12.f);
        clearBg->setVisible(false);

        searchInput->setOnChange([this](const string &text) { onSearchTextChanged(text); });

        scopeBand = box(*topChrome, lazer::railInk, 0.f);
        scopeBand->setClipChildren(true);
        scopeBand->setVisible(false);
        scopeDivider = box(*scopeBand, rgba(1.f, 1.f, 1.f, 0.1f), 0.f);
        scopeMark = box(*scopeBand, lazer::accent, 1.f);
        scopeMark->setZIndex(3);
        scopeTrail.pulse.mount(*scopeBand, Look{}, 1.f, true);
        rebuildScopeChipNodes();

        railNode = child<Node>(root);
        railNode->setZIndex(2);
        railNode->setClipChildren(true);
        railBgBox = box(*railNode, lazer::railInk, 0.f);
        railDynamic = child<Node>(*railNode);
        screenCornerTop = child<CornerWedgeNode>(root);
        screenCornerTop->setZIndex(100);
        screenCornerTop->setHitTestVisible(false);
        screenCornerTop->setVisible(false);
        screenCornerBottom = child<CornerWedgeNode>(root);
        screenCornerBottom->setZIndex(100);
        screenCornerBottom->setHitTestVisible(false);
        screenCornerBottom->setVisible(false);
        topChromeMounted = true;
    }

    void syncScreenCorners(float W, float H) {
        if (!screenCornerTop || !screenCornerBottom || W <= 0.f || H <= 0.f)
            return;
        const bool onLeft = cfg.edge == Edge::Left;
        const float effR = host.config.cornerRadius > 0
                               ? min(float(host.config.cornerRadius), min(W, H) * 0.5f)
                               : 0.f;
        const float boxSize = ceilf(effR);
        const float wx = onLeft ? 0.f : max(0.f, W - boxSize);
        if (effR > 0.f && insetTop == 0) {
            place(*screenCornerTop, wx, 0.f, boxSize, boxSize);
            screenCornerTop->setParams(effR, onLeft, true, hex("#000000"));
        } else {
            screenCornerTop->setParams(0.f, onLeft, true, hex("#000000"));
        }
        if (effR > 0.f && insetBottom == 0) {
            place(*screenCornerBottom, wx, max(0.f, H - boxSize), boxSize, boxSize);
            screenCornerBottom->setParams(effR, onLeft, false, hex("#000000"));
        } else {
            screenCornerBottom->setParams(0.f, onLeft, false, hex("#000000"));
        }
    }

    void rebuildScopeChipNodes() {
        for (auto &c : scopeChips) {
            if (c.hoverBg) scopeBand->removeChild(c.hoverBg);
            if (c.title) scopeBand->removeChild(c.title);
            if (c.count) scopeBand->removeChild(c.count);
            if (c.flash.bleed) scopeBand->removeChild(c.flash.bleed);
            if (c.flash.wash) scopeBand->removeChild(c.flash.wash);
        }
        scopeChips.clear();
        const int n = delegate.pageCount();
        if (cfg.localSearch || n < 2)
            return;
        scopeChips.resize(size_t(n + 1));
        for (int idx = 0; idx <= n; ++idx) {
            auto &c = scopeChips[size_t(idx)];
            c.pageIdx = idx - 1; // -1 = All, 0..n-1 = pages
            c.hoverBg = box(*scopeBand, col.actionHover, 4.f);
            c.hoverBg->setOpacity(0.f);
            c.title = label(*scopeBand, idx == 0 ? "全部" : delegate.pageMeta(idx - 1).title, 11.f, col.secondary);
            c.count = label(*scopeBand, "", 9.5f, col.secondary);
            c.count->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
            c.count->setVisible(false);
            c.flash.mount(*scopeBand, col.look, 4.f);
            c.dimT.jump(1.f);
        }
    }

    void ensureIcons(Renderer &r) {
        if (iconsMounted)
            return;
        magnifier = svg(*searchBand, r, "search.svg", 15.f, col.secondary);
        clearIcon = svg(*searchBand, r, "close.svg", 12.f, col.secondary);
        clearIcon->setVisible(false);
        iconsMounted = true;
    }

    void syncColors() {
        Look look = host.hostLook.value_or(fallbackLook(host.light, host.config.flashGlow && !host.suppressEffects));
        if (!host.config.flashGlow || host.suppressEffects)
            look.halo = look.tickHalo = transparent;
        col.look = look;
        col.accent = look.accent;
        col.selectedFill = look.selectedFill;
        col.inkColor = look.ink;
        col.secondary = look.muted;
        col.reduce = look.reduce;
        col.sectionBg = look.section;
        col.cardBg = look.face;
        col.actionBg = actionSurface(look);
        col.actionHover = actionHoverVeil(look);
        col.primaryHover = primaryHoverVeil(look);
        col.panelBg = panelSurface(look);
        col.dividerCol = withAlpha(look.ink, look.light ? 0.14f : 0.12f);
        col.notifRailBg = lazer::notifRailColor(look);
        col.greenCol = look.success;
        col.amberCol = look.warning;
        col.errorCol = look.error;

        panelBgBox->setFill(col.panelBg);
        railBgBox->setFill(look.railInk);
        searchBand->setFill(look.railInk);
        searchCaret.recolor(*searchInput, look);
        clearBg->setFill(col.actionHover);
        if (magnifier)
            magnifier->setForegroundTint(fixedColorSpec(col.secondary));
        scopeBand->setFill(look.railInk);
        scopeDivider->setFill(withAlpha(col.dividerCol, 0.45f));
        scopeMark->setFill(col.accent);
        scopeTrail.pulse.recolor(look, 1.f, true);
        for (auto &c : scopeChips) {
            c.hoverBg->setFill(col.actionHover);
            c.flash.recolor(look, 4.f);
        }
        delegate.onLookChanged(col);
    }

    // Import the old system rail into settings on read. Keep the original file
    // untouched until the user actually changes section order or expansion.
    void mergeLegacySections(nlohmann::json &layout) const {
        if (!cfg.localSearch || !layout.contains("system") || !layout["system"].is_array())
            return;
        auto &settings = layout["settings"];
        if (!settings.is_array())
            settings = nlohmann::json::array();
        for (const auto &key : layout["system"])
            if (key.is_string() && delegate.isTailSection(0, key.get<string>()))
                settings.push_back(key);
    }

    void loadSettings() {
        const int n = max(1, delegate.pageCount());
        sectionOrders.resize(size_t(n));
        collapseStores.resize(size_t(n));
        sectionStates.resize(size_t(n));
        railSubT.resize(size_t(n));
        cachedHitsByPage.resize(size_t(n));

        for (int i = 0; i < n; ++i) {
            sectionOrders[size_t(i)].clear();
            for (const auto &d : delegate.defaultSubSections(i))
                sectionOrders[size_t(i)].push_back(d.key);
            collapseStores[size_t(i)] = CollapseStore{};
        }

        const auto snap = ConfigSnapshot::read();
        if (snap.settings.data.contains("ui") && snap.settings.data["ui"].is_object()) {
            const auto &ui = snap.settings.data["ui"];
            if (!cfg.railExpandedKey.empty() && ui.contains(cfg.railExpandedKey) &&
                ui[cfg.railExpandedKey].is_boolean()) {
                railExpanded = ui[cfg.railExpandedKey].get<bool>();
            }
            if (!cfg.sectionLayoutKey.empty() && ui.contains(cfg.sectionLayoutKey) &&
                ui[cfg.sectionLayoutKey].is_string()) {
                auto parsed = nlohmann::json::parse(ui[cfg.sectionLayoutKey].get<string>(), nullptr, false);
                if (parsed.is_object()) {
                    mergeLegacySections(parsed);
                    for (int i = 0; i < n; ++i) {
                        const string pk = delegate.pageMeta(i).key;
                        if (parsed.contains(pk))
                            sectionOrders[size_t(i)] = mergeSectionOrder(sectionOrders[size_t(i)], parsed[pk]);
                    }
                }
            }
            if (!cfg.collapsedSectionsKey.empty() && ui.contains(cfg.collapsedSectionsKey)) {
                nlohmann::json parsed;
                const auto &raw = ui[cfg.collapsedSectionsKey];
                if (raw.is_object())
                    parsed = raw;
                else if (raw.is_string())
                    parsed = nlohmann::json::parse(raw.get<string>(), nullptr, false);
                if (parsed.is_object()) {
                    mergeLegacySections(parsed);
                    for (int i = 0; i < n; ++i) {
                        const string pk = delegate.pageMeta(i).key;
                        if (parsed.contains(pk)) {
                            collapseStores[size_t(i)].userCollapsed =
                                parseCollapsedKeys(sectionOrders[size_t(i)], parsed[pk]);
                        }
                    }
                }
            }
        }

        for (int i = 0; i < n; ++i) {
            if (delegate.pageMeta(i).immediateTail)
                ranges::stable_partition(sectionOrders[size_t(i)], [&](const auto &key) {
                    return !delegate.isTailSection(i, key);
                });
            for (const auto &k : sectionOrders[size_t(i)]) {
                const bool exp = !collapseStores[size_t(i)].isUserCollapsed(k);
                auto &st = sectionStates[size_t(i)][k];
                st.expanded = exp;
                st.openT.jump(exp ? 1.f : 0.f);
                st.chevronT.jump(exp ? 0.f : 1.f);
                st.railExpandedT.jump(exp ? 1.f : 0.f);
                st.railActiveT.jump(0.f);
            }
        }
    }

    void saveRailExpanded() {
        if (host.config.managed || cfg.railExpandedKey.empty())
            return;
        const bool exp = railExpanded;
        const string key = cfg.railExpandedKey;
        ConfigStore::update("settings", [exp, key](nlohmann::ordered_json &doc) {
            if (!doc.contains("ui") || !doc["ui"].is_object())
                doc["ui"] = nlohmann::ordered_json::object();
            doc["ui"][key] = exp;
        });
    }

    void saveSectionLayout() {
        if (host.config.managed || cfg.sectionLayoutKey.empty())
            return;
        nlohmann::json obj = nlohmann::json::object();
        const int n = delegate.pageCount();
        for (int i = 0; i < n; ++i) {
            if (!delegate.isSectionOrderPersisted(i))
                continue;
            obj[delegate.pageMeta(i).key] = sectionOrders[size_t(i)];
        }
        const string serialized = obj.dump();
        const string key = cfg.sectionLayoutKey;
        ConfigStore::update("settings", [serialized, key](nlohmann::ordered_json &doc) {
            if (!doc.contains("ui") || !doc["ui"].is_object())
                doc["ui"] = nlohmann::ordered_json::object();
            doc["ui"][key] = serialized;
        });
    }

    void saveCollapsedSections() {
        if (host.config.managed || cfg.collapsedSectionsKey.empty())
            return;
        map<string, set<string, less<>>> byPage;
        const int n = delegate.pageCount();
        for (int i = 0; i < n; ++i) {
            if (!delegate.isSectionOrderPersisted(i))
                continue;
            if (!collapseStores[size_t(i)].userCollapsed.empty())
                byPage[delegate.pageMeta(i).key] = collapseStores[size_t(i)].userCollapsed;
        }
        auto serialized = serializeCollapsedMap(byPage);
        const string key = cfg.collapsedSectionsKey;
        ConfigStore::update("settings", [serialized, key](nlohmann::ordered_json &doc) {
            if (!doc.contains("ui") || !doc["ui"].is_object())
                doc["ui"] = nlohmann::ordered_json::object();
            doc["ui"][key] = serialized;
        });
    }

    void syncSectionTweensFromCollapse(int pIdx) {
        if (pIdx < 0 || pIdx >= int(sectionStates.size()))
            return;
        const bool searchAct = isSinglePageFilter(delegate.pageCount(), !foldedQ.empty(), scope) && pIdx == pageIdx;
        for (const auto &k : sectionOrders[size_t(pIdx)]) {
            const bool eff = collapseStores[size_t(pIdx)].isEffectivelyExpanded(k, searchAct);
            auto &st = sectionStates[size_t(pIdx)][k];
            if (st.expanded != eff) {
                st.expanded = eff;
                st.openT.target(eff ? 1.f : 0.f);
                st.chevronT.target(eff ? 0.f : 1.f);
            }
        }
    }

    void syncKeyboardMode() {
        if (!role || !self.wlSurface())
            return;
        const bool wantExclusive = !closing && editorOwner != EditorOwner::None;
        const uint32_t mode = closing         ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE
                              : wantExclusive ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                                              : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND;
        if (keyboardExclusive != wantExclusive || closing) {
            keyboardExclusive = wantExclusive;
            zwlr_layer_surface_v1_set_keyboard_interactivity(role, mode);
            wl_surface_commit(self.wlSurface());
        }
    }

    void syncInputRegion() {
        if (!self.wlSurface())
            return;
        const auto next = computeInputBounds(cfg.edge, int(self.width()), int(self.height()), railW.current, kContentW,
                                             closing);
        if (next != lastInputBounds) {
            lastInputBounds = next;
            if (next.empty())
                self.setInputRegion({});
            else
                self.setInputRegion({{next.x, next.y, next.w, next.h}});
        }
    }

    void releaseEditor() {
        if (editorOwner == EditorOwner::None && !keyboardExclusive)
            return;
        if (editorOwner == EditorOwner::TopSearch || editorOwner == EditorOwner::DispatcherField) {
            dispatch.setFocus(nullptr);
        } else if (editorOwner == EditorOwner::LegacyPageClient) {
            delegate.releaseLegacyEditor();
        }
        editorOwner = EditorOwner::None;
        activeFieldInput = nullptr;
        if (foldedQ.empty() && delegate.pageCount() >= 2 && !scope.all) {
            // Keep locked scope if user clicked a chip? Reset on blur with empty query for cleanliness.
            scope = initialScope();
        }
        syncKeyboardMode();
        dirty = true;
        self.requestUpdate();
    }

    void focusSearch() {
        if (closing)
            return;
        host.yieldOtherSidebarEditor(self.wlSurface());
        if (editorOwner == EditorOwner::LegacyPageClient)
            delegate.releaseLegacyEditor();
        editorOwner = EditorOwner::TopSearch;
        activeFieldInput = searchInput;
        dispatch.setFocus(searchInput->inputArea());
        syncKeyboardMode();
        dirty = true;
        self.requestUpdate();
    }

    void focusDispatcherField(Input *field) {
        if (closing || !field)
            return;
        host.yieldOtherSidebarEditor(self.wlSurface());
        if (editorOwner == EditorOwner::LegacyPageClient)
            delegate.releaseLegacyEditor();
        editorOwner = EditorOwner::DispatcherField;
        activeFieldInput = field;
        dispatch.setFocus(field->inputArea());
        syncKeyboardMode();
        self.requestUpdate();
    }

    void claimLegacyEditor() {
        if (closing)
            return;
        host.yieldOtherSidebarEditor(self.wlSurface());
        if (editorOwner == EditorOwner::TopSearch || editorOwner == EditorOwner::DispatcherField)
            dispatch.setFocus(nullptr);
        editorOwner = EditorOwner::LegacyPageClient;
        activeFieldInput = nullptr;
        syncKeyboardMode();
        self.requestUpdate();
    }

    void onSearchTextChanged(const string &text) {
        rawQuery = text;
        const string nextFold = fold(normalizedText(text));
        if (nextFold == foldedQ)
            return;
        const bool hadQuery = !foldedQ.empty();
        foldedQ = nextFold;
        searchCacheDirty = true;
        crossHighlight = -1;
        collapsedSearchGroups.clear();
        scrollT.jump(0.f);
        if (foldedQ.empty() && hadQuery) {
            for (int i = 0; i < int(collapseStores.size()); ++i) {
                collapseStores[size_t(i)].clearSearchOverrides();
                syncSectionTweensFromCollapse(i);
            }
        }
        delegate.onSearchQueryChanged(foldedQ);
        dirty = true;
        self.requestUpdate();
    }

    void clearSearch(bool keepFocus) {
        searchInput->setValue("");
        searchCaret.reset();
        rawQuery.clear();
        foldedQ.clear();
        searchCacheDirty = true;
        crossHighlight = -1;
        collapsedSearchGroups.clear();
        for (int i = 0; i < int(collapseStores.size()); ++i) {
            collapseStores[size_t(i)].clearSearchOverrides();
            syncSectionTweensFromCollapse(i);
        }
        scrollT.jump(0.f);
        delegate.onSearchQueryChanged("");
        if (keepFocus) {
            focusSearch();
        } else {
            scope = initialScope();
            if (editorOwner == EditorOwner::TopSearch)
                releaseEditor();
        }
        dirty = true;
        self.requestUpdate();
    }

    void refreshSearchCache() {
        searchCacheDirty = false;
        const int n = delegate.pageCount();
        cachedHitsByPage.assign(size_t(max(1, n)), {});
        flatCrossHits.clear();
        if (foldedQ.empty())
            return;
        if (n >= 2)
            delegate.onBeforeCrossPageSearch();
        for (int i = 0; i < n; ++i) {
            cachedHitsByPage[size_t(i)] = delegate.searchPage(i, foldedQ);
            for (const auto &h : cachedHitsByPage[size_t(i)])
                flatCrossHits.push_back(h);
        }
        if (crossHighlight >= int(flatCrossHits.size()))
            crossHighlight = flatCrossHits.empty() ? -1 : int(flatCrossHits.size()) - 1;
    }

    float currentTopChromeH() const {
        const float sh = round(kScopeBandH * clamp(scopeReveal.current, 0.f, 1.f));
        return kTitleBandH + sh;
    }

    string searchPlaceholder() const {
        const int n = delegate.pageCount();
        if (cfg.localSearch)
            return "搜索" + delegate.pageMeta(pageIdx).title;
        if (n >= 2 && scope.all)
            return "搜索全部";
        const int target = n >= 2 ? clamp(scope.pageIdx, 0, n - 1) : 0;
        return "搜索" + delegate.pageMeta(target).title;
    }

    void addShellAction(Node &parent, SRect rect, ShellAction act, float radius, ShellRegion::Layer layer,
                        float ox, float oy, Node *pressTarget = nullptr) {
        auto *hover = box(parent, col.actionHover, radius);
        place(*hover, rect.x, rect.y, rect.w, rect.h);
        hover->setOpacity(0.f);
        rect.x += ox;
        rect.y += oy;
        ShellRegion reg{rect, std::move(act), hover, &parent, radius, layer};
        reg.pressNode = pressTarget;
        reg.pressT.jump(1.f);
        regions.push_back(std::move(reg));
    }

    void syncBottomSlots() {
        auto active = delegate.bottomActions(pageIdx);
        set<string> present;
        for (auto &a : active) {
            present.insert(a.id);
            auto it = bottomSlots.find(a.id);
            if (it == bottomSlots.end()) {
                AnimatedBottomSlot slot;
                slot.meta = std::move(a);
                slot.slotT.jump(0.f);
                slot.slotT.target(1.f);
                slot.order = bottomOrderCounter++;
                bottomSlots.emplace(slot.meta.id, std::move(slot));
            } else {
                it->second.meta = std::move(a);
                it->second.slotT.target(1.f);
            }
        }
        for (auto &[id, slot] : bottomSlots) {
            if (!present.contains(id))
                slot.slotT.target(0.f);
        }
    }

    void snapBottomSlotsForOpen() {
        bottomSlots.clear();
        bottomOrderCounter = 0;
        auto active = delegate.bottomActions(pageIdx);
        for (auto &a : active) {
            AnimatedBottomSlot slot;
            slot.meta = std::move(a);
            slot.slotT.jump(1.f);
            slot.order = bottomOrderCounter++;
            bottomSlots.emplace(slot.meta.id, std::move(slot));
        }
    }

    void recomputeViewportSections(float viewH) {
        activeSubKeys.clear();
        expandedSubKeys.clear();
        if (isCrossPageSearch(delegate.pageCount(), !foldedQ.empty(), scope))
            return;
        if (delegate.isFilterSubMenu(pageIdx)) {
            auto keys = delegate.filterActiveSubKeys(pageIdx);
            activeSubKeys = keys;
            expandedSubKeys = keys;
            return;
        }
        const float top = scrollT.current;
        const float bottom = top + viewH;
        for (const auto &m : sectionMetrics) {
            if (m.expanded) {
                expandedSubKeys.insert(m.key);
                if (m.bottomY > top + 8.f && m.topY < bottom - 8.f)
                    activeSubKeys.insert(m.key);
            }
        }
        if (!jumpedSectionKey.empty()) {
            const bool inView = activeSubKeys.contains(jumpedSectionKey);
            const bool isExp = expandedSubKeys.contains(jumpedSectionKey);
            if (!isExp) {
                jumpedSectionKey.clear();
                jumpedSeen = false;
            } else if (inView) {
                jumpedSeen = true;
            } else if (jumpedSeen || elapsed(jumpedStartUs) > 1200.f) {
                jumpedSectionKey.clear();
                jumpedSeen = false;
            }
        }
    }

    bool syncAndAdvanceRailSubTweens(bool reduce, bool &movingOut) {
        if (pageIdx < 0 || pageIdx >= int(sectionOrders.size()))
            return false;
        const bool crossMode = isCrossPageSearch(delegate.pageCount(), !foldedQ.empty(), scope);
        const auto &subKeys = sectionOrders[size_t(pageIdx)];
        bool railChanged = false;
        const bool snap = railSubSnap;
        if (!subKeys.empty() && (!sectionMetrics.empty() || delegate.isFilterSubMenu(pageIdx) || crossMode))
            railSubSnap = false;
        int firstActIdx = -1, lastActIdx = -1;
        for (size_t si = 0; si < subKeys.size(); ++si) {
            const string &sk = subKeys[si];
            const bool isSubDrag = reorder.dragging && reorder.fromRail && reorder.page == pageIdx && reorder.key == sk;
            const bool isAct = !crossMode && (activeSubKeys.contains(sk) || isSubDrag);
            if (isAct) {
                if (firstActIdx < 0)
                    firstActIdx = int(si);
                lastActIdx = int(si);
            }
            const float tgtAct = isAct ? 1.f : 0.f;
            const float tgtExp = (!crossMode && expandedSubKeys.contains(sk)) ? 1.f : 0.f;
            auto &st = sectionStates[size_t(pageIdx)][sk];
            if (snap) {
                if (fabsf(st.railActiveT.current - tgtAct) > 0.0005f || fabsf(st.railExpandedT.current - tgtExp) > 0.0005f)
                    railChanged = true;
                st.railActiveT.jump(tgtAct);
                st.railExpandedT.jump(tgtExp);
            } else {
                st.railActiveT.target(tgtAct);
                st.railExpandedT.target(tgtExp);
                if (st.railActiveT.to != st.railActiveT.current) {
                    const float prev = st.railActiveT.current;
                    const bool anim = st.railActiveT.advance(260.f, reduce, Ease::OutQuint);
                    movingOut |= anim;
                    if (anim || fabsf(st.railActiveT.current - prev) > 0.0005f)
                        railChanged = true;
                }
                if (st.railExpandedT.to != st.railExpandedT.current) {
                    const float prev = st.railExpandedT.current;
                    const bool anim = st.railExpandedT.advance(280.f, reduce, Ease::OutQuint);
                    movingOut |= anim;
                    if (anim || fabsf(st.railExpandedT.current - prev) > 0.0005f)
                        railChanged = true;
                }
            }
        }

        const bool hasSpan = !crossMode && firstActIdx >= 0 && lastActIdx >= firstActIdx;
        const float tgtTop = hasSpan ? (6.f + float(firstActIdx) * railPitch + 2.f) : vpBoxTopT.current;
        const float tgtBot = hasSpan ? (6.f + float(lastActIdx) * railPitch + railPitch - 2.f) : vpBoxBotT.current;
        const float tgtAlpha = hasSpan ? 1.f : 0.f;
        if (snap) {
            if (hasSpan) {
                vpBoxTopT.jump(tgtTop);
                vpBoxBotT.jump(tgtBot);
            }
            if (fabsf(vpBoxAlphaT.current - tgtAlpha) > 0.0005f)
                railChanged = true;
            vpBoxAlphaT.jump(tgtAlpha);
        } else {
            if (hasSpan && vpBoxAlphaT.current <= 0.01f) {
                vpBoxTopT.jump(tgtTop);
                vpBoxBotT.jump(tgtBot);
                railChanged = true;
            } else if (hasSpan) {
                vpBoxTopT.target(tgtTop);
                vpBoxBotT.target(tgtBot);
            }
            vpBoxAlphaT.target(tgtAlpha);
            if (vpBoxTopT.to != vpBoxTopT.current) {
                const float prev = vpBoxTopT.current;
                const bool anim = vpBoxTopT.advance(260.f, reduce, Ease::OutQuint);
                movingOut |= anim;
                if (anim || fabsf(vpBoxTopT.current - prev) > 0.0005f)
                    railChanged = true;
            }
            if (vpBoxBotT.to != vpBoxBotT.current) {
                const float prev = vpBoxBotT.current;
                const bool anim = vpBoxBotT.advance(260.f, reduce, Ease::OutQuint);
                movingOut |= anim;
                if (anim || fabsf(vpBoxBotT.current - prev) > 0.0005f)
                    railChanged = true;
            }
            if (vpBoxAlphaT.to != vpBoxAlphaT.current) {
                const float prev = vpBoxAlphaT.current;
                const bool anim = vpBoxAlphaT.advance(220.f, reduce, Ease::OutQuint);
                movingOut |= anim;
                if (anim || fabsf(vpBoxAlphaT.current - prev) > 0.0005f)
                    railChanged = true;
            }
        }
        return railChanged;
    }

    float buildCrossPageResults(Node &body, Renderer &r, float viewH, float topChromeH) {
        if (searchCacheDirty)
            refreshSearchCache();

        if (flatCrossHits.empty()) {
            auto *emptyLbl = label(body, "无匹配项", 15.f, col.inkColor, FontWeight::Normal);
            emptyLbl->setMaxWidth(kContentW - 48.f);
            alignText(r, *emptyLbl, kContentW * 0.5f, max(72.f, viewH * 0.5f - 10.f), true);
            auto *hintLbl = label(body, "尝试其他关键词或切换范围", 12.f, col.secondary, FontWeight::Normal);
            hintLbl->setMaxWidth(kContentW - 48.f);
            alignText(r, *hintLbl, kContentW * 0.5f, max(92.f, viewH * 0.5f + 12.f), true);
            return viewH;
        }

        const int n = delegate.pageCount();
        float y = 0.f;
        int flatIdx = 0;

        for (int p = 0; p < n; ++p) {
            const auto &hits = cachedHitsByPage[size_t(p)];
            if (hits.empty())
                continue;
            const auto meta = delegate.pageMeta(p);
            const bool grpExpanded = !collapsedSearchGroups.contains(p);

            auto *sec = child<Node>(body);
            place(*sec, 0.f, y, kSectionSurfaceW, kSectionHeaderH);
            auto *surf = box(*sec, col.sectionBg, 0.f);
            place(*surf, 0.f, 0.f, kSectionSurfaceW, kSectionHeaderH);

            // Header click toggles collapse (leave room on right for "前往 →" button).
            const bool compact = cfg.edge == Edge::Left;
            const float gotoW = compact ? 30.f : 62.f;
            const float gotoX = kSectionSurfaceW - 12.f - gotoW;
            const float chevSize = 14.f;
            const float chevX = gotoX - 10.f - chevSize;

            addShellAction(*sec, {0.f, 0.f, gotoX - 4.f, kSectionHeaderH}, {ShellAction::SearchGroupToggle, p}, 0.f,
                           ShellRegion::Body, 0.f, topChromeH - scrollT.current + y);

            if (!meta.iconPath.empty()) {
                sidebarSvg(*sec, r, meta.iconPath, sectionHeaderIconSize, col.accent)
                    ->setPosition(sectionHeaderInset, round((kSectionHeaderH - sectionHeaderIconSize) * 0.5f));
            }
            float titleEnd = chevX;
            if (!compact) {
                auto *count = label(*sec, to_string(hits.size()) + " 项", 11.f, col.secondary);
                count->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                count->measure(r);
                titleEnd -= 8.f + count->width();
                count->setPosition(round(titleEnd), round((kSectionHeaderH - count->height()) * 0.5f));
            }

            self.drawLine(*sec, r, meta.title, sectionHeaderTitleX, kSectionHeaderH * 0.5f,
                          max(1.f, titleEnd - sectionHeaderTitleX - 8.f), sectionHeaderTitleSize, FontWeight::SemiBold);

            auto *chevWrap = child<Node>(*sec);
            place(*chevWrap, chevX, round((kSectionHeaderH - chevSize) * 0.5f), chevSize, chevSize);
            chevWrap->setTransformOrigin(7.f, 7.f);
            chevWrap->setRotation(grpExpanded ? 0.f : -1.5707963f);
            svg(*chevWrap, r, "chevron-down.svg", chevSize, col.secondary)->setPosition(0.f, 0.f);

            // Quick "前往 →" action chip on right of header.
            auto *gotoNode = child<Node>(*sec);
            place(*gotoNode, gotoX, round((kSectionHeaderH - 26.f) * 0.5f), gotoW, 26.f);
            gotoNode->setTransformOrigin(gotoW * 0.5f, 13.f);
            place(*box(*gotoNode, col.actionBg, 4.f), 0.f, 0.f, gotoW, 26.f);
            addShellAction(*gotoNode, {0.f, 0.f, gotoW, 26.f}, {ShellAction::SearchGroupGoto, p}, 4.f,
                           ShellRegion::Body, gotoX, topChromeH - scrollT.current + y + round((kSectionHeaderH - 26.f) * 0.5f),
                           gotoNode);
            if (!compact)
                self.drawLine(*gotoNode, r, "前往", 10.f, 13.f, 34.f, 11.f, FontWeight::SemiBold, false, col.inkColor);
            svg(*gotoNode, r, "chevron-right.svg", 12.f, col.secondary)->setPosition(compact ? 9.f : gotoW - 18.f, 7.f);

            float bodyH = 0.f;
            if (grpExpanded) {
                float cy = kSectionHeaderH + 8.f;
                const float cardX = kDefaultBodyInsetX;
                const float cardW = kDefaultBodyW;
                for (size_t hi = 0; hi < hits.size(); ++hi) {
                    const auto &h = hits[hi];
                    const int idx = flatIdx++;
                    const bool hasSub = !h.subtitle.empty();
                    const float cardH = hasSub ? 54.f : 44.f;
                    auto *card = child<Node>(*sec);
                    place(*card, cardX, cy, cardW, cardH);
                    card->setTransformOrigin(cardW * 0.5f, cardH * 0.5f);
                    auto *bg = box(*card, col.cardBg, cardRadius);
                    place(*bg, 0.f, 0.f, cardW, cardH);
                    if (idx == crossHighlight)
                        bg->setBorder(col.accent, 1.5f);
                    addShellAction(*card, {0.f, 0.f, cardW, cardH}, {ShellAction::SearchHitCard, idx, p, h.sectionKey},
                                   cardRadius, ShellRegion::Body, cardX, topChromeH - scrollT.current + y + cy, card);

                    const string &iconRel = h.iconRel.empty() ? meta.iconPath : h.iconRel;
                    if (!iconRel.empty()) {
                        sidebarSvg(*card, r, iconRel, 16.f, h.accentState ? col.accent : col.secondary)
                            ->setPosition(12.f, round((cardH - 16.f) * 0.5f));
                    }

                    float stateW = 0.f;
                    if (!h.stateText.empty()) {
                        auto *sl = label(*card, h.stateText, 11.f, h.accentState ? col.accent : col.secondary,
                                         h.accentState ? FontWeight::SemiBold : FontWeight::Normal);
                        sl->setMaxWidth(116.f);
                        sl->measure(r);
                        stateW = sl->width() + 10.f;
                        sl->setPosition(round(cardW - 12.f - sl->width()), round((cardH - sl->height()) * 0.5f));
                    }

                    const float textX = 36.f;
                    const float maxTextW = max(1.f, cardW - textX - 12.f - stateW);
                    if (hasSub) {
                        self.drawLine(*card, r, h.title, textX, 17.f, maxTextW, 13.f, FontWeight::SemiBold);
                        self.drawLine(*card, r, h.subtitle, textX, 37.f, maxTextW, 11.f, FontWeight::Normal, true);
                    } else {
                        self.drawLine(*card, r, h.title, textX, cardH * 0.5f, maxTextW, 13.f, FontWeight::SemiBold);
                    }
                    cy += cardH + 6.f;
                }
                bodyH = (cy - kSectionHeaderH) + 6.f;
            } else {
                flatIdx += int(hits.size());
            }

            const float totalH = kSectionHeaderH + bodyH;
            sec->setSize(kSectionSurfaceW, totalH);
            surf->setSize(kSectionSurfaceW, totalH);
            y += totalH + kSectionGap;
        }
        return y;
    }

    void layoutTopChrome(Renderer &r, float topChromeH) {
        ensureIcons(r);
        place(*topChrome, 0.f, 0.f, kContentW, topChromeH);
        place(*searchBand, 0.f, 0.f, kContentW, kTitleBandH);
        searchInput->setPlaceholder(searchPlaceholder());
        place(*searchInput, 0.f, 6.f, kContentW - 42.f, 40.f);
        searchInput->layout(r);
        moving |= searchCaret.draw(r, *searchInput, col.inkColor);

        const bool hasQ = !searchInput->value().empty();
        magnifier->setVisible(!hasQ);
        magnifier->setPosition(kContentW - 29.f, 18.5f);
        clearBg->setVisible(hasQ);
        clearIcon->setVisible(hasQ);

        const float localX = contentNode ? (px - contentNode->x()) : -1.f;
        const bool overClear = hasQ && localX >= kContentW - 36.f && localX <= kContentW - 4.f && py >= 10.f && py <= 42.f;
        if (hasQ) {
            clearHover.target(overClear ? 1.f : 0.f);
            clearPressed.target(downClearSearch ? 1.f : 0.f);
            moving |= clearHover.advance(fast, col.reduce);
            moving |= clearPressed.advance(fast, col.reduce);
            const float sc = 1.f - 0.015f * clearPressed.current;
            place(*clearBg, kContentW - 32.f, 14.f, 24.f, 24.f);
            clearBg->setTransformOrigin(12.f, 12.f);
            clearBg->setScale(sc);
            clearBg->setOpacity(clearHover.current);
            clearIcon->setPosition(kContentW - 26.f, 20.f);
            clearIcon->setTransformOrigin(6.f, 6.f);
            clearIcon->setScale(sc);
            clearIcon->setForegroundTint(fixedColorSpec(lerpColor(col.secondary, col.inkColor, clearHover.current)));
        } else {
            clearHover.jump(0.f);
            clearPressed.jump(0.f);
        }

        // Scope strip (0..30px) beneath searchBand when pages.size() >= 2.
        const float scopeH = topChromeH - kTitleBandH;
        const bool showScope = scopeH > 0.5f && !scopeChips.empty();
        scopeBand->setVisible(showScope);
        if (!showScope)
            return;

        if (!foldedQ.empty() && searchCacheDirty)
            refreshSearchCache();

        place(*scopeBand, 0.f, kTitleBandH, kContentW, scopeH);
        scopeBand->setOpacity(clamp(scopeReveal.current, 0.f, 1.f));
        place(*scopeDivider, 0.f, 0.f, kContentW, 1.f);

        const int totalHits = int(flatCrossHits.size());
        const int chipCount = int(scopeChips.size());
        const float padX = 8.f;
        const float availW = kContentW - padX * 2.f;

        // Measure chips and distribute smoothly across the 384px strip.
        vector<float> naturalW(size_t(chipCount), 0.f);
        float sumNatural = 0.f;
        for (int i = 0; i < chipCount; ++i) {
            auto &c = scopeChips[size_t(i)];
            const bool isActive = (c.pageIdx < 0 && scope.all) || (c.pageIdx >= 0 && !scope.all && scope.pageIdx == c.pageIdx);
            const int hitCnt = c.pageIdx < 0 ? totalHits
                                             : (c.pageIdx < int(cachedHitsByPage.size())
                                                    ? int(cachedHitsByPage[size_t(c.pageIdx)].size())
                                                    : 0);
            c.title->setFontWeight(isActive ? FontWeight::SemiBold : FontWeight::Normal);
            c.title->measure(r);
            const bool showCnt = !foldedQ.empty();
            c.count->setVisible(showCnt);
            float cntW = 0.f;
            if (showCnt) {
                c.count->setText(to_string(hitCnt));
                c.count->setFontWeight(isActive ? FontWeight::Bold : FontWeight::Normal);
                c.count->setColor(isActive ? col.accent : col.secondary);
                c.count->measure(r);
                cntW = c.count->width() + 3.f;
            }
            naturalW[size_t(i)] = c.title->width() + cntW + 10.f;
            sumNatural += naturalW[size_t(i)];
        }

        const float scale = sumNatural > availW && sumNatural > 1.f ? (availW / sumNatural) : 1.f;
        const float extraEach = sumNatural < availW ? (availW - sumNatural) / float(chipCount) : 0.f;
        float cx = padX;
        int activeChipIdx = 0;

        for (int i = 0; i < chipCount; ++i) {
            auto &c = scopeChips[size_t(i)];
            const float cw = max(24.f, naturalW[size_t(i)] * scale + extraEach);
            c.x = cx;
            c.w = cw;
            cx += cw;

            const bool isActive = (c.pageIdx < 0 && scope.all) || (c.pageIdx >= 0 && !scope.all && scope.pageIdx == c.pageIdx);
            if (isActive)
                activeChipIdx = i;
            const int hitCnt = c.pageIdx < 0 ? totalHits
                                             : (c.pageIdx < int(cachedHitsByPage.size())
                                                    ? int(cachedHitsByPage[size_t(c.pageIdx)].size())
                                                    : 0);
            const bool over = py >= kTitleBandH && py < topChromeH && localX >= c.x && localX < c.x + c.w;
            c.hoverT.target(over && !isActive ? 1.f : 0.f);
            c.pressT.target(downScopeChip == c.pageIdx ? 1.f : 0.f);
            c.dimT.target((foldedQ.empty() || hitCnt > 0 || isActive) ? 1.f : 0.35f);
            moving |= c.hoverT.advance(fast, col.reduce);
            moving |= c.pressT.advance(fast, col.reduce);
            moving |= c.dimT.advance(fast, col.reduce);

            place(*c.hoverBg, c.x + 1.f, 3.f, max(1.f, c.w - 2.f), kScopeBandH - 6.f);
            c.hoverBg->setOpacity(c.hoverT.current);

            const float cntW = c.count->visible() ? (c.count->width() + 3.f) : 0.f;
            const float contentW = c.title->width() + cntW;
            const float startX = round(c.x + max(2.f, (c.w - contentW) * 0.5f));
            c.title->setColor(isActive ? col.inkColor : lerpColor(col.secondary, col.inkColor, c.hoverT.current));
            c.title->setOpacity(c.dimT.current);
            c.title->setPosition(startX, round(kScopeBandH * 0.5f - c.title->height() * 0.5f));
            if (c.count->visible()) {
                c.count->setOpacity(c.dimT.current);
                c.count->setPosition(round(startX + c.title->width() + 3.f),
                                     round(kScopeBandH * 0.5f - c.count->height() * 0.5f));
            }
            moving |= c.flash.draw(c.x + 1.f, 3.f, max(1.f, c.w - 2.f), kScopeBandH - 6.f);
        }

        const auto &ac = scopeChips[size_t(activeChipIdx)];
        scopeTrail.target(activeChipIdx, ac.x + 4.f, col.reduce);
        moving |= scopeTrail.paint(*scopeMark, kScopeBandH - 2.f, max(8.f, ac.w - 8.f), 2.f, false, col.look.light);
    }

    void rebuildRail(Renderer &r, float H) {
        vector<ShellRegion> oldRail;
        for (auto &reg : regions) {
            if (reg.layer == ShellRegion::Rail)
                oldRail.push_back(std::move(reg));
        }
        erase_if(regions, [](const ShellRegion &reg) { return reg.layer == ShellRegion::Rail; });
        const size_t railStartIdx = regions.size();

        if (railDynamic)
            railNode->removeChild(railDynamic);
        railDynamic = child<Node>(*railNode);
        railMark = nullptr;

        const float rw = round(railW.current);
        const float expProg = unit((railW.current - kRailCollapsedW) / (kRailExpandedW - kRailCollapsedW));
        const float colW = max(0.f, rw - 20.f);
        const float badgeProg = clamp(min(expProg, (colW - 96.f) / 40.f), 0.f, 1.f);

        // Top Close button (y: 10, h: 40, inset 12px, radius 12)
        addShellAction(*railDynamic, {12.f, 10.f, max(1.f, rw - 24.f), 40.f}, {ShellAction::Close}, 12.f,
                       ShellRegion::Rail, 0.f, 0.f);
        svg(*railDynamic, r, "close.svg", 20.f, col.secondary)->setPosition(round((rw - 20.f) * 0.5f), 20.f);

        const int n = delegate.pageCount();
        const bool crossMode = isCrossPageSearch(n, !foldedQ.empty(), scope);
        float available = H - 58.f - kRailContentTop - float(n) * kRailNavPitch;
        for (const auto &[_, slot] : bottomSlots)
            available -= 44.f * clamp(slot.slotT.current, 0.f, 1.f);
        if (cfg.localSearch) {
            const float count = float(max<size_t>(1, sectionOrders[size_t(pageIdx)].size()));
            railPitch = clamp(floor((available - 12.f) / count), 28.f, kRailSubRowH);
            railOverflow = max(0.f, count * railPitch + 12.f - available);
            railScroll = clamp(railScroll, 0.f, railOverflow);
        }
        float curY = kRailContentTop;
        float activeNavY = kRailContentTop + float(pageIdx) * kRailNavPitch;

        for (int i = 0; i < n; ++i) {
            const auto meta = delegate.pageMeta(i);
            const bool sel = (i == pageIdx);
            if (sel)
                activeNavY = curY;
            const auto &subKeys = sectionOrders[size_t(i)];
            const float fullDrawerH = subKeys.empty() ? 0.f : (float(subKeys.size()) * railPitch + 12.f);
            const float capacity = cfg.localSearch ? min(fullDrawerH, max(0.f, available)) : fullDrawerH;
            const float subH = round(capacity * clamp(railSubT[size_t(i)].current, 0.f, 1.f));
            const float offset = sel ? railScroll : 0.f;
            const float openP = fullDrawerH > 0.f ? min(1.f, subH / fullDrawerH) : 0.f;
            const float cardW = max(0.f, colW - 4.f);

            const float botR = (sel && subH > 0.5f) ? lerp(10.f, 4.f, openP) : 10.f;
            if (sel) {
                auto *navBg = box(*railDynamic, col.selectedFill, 0.f);
                navBg->setRadii(Radii(10.f, 10.f, botR, botR));
                place(*navBg, 12.f, curY + 2.f, cardW, kRailNavH - 4.f);
            }
            addShellAction(*railDynamic, {12.f, curY + 2.f, cardW, kRailNavH - 4.f},
                           {ShellAction::NavPage, i}, 10.f, ShellRegion::Rail, 0.f, 0.f);
            if (sel && subH > 0.5f)
                regions.back().hover->setRadii(Radii(10.f, 10.f, botR, botR));

            const float iconX = round(10.f + 15.f + 10.f * expProg);
            if (!meta.iconPath.empty()) {
                sidebarSvg(*railDynamic, r, meta.iconPath, 20.f, sel ? col.accent : col.look.inactive)
                    ->setPosition(iconX, round(curY + (kRailNavH - 20.f) * 0.5f));
            }

            const string badge = delegate.pageBadge(i);
            float badgeW = 0.f;
            if (!badge.empty() && badgeProg > 0.02f) {
                const Color badgeCol = badge == "!"                       ? col.errorCol
                                       : (!badge.empty() && badge.back() == 's') ? col.amberCol
                                                                                 : (sel ? col.inkColor : col.secondary);
                auto *bl = label(*railDynamic, badge, 11.f, badgeCol, FontWeight::SemiBold);
                bl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                bl->setOpacity(badgeProg);
                bl->measure(r);
                badgeW = bl->width() + 6.f;
                bl->setPosition(round(10.f + colW - 12.f - bl->width()),
                                round(curY + kRailNavH * 0.5f - bl->height() * 0.5f));
            }

            if (expProg > 0.02f) {
                const float lblX = 10.f + 60.f;
                const float lblMaxW = max(1.f, 10.f + colW - lblX - 12.f - badgeW * badgeProg);
                auto *nl = self.drawLine(*railDynamic, r, meta.title, lblX, curY + kRailNavH * 0.5f, lblMaxW, 14.f,
                                         FontWeight::Normal, false, sel ? col.inkColor : col.look.inactive);
                nl->setOpacity(expProg);
            }

            // Stepped sub-items card docked directly beneath the active nav item (2px seam).
            // All sub-item hierarchy (inlaid tree track, indented 15px icon, 12px label,
            // smooth viewport micro-backing, and collapsed dimming) stays inside x=12..12+cardW
            // so the outer x=4px lane remains exclusively for the top-level active page mark.
            if (subH > 0.5f && !subKeys.empty()) {
                auto *drawer = child<Node>(*railDynamic);
                const float drawerTopY = curY + kRailNavH;
                place(*drawer, 12.f, drawerTopY, cardW, subH);
                drawer->setClipChildren(true);
                const float drawerAlpha = min(1.f, subH / min(fullDrawerH, 44.f)) * (crossMode ? 0.55f : 1.f);

                auto *cardBg = box(*drawer, withAlpha(col.selectedFill, col.selectedFill.a * 0.36f), 0.f);
                cardBg->setRadii(Radii(4.f, 4.f, 10.f, 10.f));
                cardBg->setOpacity(min(1.f, subH / 32.f));
                place(*cardBg, 0.f, 0.f, cardW, subH);

                const float rowInset = lerp(4.f, 6.f, expProg);
                const float rowW = max(1.f, cardW - rowInset * 2.f);
                const float rowH = railPitch - 4.f;
                const float markX = lerp(4.f, 13.f, expProg);
                const float markW = lerp(3.f, 4.f, expProg);
                const float subIconSize = 15.f;
                const float subIconX = round(lerp((cardW - subIconSize) * 0.5f, 28.f, expProg));

                // Unified continuous viewport-range highlight box spanning [firstActIdx .. lastActIdx].
                // Decoupled from individual section collapse states: any collapsed item between two
                // visible expanded sections stays visually dimmed with its 4px dot inside the range.
                if (sel && vpBoxAlphaT.current > 0.01f) {
                    const float vpTop = vpBoxTopT.current - offset;
                    const float vpH = max(0.f, vpBoxBotT.current - vpBoxTopT.current);
                    if (vpH > 1.f) {
                        place(*box(*drawer,
                                   withAlpha(col.selectedFill,
                                             col.selectedFill.a * 0.62f * clamp(vpBoxAlphaT.current, 0.f, 1.f) *
                                                 drawerAlpha),
                                   6.f),
                              rowInset, vpTop, rowW, vpH);
                    }
                }

                if (subKeys.size() > 1 && expProg > 0.05f) {
                    auto *guide = box(*drawer, col.dividerCol, 1.f);
                    guide->setOpacity(0.45f * expProg * drawerAlpha);
                    place(*guide, 14.f, 6.f - offset + railPitch * 0.5f, 2.f, float(subKeys.size() - 1) * railPitch);
                }
                if (sel)
                    reorder.subColTopY = drawerTopY + 6.f - offset;

                const auto defs = delegate.defaultSubSections(i);
                auto findDef = [&](string_view k) -> SubSectionDef {
                    for (const auto &d : defs)
                        if (d.key == k)
                            return d;
                    return {string(k), string(k), ""};
                };

                for (size_t si = 0; si < subKeys.size(); ++si) {
                    const string &sk = subKeys[si];
                    const auto def = findDef(sk);
                    const float sy = 6.f - offset + float(si) * railPitch;
                    const bool isSubDrag = reorder.dragging && reorder.fromRail && reorder.page == i && reorder.key == sk;
                    float act = 0.f;
                    float exp = 1.f;
                    if (auto sit = sectionStates[size_t(i)].find(sk); sit != sectionStates[size_t(i)].end()) {
                        act = sel ? clamp(sit->second.railActiveT.current, 0.f, 1.f) : 0.f;
                        exp = sel ? clamp(sit->second.railExpandedT.current, 0.f, 1.f)
                                  : (sit->second.expanded ? 1.f : 0.f);
                    }
                    if (isSubDrag)
                        act = 1.f;

                    if (isSubDrag)
                        place(*box(*drawer, col.selectedFill, 6.f), rowInset, sy + 2.f, rowW, rowH);
                    const float hitY = max(0.f, sy + 2.f);
                    const float hitH = min(subH, sy + 2.f + rowH) - hitY;
                    if (hitH <= 0.f)
                        continue;
                    addShellAction(*drawer, {rowInset, hitY, rowW, hitH},
                                   {ShellAction::RailSubItem, i, int(si), sk}, 6.f, ShellRegion::Rail, 12.f,
                                   drawerTopY);

                    const float markH = lerp(4.f, 14.f, exp);
                    auto *sm = box(*drawer, lerpColor(col.secondary, col.accent, act), markW * 0.5f);
                    sm->setOpacity(lerp(lerp(0.38f, 0.72f, exp), 1.f, act) * drawerAlpha);
                    place(*sm, markX, sy + (railPitch - markH) * 0.5f, markW, markH);

                    const float collapsedDim = lerp(0.56f, 1.f, max(exp, act));
                    if (!def.iconPath.empty()) {
                        auto *ic = sidebarSvg(*drawer, r, def.iconPath, subIconSize,
                                              lerpColor(col.look.inactive, col.accent, act));
                        ic->setOpacity(drawerAlpha * collapsedDim);
                        ic->setPosition(subIconX, round(sy + (railPitch - subIconSize) * 0.5f));
                    }

                    if (expProg > 0.35f) {
                        const float textAlpha = clamp((expProg - 0.35f) / 0.65f, 0.f, 1.f) * drawerAlpha * collapsedDim;
                        const float subLblX = 52.f;
                        auto *sl = self.drawLine(*drawer, r, def.label, subLblX, sy + railPitch * 0.5f,
                                                 max(1.f, cardW - subLblX - 8.f), 12.f,
                                                 act >= 0.5f ? FontWeight::SemiBold : FontWeight::Normal, false,
                                                 lerpColor(col.look.inactive, col.inkColor, act));
                        sl->setOpacity(textAlpha);
                    }
                }
            }
            curY += kRailNavH + subH + 4.f;
        }

        // Left-edge 4px TrailIndicator at x = 4 (both rails keep LTR alignment).
        railTrail.pulse.mount(*railDynamic, col.look, 2.f, true);
        const float markTargetY = activeNavY + 11.f;
        railTrail.target(pageIdx, markTargetY, col.reduce);
        railMark = box(*railDynamic, col.accent, 2.f);
        railTrail.paint(*railMark, 4.f, 24.f, 4.f, true, col.look.light);

        // Bottom Collapse button (mirrored chevron by edge).
        float botY = H - 12.f - 40.f;
        addShellAction(*railDynamic, {12.f, botY, max(1.f, rw - 24.f), 40.f}, {ShellAction::ToggleRail}, 12.f,
                       ShellRegion::Rail, 0.f, 0.f);
        const char *chevIcon = cfg.edge == Edge::Right ? (railExpanded ? "chevron-right.svg" : "chevron-left.svg")
                                                       : (railExpanded ? "chevron-left.svg" : "chevron-right.svg");
        svg(*railDynamic, r, chevIcon, 20.f, col.secondary)->setPosition(round((rw - 20.f) * 0.5f), round(botY + 10.f));

        // Contextual animated bottom slots stacked upward above Collapse.
        vector<AnimatedBottomSlot *> sortedSlots;
        for (auto &[id, sl] : bottomSlots)
            if (sl.slotT.current > 0.01f)
                sortedSlots.push_back(&sl);
        ranges::sort(sortedSlots, [](const auto *a, const auto *b) { return a->order > b->order; });

        for (auto *sl : sortedSlots) {
            const float frac = clamp(sl->slotT.current, 0.f, 1.f);
            const float hSlot = round(44.f * frac);
            if (hSlot < 2.f)
                continue;
            botY -= hSlot;
            auto *slot = child<Node>(*railDynamic);
            place(*slot, 0.f, botY, rw, hSlot);
            slot->setClipChildren(hSlot < 43.f);
            slot->setOpacity(frac);
            if (sl->meta.active)
                place(*box(*slot, col.selectedFill, 12.f), 12.f, 0.f, max(1.f, rw - 24.f), 40.f);
            if (!sl->meta.busy) {
                addShellAction(*slot, {12.f, 0.f, max(1.f, rw - 24.f), 40.f},
                               {ShellAction::BottomSlot, 0, 0, sl->meta.id}, 12.f, ShellRegion::Rail, 0.f, botY);
            }
            const float ix = round(10.f + 15.f + 10.f * expProg);
            if (sl->meta.busy)
                self.addSpinner(*slot, ix + 1.f, 11.f, 18.f);
            else if (!sl->meta.iconPath.empty())
                sidebarSvg(*slot, r, sl->meta.iconPath, 20.f, sl->meta.active ? col.accent : col.secondary)
                    ->setPosition(ix, 10.f);
            if (expProg > 0.02f && !sl->meta.label.empty()) {
                auto *bl = self.drawLine(*slot, r, sl->meta.label, 10.f + 60.f, 20.f, max(1.f, rw - 82.f), 12.f,
                                         FontWeight::Normal, false, sl->meta.active ? col.inkColor : col.secondary);
                bl->setOpacity(expProg);
            }
        }

        if (!oldRail.empty()) {
            for (auto &old : oldRail) {
                if (!old.level.current && !old.level.to)
                    continue;
                for (size_t ri = railStartIdx; ri < regions.size(); ++ri) {
                    if (regions[ri].action == old.action) {
                        regions[ri].level = old.level;
                        regions[ri].hover->setOpacity(old.level.current);
                        break;
                    }
                }
            }
        }
    }

    void rebuild(Renderer &r) {
        dirty = false;
        auto previous = std::move(regions);
        regions.clear();
        waveSlots.clear();
        sectionMetrics.clear();
        tailMetrics.clear();
        tailHeight = 0.f;
        spinNodes.clear();
        waveSlotCounter = 0;

        const float W = float(self.width()), H = float(self.height());
        if (W <= 0.f || H <= 0.f)
            return;
        root.setSize(W, H);

        syncColors();
        syncBottomSlots();

        const float rw = round(railW.current);
        const float topChromeH = currentTopChromeH();
        const float viewH = max(1.f, H - topChromeH);

        place(*contentNode, cfg.edge == Edge::Right ? (W - rw - kContentW) : rw, 0.f, kContentW, H);
        place(*panelBgBox, 0.f, 0.f, kContentW, H);
        place(*scrollClip, 0.f, topChromeH, kContentW, viewH);

        // Clear immediate body & delegate overlays.
        if (immediateBody)
            scrollClip->removeChild(immediateBody);
        immediateBody = child<Node>(*scrollClip);
        delegate.clearOverlayNodes();

        const int n = delegate.pageCount();
        const auto meta = delegate.pageMeta(pageIdx);
        const bool crossMode = isCrossPageSearch(n, !foldedQ.empty(), scope);

        if (crossMode) {
            scrollClip->setClipChildren(true);
            retainedHost->setVisible(false);
            delegate.hideRetainedPages();
            immediateBody->setVisible(true);
            const float totalLen = buildCrossPageResults(*immediateBody, r, viewH, topChromeH);
            maxScroll = max(0.f, totalLen - viewH);
            if (scrollT.current > maxScroll || scrollT.to > maxScroll || scrollT.current < 0.f || scrollT.to < 0.f)
                moving = true;
            place(*immediateBody, 0.f, -round(scrollT.current), kContentW, max(viewH, totalLen));
        } else if (meta.retainedBody) {
            scrollClip->setClipChildren(true);
            immediateBody->setVisible(false);
            retainedHost->setVisible(true);
            bool dummyMoving = false;
            retainedHeight =
                delegate.layoutRetainedPage(pageIdx, *retainedHost, r, viewH, scrollT.current, foldedQ, dummyMoving);
            float totalLen = retainedHeight;
            if (meta.immediateTail) {
                const auto first = sectionMetrics.size();
                immediateBody->setVisible(true);
                totalLen = max(retainedHeight, delegate.buildImmediatePage(pageIdx, *immediateBody, r, viewH, foldedQ));
                tailHeight = totalLen - retainedHeight;
                tailMetrics.assign(sectionMetrics.begin() + first, sectionMetrics.end());
                place(*immediateBody, 0.f, -round(scrollT.current), kContentW, max(viewH, totalLen));
            }
            moving |= dummyMoving;
            maxScroll = max(0.f, totalLen - viewH);
            if (scrollT.current > maxScroll || scrollT.to > maxScroll || scrollT.current < 0.f || scrollT.to < 0.f)
                moving = true;
            place(*retainedHost, 0.f, -round(scrollT.current), kContentW, max(viewH, totalLen));
        } else {
            scrollClip->setClipChildren(!meta.allowUnclippedContent);
            retainedHost->setVisible(false);
            delegate.hideRetainedPages();
            immediateBody->setVisible(true);
            hasFollowBottom = false;
            followBottom = 0.f;
            const float totalLen = delegate.buildImmediatePage(pageIdx, *immediateBody, r, viewH, foldedQ);
            maxScroll = max(0.f, totalLen - viewH);
            if (scrollT.current > maxScroll || scrollT.to > maxScroll || scrollT.current < 0.f || scrollT.to < 0.f)
                moving = true;
            if (hasFollowBottom) {
                const float next = clamp(followBottom + 12.f - viewH, 0.f, maxScroll);
                if (next > scrollT.current)
                    scrollT.jump(next);
            }
            place(*immediateBody, 0.f, -round(scrollT.current), kContentW, max(viewH, totalLen));
            delegate.buildOverlays(*contentNode, r, topChromeH, viewH);
        }

        // Derive live viewport-based activeSubKeys & expandedSubKeys BEFORE painting the rail.
        recomputeViewportSections(viewH);
        syncAndAdvanceRailSubTweens(col.reduce, moving);

        // Rail.
        place(*railNode, cfg.edge == Edge::Right ? (W - rw) : 0.f, 0.f, rw, H);
        place(*railBgBox, 0.f, 0.f, rw, H);
        rebuildRail(r, H);

        // Carry over hover states across rebuilds.
        for (auto &old : previous) {
            if (!old.level.current && !old.level.to)
                continue;
            auto it = ranges::find(regions, old.action, &ShellRegion::action);
            if (it != regions.end())
                it->level = old.level;
        }
        delegate.onAfterRebuild();
        if (!pendingJump.empty())
            self.scrollToSection(exchange(pendingJump, {}), true);
    }

    const ShellRegion *hitShell() const {
        if (!contentNode || !railNode)
            return nullptr;
        const float cx = contentNode->x(), rx = railNode->x();
        const float rw = railNode->width();
        const float H = float(self.height());
        const bool onRail = px >= rx && px < rx + rw && py >= 0.f && py < H;
        const bool onContent = !onRail && px >= cx && px < cx + kContentW && py >= 0.f && py < H;
        const float topChromeH = currentTopChromeH();

        for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
            const auto &reg = *it;
            if (reg.layer == ShellRegion::Rail) {
                if (!onRail)
                    continue;
                if (reg.rect.contains(px - rx, py))
                    return &reg;
                continue;
            }
            if (!onContent || py < topChromeH)
                continue;
            if (!isCrossPageSearch(delegate.pageCount(), !foldedQ.empty(), scope) &&
                delegate.hitTestOverlay(px - cx, py, topChromeH))
                continue;
            if (reg.rect.contains(px - cx, py))
                return &reg;
        }
        return nullptr;
    }

    void invokeShell(const ShellAction &a) {
        flash = a;
        flashStart = micros();
        self.requestUpdate();

        switch (a.type) {
        case ShellAction::Close:
            self.hide();
            break;
        case ShellAction::ToggleRail:
            self.toggleRail();
            break;
        case ShellAction::NavPage: {
            const int n = delegate.pageCount();
            if (a.id < 0 || a.id >= n)
                break;
            if (a.id == pageIdx && !isCrossPageSearch(n, !foldedQ.empty(), scope)) {
                self.toggleRail();
                return;
            }
            if (!foldedQ.empty()) {
                scope = {false, a.id};
                if (a.id != pageIdx)
                    self.selectPageIndex(a.id, false);
                else
                    dirty = true;
            } else {
                self.selectPageIndex(a.id, false);
            }
            break;
        }
        case ShellAction::RailSubItem: {
            if (cfg.localSearch && !foldedQ.empty()) {
                clearSearch(false);
                self.ensureSectionExpanded(pageIdx, a.key, true);
                pendingJump = a.key;
                break;
            }
            if (delegate.isFilterSubMenu(pageIdx)) {
                if (delegate.onFilterSubClick(pageIdx, a.key)) {
                    scrollT.jump(0.f);
                    dirty = true;
                }
                break;
            }
            if (isCrossPageSearch(delegate.pageCount(), !foldedQ.empty(), scope)) {
                scope = {false, pageIdx};
                dirty = true;
            }
            auto &st = sectionStates[size_t(pageIdx)][a.key];
            if (st.expanded && jumpedSectionKey == a.key) {
                self.setSectionExpanded(pageIdx, a.key, false, true);
                jumpedSectionKey.clear();
                jumpedSeen = false;
            } else {
                if (!st.expanded)
                    self.setSectionExpanded(pageIdx, a.key, true, true);
                st.flashStart = micros();
                jumpedSectionKey = a.key;
                jumpedSeen = false;
                jumpedStartUs = micros();
                self.scrollToSection(a.key, false);
            }
            dirty = true;
            break;
        }
        case ShellAction::BottomSlot: {
            auto it = bottomSlots.find(a.key);
            if (it != bottomSlots.end() && it->second.meta.onInvoke)
                it->second.meta.onInvoke();
            break;
        }
        case ShellAction::SectionHeader: {
            auto &st = sectionStates[size_t(pageIdx)][a.key];
            self.setSectionExpanded(pageIdx, a.key, !st.expanded, true);
            break;
        }
        case ShellAction::SearchGroupToggle: {
            if (collapsedSearchGroups.contains(a.id))
                collapsedSearchGroups.erase(a.id);
            else
                collapsedSearchGroups.insert(a.id);
            dirty = true;
            break;
        }
        case ShellAction::SearchGroupGoto: {
            const int n = delegate.pageCount();
            if (a.id >= 0 && a.id < n) {
                scope = {false, a.id};
                if (a.id != pageIdx)
                    self.selectPageIndex(a.id, false);
                if (editorOwner == EditorOwner::TopSearch)
                    releaseEditor();
                dirty = true;
            }
            break;
        }
        case ShellAction::SearchHitCard: {
            if (a.id >= 0 && a.id < int(flatCrossHits.size()))
                activateCrossHit(flatCrossHits[size_t(a.id)]);
            break;
        }
        default:
            break;
        }
    }

    void activateCrossHit(const SearchHit &hit) {
        const SearchHit copy = hit;
        clearSearch(false);
        const int n = delegate.pageCount();
        if (copy.pageIdx >= 0 && copy.pageIdx < n && copy.pageIdx != pageIdx)
            self.selectPageIndex(copy.pageIdx, false);
        if (!copy.sectionKey.empty())
            self.ensureSectionExpanded(pageIdx, copy.sectionKey, true);
        delegate.onJumpToHit(copy);
        if (!copy.sectionKey.empty())
            self.scrollToSection(copy.sectionKey, true);
        dirty = true;
        self.requestUpdate();
    }

    void prepare() {
        UiPhaseScope phaseScope(UiPhase::Layout);
        const bool reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
        col.reduce = reduce;
        col.look.reduce = reduce;
        const float revDur = max(1.f, settingsSlide * fabsf(reveal.to - reveal.from));
        moving = closing ? reveal.advance(revDur, reduce, Ease::InQuad)
                         : reveal.advance(revDur, reduce, Ease::OutQuint);

        // Animate scope strip reveal (0..1, 240ms OutQuint).
        const bool wantScope = !cfg.localSearch &&
            shouldShowScopeBand(delegate.pageCount(), editorOwner == EditorOwner::TopSearch, !foldedQ.empty(), scope);
        scopeReveal.target(wantScope ? 1.f : 0.f);
        if (scopeReveal.to != scopeReveal.current) {
            moving |= scopeReveal.advance(slowMs, reduce, Ease::OutQuint);
            dirty = true;
        }

        if (railW.to != railW.current) {
            moving |= railW.advance(scrollMs, reduce, Ease::OutQuint);
            dirty = true;
        }
        const bool crossModeNow = isCrossPageSearch(delegate.pageCount(), !foldedQ.empty(), scope);
        const auto currentPage = delegate.pageMeta(pageIdx);
        const bool isRetainedNow = !crossModeNow && currentPage.retainedBody;
        const bool hybrid = isRetainedNow && currentPage.immediateTail;
        if (scrollT.advance(maxScroll, reduce)) {
            moving = true;
            if (!isRetainedNow || (hybrid && (scrollT.current + float(self.height()) >= retainedHeight ||
                                              -immediateBody->y() + float(self.height()) >= retainedHeight)))
                dirty = true;
        }

        for (auto &t : railSubT) {
            if (t.to != t.current) {
                moving |= t.advance(slowMs, reduce, Ease::OutQuint);
                dirty = true;
            }
        }

        for (auto &[id, sl] : bottomSlots) {
            if (sl.slotT.to != sl.slotT.current) {
                moving |= sl.slotT.advance(slowMs, reduce, Ease::OutQuint);
                dirty = true;
            }
        }
        erase_if(bottomSlots, [](const auto &kv) { return kv.second.slotT.to <= 0.f && kv.second.slotT.current <= 0.005f; });

        if (pageIdx >= 0 && pageIdx < int(sectionStates.size())) {
            for (auto &[key, st] : sectionStates[size_t(pageIdx)]) {
                if (st.openT.to != st.openT.current) {
                    moving |= st.openT.advance(280.f, reduce, Ease::OutQuint);
                    if (!isRetainedNow || hybrid)
                        dirty = true;
                }
                if (st.chevronT.to != st.chevronT.current) {
                    moving |= st.chevronT.advance(220.f, reduce, Ease::OutQuint);
                    if (!isRetainedNow || hybrid)
                        dirty = true;
                }
                if (st.flashStart) {
                    if (elapsed(st.flashStart) < clickFlashDuration) {
                        moving = true;
                        if (!isRetainedNow || hybrid)
                            dirty = true;
                    } else {
                        st.flashStart = 0;
                        if (!isRetainedNow || hybrid)
                            dirty = true;
                    }
                }
            }
        }

        delegate.onPrepareBegin(moving, dirty);

        auto &renderer = self.renderTarget().renderer();
        if (dirty) {
            rebuild(renderer);
        } else if (isRetainedNow) {
            // Retained pages animate smoothly every frame without tearing down nodes.
            const float topChromeH = currentTopChromeH();
            const float viewH = max(1.f, float(self.height()) - topChromeH);
            const float height =
                delegate.layoutRetainedPage(pageIdx, *retainedHost, renderer, viewH, scrollT.current, foldedQ, moving);
            if (hybrid) {
                sectionMetrics.insert(sectionMetrics.end(), tailMetrics.begin(), tailMetrics.end());
                if (height != retainedHeight)
                    dirty = moving = true;
                immediateBody->setPosition(0.f, -round(scrollT.current));
            }
            const float totalLen = height + tailHeight;
            maxScroll = max(0.f, totalLen - viewH);
            if (scrollT.current > maxScroll || scrollT.to > maxScroll || scrollT.current < 0.f || scrollT.to < 0.f)
                moving = true;
            place(*retainedHost, 0.f, -round(scrollT.current), kContentW, max(viewH, totalLen));
            recomputeViewportSections(viewH);
            if (syncAndAdvanceRailSubTweens(reduce, moving))
                rebuildRail(renderer, float(self.height()));
        } else {
            const float topChromeH = currentTopChromeH();
            const float viewH = max(1.f, float(self.height()) - topChromeH);
            recomputeViewportSections(viewH);
            if (syncAndAdvanceRailSubTweens(reduce, moving))
                rebuildRail(renderer, float(self.height()));
        }

        if (!contentNode || !railNode)
            return;

        syncInputRegion();

        const float W = float(self.width()), H = float(self.height());
        const float p = reduce ? (closing ? 0.f : 1.f) : reveal.current;
        const float rw = round(railW.current);
        const auto rev = computeRevealLayout(cfg.edge, W, rw, kContentW, p);
        railNode->setPosition(round(rev.railX), 0.f);
        contentNode->setPosition(round(rev.contentX), 0.f);
        syncScreenCorners(W, H);

        const float topChromeH = currentTopChromeH();
        const float viewH = max(1.f, H - topChromeH);
        layoutTopChrome(renderer, topChromeH);

        // 600ms stagger wave on page switches.
        if (waveT.current < 1.f) {
            const float age = elapsed(waveT.start);
            const float nextP = reduce ? 1.f : unit(age / settingsSlide);
            waveT.current = nextP;
            if (nextP < 1.f)
                moving = true;
            const float signX = cfg.edge == Edge::Right ? 20.f : -20.f;
            for (const auto &ws : waveSlots) {
                const float e = staggerEase(nextP, ws.slot);
                const float dx = reduce ? 0.f : signX * (1.f - e);
                const float dy = reduce ? 0.f : float(pageSlideSign) * 28.f * (1.f - e);
                ws.node->setOpacity(e);
                ws.node->setPosition(round(ws.baseX + dx), round(ws.baseY + dy));
            }
        }

        if (railMark)
            moving |= railTrail.paint(*railMark, 4.f, 24.f, 4.f, true, col.look.light);

        if (!spinNodes.empty() && !reduce) {
            const float angle = fmodf(elapsed(spinStart) * 0.001f, 1.f) * 6.2831853f;
            for (auto *sp : spinNodes)
                sp->setRotation(angle);
            moving = true;
        }

        delegate.updateOverlays(topChromeH, viewH, moving);

        // Shell region hover, press scale & click flashes.
        const auto *hovered = hitShell();
        for (auto &reg : regions) {
            reg.level.target(hovered == &reg ? 1.f : 0.f);
            moving |= reg.level.advance(fast, reduce);
            reg.hover->setOpacity(reg.level.current);
            if (reg.pressNode) {
                reg.pressT.target(!reduce && pressed == reg.action ? 0.985f : 1.f);
                moving |= reg.pressT.advance(fast, reduce);
                reg.pressNode->setScale(reg.pressT.current);
            }
            if (!reduce && !closing && flash == reg.action && elapsed(flashStart) < clickFlashDuration) {
                if (!reg.pulse.wash)
                    reg.pulse.mount(*reg.overlay, col.look, reg.radius);
                reg.pulse.start = flashStart;
                moving |= reg.pulse.draw(reg.hover->x(), reg.hover->y(), reg.rect.w, reg.rect.h);
            } else if (reg.pulse.start) {
                reg.pulse.cancel();
            }
        }

        if (closing && !moving && reveal.current <= 0.001f)
            finished = true;
        self.requestRedraw();
    }

    void handleWheel(const PointerEvent &e) {
        if (e.axisSource == WL_POINTER_AXIS_SOURCE_WHEEL && e.time && abs(e.axisValue120) == 120) {
            if (e.time == lastWheel && e.axisValue120 == lastWheelDetent)
                return;
            lastWheel = e.time;
            lastWheelDetent = e.axisValue120;
        }
        InputArea::PointerData data{.axisSource = e.axisSource,
                                    .axisValue = e.axisValue,
                                    .axisDiscrete = e.axisDiscrete,
                                    .axisValue120 = e.axisValue120,
                                    .axisLines = e.axisLines};
        float delta = data.scrollDelta(40.f);
        if (delta == 0.f) {
            auto raw = e.axisValue120 ? e.axisValue120 : e.axisValue;
            if (!raw)
                return;
            delta = (raw > 0 ? 1.f : -1.f) * 80.f;
        }

        if (railOverflow > 0.f && railNode && e.sx >= railNode->x() && e.sx < railNode->x() + railNode->width()) {
            railScroll = clamp(railScroll + delta, 0.f, railOverflow);
            dirty = true;
            self.requestUpdate();
            return;
        }
        const float cx = contentNode ? contentNode->x() : 0.f;
        const float topChromeH = currentTopChromeH();
        if (!isCrossPageSearch(delegate.pageCount(), !foldedQ.empty(), scope) &&
            delegate.handleWheel(delta, e.sx, e.sy, cx, topChromeH)) {
            self.requestUpdate();
            return;
        }

        // osu!lazer (osu-framework ScrollContainer) two-stage exponential scroll & overscroll.
        const bool isPrecise =
            e.axisSource == WL_POINTER_AXIS_SOURCE_FINGER || e.axisSource == WL_POINTER_AXIS_SOURCE_CONTINUOUS;
        const double decay = isPrecise ? LazerScroll::kDecayPrecise : LazerScroll::kDecayScroll;
        scrollT.scrollTo(scrollT.to + delta, col.reduce, decay, maxScroll, true);
        self.requestUpdate();
    }

    int hitScopeChip(float localX, float sy) const {
        const float topChromeH = currentTopChromeH();
        if (scopeBand->visible() && sy >= kTitleBandH && sy < topChromeH) {
            for (const auto &c : scopeChips)
                if (localX >= c.x && localX < c.x + c.w)
                    return c.pageIdx;
        }
        return -2;
    }

    void handlePointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        if (closing || finished)
            return;
        px = e.sx;
        py = e.sy;

        if (e.type == P::Leave) {
            px = py = -1.f;
            pressed.reset();
            reorder = {};
            downScopeChip = -2;
            downClearSearch = false;
            editingSearchPointer = false;
            dispatch.pointerLeave();
            delegate.onPointerLeave();
            self.requestUpdate();
            return;
        }

        if (e.type == P::Enter)
            dispatch.pointerEnter(e.sx, e.sy, e.serial);
        if (e.type == P::Motion)
            dispatch.pointerMotion(e.sx, e.sy, e.serial);

        if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
            handleWheel(e);
            return;
        }
        if (e.type == P::Button && e.pressed)
            host.yieldOtherSidebarEditor(self.wlSurface());

        const float cx = contentNode ? contentNode->x() : 0.f;
        const float localX = e.sx - cx;
        const float topChromeH = currentTopChromeH();
        const float viewH = max(1.f, float(self.height()) - topChromeH);
        const bool onContent = contentNode && localX >= 0.f && localX < kContentW && e.sy >= 0.f && e.sy < float(self.height());

        // Active search input pointer drag (selection/caret).
        if (editingSearchPointer) {
            dispatch.pointerButton(e.sx, e.sy, e.button, e.pressed, e.serial, e.time, e.touch);
            if (e.type == P::Button && !e.pressed)
                editingSearchPointer = false;
            self.requestUpdate();
            return;
        }

        // Top chrome (search band + scope strip).
        if (onContent && e.sy < topChromeH && e.type == P::Button && e.button == BTN_LEFT) {
            const bool hasQ = !searchInput->value().empty();
            const bool overClear = hasQ && localX >= kContentW - 36.f && localX <= kContentW - 4.f && e.sy >= 10.f && e.sy <= 42.f;
            const int chip = hitScopeChip(localX, e.sy);
            if (e.pressed) {
                if (overClear) {
                    downClearSearch = true;
                } else if (chip != -2) {
                    downScopeChip = chip;
                } else if (e.sy < kTitleBandH) {
                    focusSearch();
                    editingSearchPointer = true;
                    dispatch.pointerButton(e.sx, e.sy, e.button, e.pressed, e.serial, e.time, e.touch);
                }
            } else {
                const bool wasClear = exchange(downClearSearch, false);
                const int wasChip = exchange(downScopeChip, -2);
                if (wasClear && overClear) {
                    clearSearch(true);
                } else if (wasChip != -2 && wasChip == chip) {
                    for (auto &c : scopeChips)
                        if (c.pageIdx == chip)
                            c.flash.restart(col.reduce);
                    if (chip < 0) {
                        scope.all = true;
                        scrollT.jump(0.f);
                        dirty = true;
                    } else {
                        scope = {false, chip};
                        if (chip != pageIdx)
                            self.selectPageIndex(chip, false);
                        else {
                            scrollT.jump(0.f);
                            dirty = true;
                        }
                    }
                    // Keep search focused if user was focusing search so they can type immediately.
                    if (editorOwner == EditorOwner::TopSearch)
                        focusSearch();
                }
            }
            self.requestUpdate();
            return;
        }

        // Reorder drag in motion.
        if (e.type == P::Motion && reorder.active) {
            if (!reorder.dragging && fabsf(py - reorder.startY) >= 6.f) {
                reorder.dragging = true;
                dirty = true;
            }
            if (reorder.dragging) {
                auto &order = sectionOrders[size_t(reorder.page)];
                auto it = ranges::find(order, reorder.key);
                if (it != order.end() && order.size() > 1) {
                    const int curIdx = int(it - order.begin());
                    int targetIdx = curIdx;
                    if (reorder.fromRail) {
                        targetIdx =
                            clamp(int(floor((py - reorder.subColTopY) / railPitch)), 0, int(order.size()) - 1);
                    } else {
                        const float contentY = (py - topChromeH) + scrollT.current;
                        for (const auto &m : sectionMetrics) {
                            if (contentY >= m.topY && contentY <= m.bottomY) {
                                auto mit = ranges::find(order, m.key);
                                if (mit != order.end())
                                    targetIdx = int(mit - order.begin());
                                break;
                            }
                        }
                    }
                    if (targetIdx != curIdx && delegate.isTailSection(reorder.page, reorder.key) ==
                                                   delegate.isTailSection(reorder.page, order[size_t(targetIdx)])) {
                        string moved = order[size_t(curIdx)];
                        order.erase(order.begin() + curIdx);
                        order.insert(order.begin() + targetIdx, std::move(moved));
                        saveSectionLayout();
                        dirty = true;
                    }
                }
            }
            self.requestUpdate();
            return;
        }

        const auto *h = hitShell();
        if (e.type == P::Button && e.button == BTN_LEFT) {
            if (e.pressed) {
                downClearSearch = false;
                downScopeChip = -2;
                if (h) {
                    if (editorOwner == EditorOwner::TopSearch)
                        releaseEditor();
                    pressed = h->action;
                    if (h->action.type == ShellAction::SectionHeader && h->action.id != 0 &&
                        delegate.isSectionOrderPersisted(pageIdx) && localX >= (kSectionSurfaceW - 26.f)) {
                        reorder = {true, false, false, pageIdx, h->action.key, py, 0.f};
                    } else if (h->action.type == ShellAction::RailSubItem &&
                               delegate.isSectionOrderPersisted(pageIdx)) {
                        reorder = {true, true, false, pageIdx, h->action.key, py, reorder.subColTopY};
                    }
                    self.requestUpdate();
                    return;
                }
            } else {
                const bool wasReordering = reorder.active && reorder.dragging;
                if (wasReordering) {
                    saveSectionLayout();
                    reorder = {};
                    pressed.reset();
                    dirty = true;
                    self.requestUpdate();
                    return;
                }
                reorder = {};
                if (pressed) {
                    const auto startAct = *pressed;
                    pressed.reset();
                    if (h && h->action == startAct)
                        invokeShell(startAct);
                    self.requestUpdate();
                    return;
                }
            }
        }

        // Delegate content-area pointer events when not in cross-page search view.
        if (!isCrossPageSearch(delegate.pageCount(), !foldedQ.empty(), scope)) {
            if (e.type == P::Button && e.button == BTN_LEFT && e.pressed && editorOwner == EditorOwner::TopSearch &&
                onContent && e.sy >= topChromeH) {
                releaseEditor();
            }
            delegate.handlePointer(e, cx, topChromeH, viewH);
        }
        self.requestUpdate();
    }

    void handleKey(const KeyboardEvent &e) {
        if (closing || finished)
            return;

        // Escape uses the exact 7-level cascade.
        if (e.pressed && e.sym == XKB_KEY_Escape) {
            const bool imeComp = (editorOwner == EditorOwner::TopSearch && searchInput->composing()) ||
                                 (editorOwner == EditorOwner::DispatcherField && activeFieldInput &&
                                  activeFieldInput->composing());
            const EscapeContext ctx{
                .imeComposing = imeComp,
                .inlineFieldFocused =
                    editorOwner == EditorOwner::DispatcherField || editorOwner == EditorOwner::LegacyPageClient ||
                    delegate.hasInlineEditor(),
                .dropdownOpen = delegate.hasDropdownOpen(),
                .subDrawerOrConfirmOpen = delegate.hasSubDrawerOrConfirmOpen(),
                .hasQuery = !foldedQ.empty(),
                .searchFocused = editorOwner == EditorOwner::TopSearch,
            };
            switch (resolveEscape(ctx)) {
            case EscapeAction::IgnoreIme:
                dispatch.keyEvent(e.sym, e.utf32, e.modifiers, e.pressed, e.preedit);
                break;
            case EscapeAction::ExitInlineField:
                delegate.exitInlineEditor();
                if (editorOwner == EditorOwner::DispatcherField || editorOwner == EditorOwner::LegacyPageClient)
                    releaseEditor();
                break;
            case EscapeAction::DismissDropdown:
                delegate.dismissDropdown();
                break;
            case EscapeAction::CloseSubDrawer:
                delegate.closeSubDrawerOrConfirm();
                break;
            case EscapeAction::ClearSearchQuery:
                clearSearch(editorOwner == EditorOwner::TopSearch);
                break;
            case EscapeAction::BlurSearch:
                scope = initialScope();
                releaseEditor();
                break;
            case EscapeAction::CloseSidebar:
                if (!e.repeat)
                    self.hide();
                break;
            }
            self.requestUpdate();
            return;
        }

        // Delegate legacy inline text fields or DispatcherField editors first.
        if (editorOwner == EditorOwner::LegacyPageClient) {
            if (delegate.handleKey(e)) {
                self.requestUpdate();
                return;
            }
        }
        if (editorOwner == EditorOwner::DispatcherField) {
            if (!delegate.handleKey(e))
                dispatch.keyEvent(e.sym, e.utf32, e.modifiers, e.pressed, e.preedit);
            self.requestUpdate();
            return;
        }

        // Global shortcuts when not typing in an inline page field.
        if (e.pressed && !searchInput->composing()) {
            const bool ctrl = (e.modifiers & KeyMod::Ctrl) != 0;
            if (ctrl && (e.sym == XKB_KEY_f || e.sym == XKB_KEY_F)) {
                focusSearch();
                return;
            }
            if (editorOwner == EditorOwner::None && !ctrl && e.sym == XKB_KEY_slash) {
                focusSearch();
                return;
            }
            if (ctrl && e.sym >= XKB_KEY_1 && e.sym <= XKB_KEY_9) {
                const int idx = int(e.sym - XKB_KEY_1);
                const int n = delegate.pageCount();
                if (n >= 2 && idx < n) {
                    if (!foldedQ.empty())
                        scope = {false, idx};
                    self.selectPageIndex(idx, false);
                    return;
                }
                if (n == 1 && idx < int(sectionOrders[0].size())) {
                    const string &sk = sectionOrders[0][size_t(idx)];
                    self.ensureSectionExpanded(0, sk, true);
                    self.scrollToSection(sk, true);
                    return;
                }
            }
        }

        // Cross-page search Up/Down/Enter navigation.
        if (isCrossPageSearch(delegate.pageCount(), !foldedQ.empty(), scope) && e.pressed && !searchInput->composing()) {
            const bool enterKey = e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter;
            if ((e.sym == XKB_KEY_Down || e.sym == XKB_KEY_Up) && !flatCrossHits.empty()) {
                const int dir = e.sym == XKB_KEY_Up ? -1 : 1;
                const int cnt = int(flatCrossHits.size());
                crossHighlight = crossHighlight < 0 ? (dir > 0 ? 0 : cnt - 1) : (crossHighlight + cnt + dir) % cnt;
                dirty = true;
                self.requestUpdate();
                return;
            }
            if (enterKey && !e.repeat && !flatCrossHits.empty()) {
                const int idx = crossHighlight >= 0 ? crossHighlight : 0;
                activateCrossHit(flatCrossHits[size_t(idx)]);
                return;
            }
        }

        // Active TopSearch typing goes directly to InputDispatcher.
        if (editorOwner == EditorOwner::TopSearch) {
            if (e.pressed && !searchInput->composing() && !isCrossPageSearch(delegate.pageCount(), !foldedQ.empty(), scope)) {
                if (delegate.handleKey(e)) {
                    self.requestUpdate();
                    return;
                }
            }
            dispatch.keyEvent(e.sym, e.utf32, e.modifiers, e.pressed, e.preedit);
            self.requestUpdate();
            return;
        }

        // Unfocused page navigation (delegate first, then default Up/Down page cycling on multi-page sidebars).
        if (delegate.handleKey(e)) {
            self.requestUpdate();
            return;
        }
        if (!cfg.localSearch && e.pressed && delegate.pageCount() >= 2 && (e.sym == XKB_KEY_Up || e.sym == XKB_KEY_Down)) {
            const int dir = e.sym == XKB_KEY_Up ? -1 : 1;
            const int n = delegate.pageCount();
            self.selectPageIndex((pageIdx + n + dir) % n, false);
        }
    }
};

// --- SidebarShell Public API ---

SidebarShell::SidebarShell(Controls &host, WaylandConnection &wayland, RenderContext &context, ShellConfig config,
                           SidebarDelegate &delegate, wl_output *target)
    : Surface(wayland), d(make_unique<Impl>(*this, host, std::move(config), delegate, target)) {
    setRenderContext(&context);
    setSceneRoot(&d->root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) { d->prepare(); });
    setConfigureCallback([this](uint32_t w, uint32_t h) {
        trace("sidebar_configure", "edge=%s width=%u height=%u scale=%.3f",
              d->cfg.edge == Edge::Left ? "left" : "right", w, h, effectiveBufferScale());
        refresh();
    });
    setScaleChangedCallback([this](float) { refresh(); });
}

SidebarShell::~SidebarShell() {
    d->dispatch.setFocus(nullptr);
    d->dispatch.setSceneRoot(nullptr);
    setSceneRoot(nullptr);
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (d->role)
        zwlr_layer_surface_v1_destroy(d->role);
}

bool SidebarShell::initialize() {
    if (!createWlSurface())
        return false;
    d->role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, d->output,
                                                    ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, d->cfg.layerNamespace.c_str());
    if (!d->role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(s, serial);
            static_cast<SidebarShell *>(p)->onConfigure(w, h);
        },
        [](void *p, zwlr_layer_surface_v1 *) { static_cast<SidebarShell *>(p)->d->finished = true; }};
    zwlr_layer_surface_v1_add_listener(d->role, &listener, this);

    const uint32_t surfW = uint32_t(lround(d->cfg.innerReserveW + kContentW + kRailExpandedW));
    const uint32_t anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                            (d->cfg.edge == Edge::Left ? ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT
                                                       : ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(d->role, surfW, 0);
    zwlr_layer_surface_v1_set_anchor(d->role, anchor);
    zwlr_layer_surface_v1_set_exclusive_zone(d->role, -1);

    const int edgeMargin = d->host.config.height + d->host.config.margin;
    const bool bot = d->host.config.bottom;
    d->insetTop = bot ? 0 : edgeMargin;
    d->insetBottom = bot ? edgeMargin : 0;
    zwlr_layer_surface_v1_set_margin(d->role, d->insetTop, 0, d->insetBottom, 0);
    zwlr_layer_surface_v1_set_keyboard_interactivity(d->role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);

    d->dispatch.setSceneRoot(&d->root);
    d->dispatch.setTextInputContext(m_surface, m_connection.textInputService(), true);
    d->dispatch.setCursorShapeCallback(
        [this](uint32_t serial, uint32_t shape) { m_connection.setCursorShape(serial, shape); });

    setRunning(true);
    wl_surface_commit(m_surface);
    return true;
}

void SidebarShell::setInsets(int top, int bottom) {
    if (d->insetTop == top && d->insetBottom == bottom)
        return;
    d->insetTop = top;
    d->insetBottom = bottom;
    if (d->role && m_surface) {
        zwlr_layer_surface_v1_set_margin(d->role, d->insetTop, 0, d->insetBottom, 0);
        wl_surface_commit(m_surface);
        refresh();
    }
}

void SidebarShell::onFrameCallbackDone() {
    if (d->moving)
        requestUpdate();
}

wl_output *SidebarShell::targetOutput() const { return d->output; }
Edge SidebarShell::edge() const { return d->cfg.edge; }
bool SidebarShell::isClosing() const { return d->closing; }
bool SidebarShell::isFinished() const { return d->finished; }
int SidebarShell::activePageIndex() const { return d->pageIdx; }
string_view SidebarShell::activePageKey() const {
    static thread_local string buf;
    buf = d->delegate.pageMeta(d->pageIdx).key;
    return buf;
}
bool SidebarShell::isOpenPage(string_view key) const {
    return !d->closing && !d->finished && d->delegate.pageMeta(d->pageIdx).key == key;
}
int SidebarShell::pageIndexOf(string_view key) const {
    const int n = d->delegate.pageCount();
    for (int i = 0; i < n; ++i)
        if (d->delegate.pageMeta(i).key == key)
            return i;
    return 0;
}

void SidebarShell::open(string_view pageKey) {
    d->pageIdx = pageIndexOf(pageKey);
    d->railScroll = 0.f;
    d->pendingJump.clear();
    d->closing = d->finished = false;
    d->scrollT.jump(0.f);
    d->searchInput->setValue("");
    d->searchCaret.reset();
    d->rawQuery.clear();
    d->foldedQ.clear();
    d->searchCacheDirty = true;
    d->crossHighlight = -1;
    d->collapsedSearchGroups.clear();
    d->scope = d->initialScope();
    d->scopeReveal.jump(0.f);
    for (int i = 0; i < int(d->collapseStores.size()); ++i) {
        d->collapseStores[size_t(i)].clearSearchOverrides();
        d->syncSectionTweensFromCollapse(i);
    }
    d->releaseEditor();
    d->railSubSnap = true;
    d->waveT.jump(1.f);
    for (int i = 0; i < int(d->railSubT.size()); ++i)
        d->railSubT[size_t(i)].jump(i == d->pageIdx ? 1.f : 0.f);
    d->snapBottomSlotsForOpen();
    d->reveal.jump(0.f);
    d->reveal.target(1.f);
    d->lastInputBounds = {};
    d->syncKeyboardMode();
    d->syncInputRegion();
    d->delegate.onOpen(d->pageIdx);
    if (d->role && m_surface)
        wl_surface_commit(m_surface);
    trace("sidebar_open", "edge=%s page=%s", d->cfg.edge == Edge::Left ? "left" : "right",
          d->delegate.pageMeta(d->pageIdx).key.c_str());
    refresh();
}

void SidebarShell::selectPage(string_view pageKey) {
    const int next = pageIndexOf(pageKey);
    if (d->closing) {
        open(pageKey);
        return;
    }
    if (next != d->pageIdx)
        selectPageIndex(next, false);
}

void SidebarShell::selectPageIndex(int next, bool clearSearchFlag) {
    const int n = d->delegate.pageCount();
    if (next < 0 || next >= n)
        return;
    if ((clearSearchFlag || d->cfg.localSearch) && !d->foldedQ.empty())
        d->clearSearch(false);
    const int old = d->pageIdx;
    d->pageSlideSign = next >= old ? 1 : -1;
    d->pageIdx = next;
    d->railScroll = 0.f;
    d->pendingJump.clear();
    if (d->foldedQ.empty() && d->editorOwner != EditorOwner::TopSearch)
        d->scope = d->initialScope();
    if (d->editorOwner != EditorOwner::TopSearch)
        d->releaseEditor();
    d->scrollT.jump(0.f);
    d->jumpedSectionKey.clear();
    d->jumpedSeen = false;
    d->railSubSnap = true;
    d->waveT.jump(d->col.reduce ? 1.f : 0.f);
    d->waveT.start = micros();
    d->waveT.target(1.f);
    for (int i = 0; i < int(d->railSubT.size()); ++i)
        d->railSubT[size_t(i)].target(i == d->pageIdx ? 1.f : 0.f);
    d->delegate.onPageSwitched(old, next);
    d->syncBottomSlots();
    d->dirty = true;
    requestUpdate();
}

void SidebarShell::hide() {
    if (d->closing)
        return;
    d->closing = true;
    d->pressed.reset();
    d->reorder = {};
    d->downScopeChip = -2;
    d->downClearSearch = false;
    d->editingSearchPointer = false;
    d->releaseEditor();
    m_connection.stopKeyRepeat();
    d->delegate.onClose();
    d->syncKeyboardMode();
    d->syncInputRegion();
    d->reveal.target(0.f);
    trace("sidebar_closing", "edge=%s", d->cfg.edge == Edge::Left ? "left" : "right");
    requestUpdate();
}

void SidebarShell::refresh() {
    d->searchCacheDirty = true;
    d->dirty = true;
    requestUpdate();
}

void SidebarShell::markDirty() {
    d->dirty = true;
    requestUpdate();
}

void SidebarShell::setKeyboardFocused(bool focused) {
    d->keyboardFocused = focused;
    if (!focused && d->editorOwner != EditorOwner::None) {
        // Release active editor focus when compositor takes keyboard away.
        d->releaseEditor();
    }
}

long long SidebarShell::due() const { return d->closing ? 0 : d->delegate.extraDue(); }
void SidebarShell::tick() {
    if (!d->closing)
        d->delegate.extraTick();
}
void SidebarShell::pointer(const PointerEvent &e) { d->handlePointer(e); }
void SidebarShell::keyboard(const KeyboardEvent &e) { d->handleKey(e); }

string_view SidebarShell::foldedQuery() const { return d->foldedQ; }
bool SidebarShell::hasQuery() const { return !d->foldedQ.empty(); }
bool SidebarShell::inCrossPageSearch() const {
    return isCrossPageSearch(d->delegate.pageCount(), !d->foldedQ.empty(), d->scope);
}
void SidebarShell::filterSettings(string_view query) {
    d->searchInput->setValue(string(query));
    d->onSearchTextChanged(string(query));
}
void SidebarShell::clearSearch(bool keepFocus) { d->clearSearch(keepFocus); }
void SidebarShell::focusSearch() { d->focusSearch(); }

InputDispatcher &SidebarShell::dispatcher() { return d->dispatch; }
SidebarShell::EditorOwner SidebarShell::editorOwner() const { return d->editorOwner; }
void SidebarShell::focusDispatcherField(Input *field) { d->focusDispatcherField(field); }
void SidebarShell::claimLegacyEditor() { d->claimLegacyEditor(); }
void SidebarShell::releaseEditor() { d->releaseEditor(); }
void SidebarShell::syncKeyboardMode() { d->syncKeyboardMode(); }

const SidebarColors &SidebarShell::colors() const { return d->col; }
Controls &SidebarShell::controls() { return d->host; }
const Controls &SidebarShell::controls() const { return d->host; }
Node &SidebarShell::rootNode() { return d->root; }
Node *SidebarShell::contentNode() const { return d->contentNode; }
float SidebarShell::topChromeHeight() const { return d->currentTopChromeH(); }
int SidebarShell::topInset() const { return d->insetTop; }
float SidebarShell::scrollY() const { return d->scrollT.current; }
float SidebarShell::scrollTargetY() const { return d->scrollT.to; }
float SidebarShell::maxScrollY() const { return d->maxScroll; }

void SidebarShell::setScrollTarget(float y, bool instant) {
    const float clamped = clamp(y, 0.f, max(0.f, d->maxScroll));
    if (d->delegate.pageMeta(d->pageIdx).immediateTail)
        d->dirty = true;
    if (instant)
        d->scrollT.jump(clamped);
    else
        d->scrollT.scrollTo(clamped, d->col.reduce, LazerScroll::kDecayJump, d->maxScroll, false);
    requestUpdate();
}

void SidebarShell::setScrollFollowBottom(float bottomY, float /*viewH*/) {
    d->followBottom = bottomY;
    d->hasFollowBottom = true;
}

float SidebarShell::pointerX() const { return d->px; }
float SidebarShell::pointerY() const { return d->py; }
void SidebarShell::registerWave(Node *node, float x, float y) {
    d->waveSlots.push_back({node, x, y, d->waveSlotCounter++});
}
void SidebarShell::registerSpinner(Node *node) {
    if (!node)
        return;
    d->spinNodes.push_back(node);
    if (!d->spinStart)
        d->spinStart = micros();
}
void SidebarShell::addSpinner(Node &parent, float x, float y, float size) {
    registerSpinner(ui_controls::addSpinner(parent, x, y, size, d->col.look));
}
void SidebarShell::toggleRail() {
    d->railExpanded = !d->railExpanded;
    d->railW.target(d->railExpanded ? kRailExpandedW : kRailCollapsedW);
    d->saveRailExpanded();
    requestUpdate();
}

const vector<string> &SidebarShell::sectionOrder(int pageIdx) const {
    static const vector<string> empty;
    if (pageIdx < 0 || pageIdx >= int(d->sectionOrders.size()))
        return empty;
    return d->sectionOrders[size_t(pageIdx)];
}

bool SidebarShell::isSectionExpanded(int pageIdx, string_view key) const {
    if (pageIdx < 0 || pageIdx >= int(d->sectionStates.size()))
        return true;
    const auto &m = d->sectionStates[size_t(pageIdx)];
    if (auto it = m.find(string(key)); it != m.end())
        return it->second.expanded;
    return true;
}

bool SidebarShell::isSectionUserCollapsed(int pageIdx, string_view key) const {
    if (pageIdx < 0 || pageIdx >= int(d->collapseStores.size()))
        return false;
    return d->collapseStores[size_t(pageIdx)].isUserCollapsed(key);
}

float SidebarShell::sectionOpenFrac(int pageIdx, string_view key) const {
    if (pageIdx < 0 || pageIdx >= int(d->sectionStates.size()))
        return 1.f;
    const auto &m = d->sectionStates[size_t(pageIdx)];
    if (auto it = m.find(string(key)); it != m.end())
        return it->second.openT.current;
    return 1.f;
}

float SidebarShell::sectionChevronFrac(int pageIdx, string_view key) const {
    if (pageIdx < 0 || pageIdx >= int(d->sectionStates.size()))
        return 0.f;
    const auto &m = d->sectionStates[size_t(pageIdx)];
    if (auto it = m.find(string(key)); it != m.end())
        return it->second.chevronT.current;
    return 0.f;
}

long long SidebarShell::sectionFlashStart(int pageIdx, string_view key) const {
    if (pageIdx < 0 || pageIdx >= int(d->sectionStates.size()))
        return 0;
    const auto &m = d->sectionStates[size_t(pageIdx)];
    if (auto it = m.find(string(key)); it != m.end())
        return it->second.flashStart;
    return 0;
}

void SidebarShell::clearSectionFlash(int pageIdx, string_view key) {
    if (pageIdx < 0 || pageIdx >= int(d->sectionStates.size()))
        return;
    d->sectionStates[size_t(pageIdx)][string(key)].flashStart = 0;
}

void SidebarShell::setSectionExpanded(int pageIdx, string_view key, bool expanded, bool persist) {
    if (pageIdx < 0 || pageIdx >= int(d->sectionStates.size()))
        return;
    const string sk(key);
    auto &st = d->sectionStates[size_t(pageIdx)][sk];
    if (!expanded)
        d->delegate.onSectionCollapsed(pageIdx, key);
    st.expanded = expanded;
    st.openT.target(expanded ? 1.f : 0.f);
    st.chevronT.target(expanded ? 0.f : 1.f);
    if (persist) {
        d->collapseStores[size_t(pageIdx)].setUserExpanded(key, expanded);
        d->saveCollapsedSections();
    }
    d->dirty = true;
    requestUpdate();
}

void SidebarShell::ensureSectionExpanded(int pageIdx, string_view key, bool flash) {
    if (pageIdx < 0 || pageIdx >= int(d->sectionStates.size()))
        return;
    const string sk(key);
    auto &st = d->sectionStates[size_t(pageIdx)][sk];
    if (!st.expanded || d->collapseStores[size_t(pageIdx)].isUserCollapsed(key))
        setSectionExpanded(pageIdx, key, true, true);
    if (flash)
        st.flashStart = micros();
}

void SidebarShell::setSectionSearchMatched(int pageIdx, string_view key, bool matched) {
    if (pageIdx < 0 || pageIdx >= int(d->collapseStores.size()))
        return;
    d->collapseStores[size_t(pageIdx)].setSearchMatched(key, matched);
    const bool eff = d->collapseStores[size_t(pageIdx)].isEffectivelyExpanded(key, true);
    auto &st = d->sectionStates[size_t(pageIdx)][string(key)];
    if (st.expanded != eff) {
        st.expanded = eff;
        st.openT.target(eff ? 1.f : 0.f);
        st.chevronT.target(eff ? 0.f : 1.f);
        d->moving = true;
    }
}

void SidebarShell::scrollToSection(string_view key, bool flash) {
    if (flash && d->pageIdx >= 0 && d->pageIdx < int(d->sectionStates.size()))
        d->sectionStates[size_t(d->pageIdx)][string(key)].flashStart = micros();
    for (const auto &m : d->sectionMetrics) {
        if (m.key == key) {
            setScrollTarget(max(0.f, m.topY - (d->cfg.localSearch ? 0.f : 8.f)), false);
            return;
        }
    }
}

void SidebarShell::setSectionMetrics(vector<SectionMetric> metrics) { d->sectionMetrics = std::move(metrics); }

bool SidebarShell::isDraggingSection(int pageIdx, string_view key) const {
    return d->reorder.dragging && !d->reorder.fromRail && d->reorder.page == pageIdx && d->reorder.key == key;
}

void SidebarShell::beginHeaderReorder(int pageIdx, string_view key, float startY) {
    if (!d->delegate.isSectionOrderPersisted(pageIdx))
        return;
    d->reorder = {true, false, false, pageIdx, string(key), startY, 0.f};
}

void SidebarShell::cancelReorder() { d->reorder = {}; }

SectionBuild SidebarShell::beginSection(Node &parent, Renderer &r, float y, string_view key, string_view title,
                                        string_view iconRel, string_view summary, optional<Color> summaryCol,
                                        bool summaryMono, bool draggable, float &originX, float &originY) {
    auto &st = d->sectionStates[size_t(d->pageIdx)][string(key)];
    const bool expanded = st.expanded;
    const bool isDragging = isDraggingSection(d->pageIdx, key);
    const auto meta = d->delegate.pageMeta(d->pageIdx);
    const float topChromeH = d->currentTopChromeH();

    auto *sec = child<Node>(parent);
    place(*sec, kSectionSurfaceX, y, kSectionSurfaceW, kSectionHeaderH);
    if (isDragging) {
        sec->setZIndex(20);
        sec->setOpacity(0.94f);
    }

    auto *surf = box(*sec, d->col.sectionBg, 0.f);
    if (isDragging)
        surf->setBorder(d->col.accent, 1.f);
    place(*surf, 0.f, 0.f, kSectionSurfaceW, kSectionHeaderH);

    const float savedOx = originX, savedOy = originY;
    const float headerScreenY = topChromeH - d->scrollT.current + y;

    if (isDragging)
        place(*box(*sec, d->col.selectedFill, 0.f), 0.f, 0.f, kSectionSurfaceW, kSectionHeaderH);
    d->addShellAction(*sec, {0.f, 0.f, kSectionSurfaceW, kSectionHeaderH},
                      {ShellAction::SectionHeader, draggable ? 1 : 0, 0, string(key)}, 0.f, ShellRegion::Body,
                      kSectionSurfaceX, headerScreenY);

    const float colorT = isDragging ? 1.f : clamp(st.openT.current, 0.f, 1.f);
    if (!iconRel.empty()) {
        sidebarSvg(*sec, r, iconRel, sectionHeaderIconSize, lerpColor(d->col.secondary, d->col.accent, colorT))
            ->setPosition(sectionHeaderInset, round((kSectionHeaderH - sectionHeaderIconSize) * 0.5f));
    }

    float rightEdge = kSectionSurfaceW - 2.f;
    if (draggable) {
        const float gx0 = kSectionSurfaceW - 2.f - 15.f;
        const float gy0 = round((kSectionHeaderH - 10.f) * 0.5f);
        const Color dotCol = withAlpha(isDragging ? d->col.accent : d->col.secondary, isDragging ? 1.f : 0.42f);
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 2; ++col)
                place(*box(*sec, dotCol, 1.f), gx0 + float(col) * 4.f, gy0 + float(row) * 4.f, 2.f, 2.f);
        rightEdge -= 24.f;
    } else {
        rightEdge -= 6.f;
    }

    constexpr float chevSize = 14.f;
    const float chevX = rightEdge - chevSize - 2.f;
    auto *chevWrap = child<Node>(*sec);
    place(*chevWrap, chevX, round((kSectionHeaderH - chevSize) * 0.5f), chevSize, chevSize);
    chevWrap->setTransformOrigin(7.f, 7.f);
    chevWrap->setRotation(st.chevronT.current * -1.5707963f);
    svg(*chevWrap, r, "chevron-down.svg", chevSize, d->col.secondary)->setPosition(0.f, 0.f);
    rightEdge = chevX - 8.f;

    if (!summary.empty()) {
        auto *sl = label(*sec, summary, 11.f, summaryCol.value_or(d->col.secondary), FontWeight::Normal);
        if (summaryMono)
            sl->setFontFamily(d->host.config.monoFontFamily.empty() ? "monospace" : d->host.config.monoFontFamily);
        sl->setMaxWidth(136.f);
        sl->measure(r);
        sl->setPosition(round(rightEdge - sl->width()), round(kSectionHeaderH * 0.5f - sl->height() * 0.5f));
        rightEdge -= sl->width() + 8.f;
    }

    const float titleX = iconRel.empty() ? sectionHeaderInset : sectionHeaderTitleX;
    drawLine(*sec, r, title, titleX, kSectionHeaderH * 0.5f, max(1.f, rightEdge - titleX), sectionHeaderTitleSize,
             FontWeight::SemiBold, false, lerpColor(d->col.secondary, d->col.inkColor, colorT));

    auto *drawer = child<Node>(*sec);
    place(*drawer, 0.f, kSectionHeaderH, kSectionSurfaceW, 0.f);
    drawer->setClipChildren(true);
    auto *body = child<Node>(*drawer);
    place(*body, meta.bodyInsetX, 8.f, meta.bodyW, 0.f);

    originX = meta.bodyInsetX;
    originY = savedOy + y + kSectionHeaderH + 8.f;

    return {sec, drawer, body, string(key), y, st.openT.current, savedOx, savedOy, expanded};
}

float SidebarShell::finishSection(SectionBuild &sb, float bodyContentH, float /*viewH*/,
                                  const function<void(float cutY)> &pruneBodyHits, float &originX, float &originY) {
    auto &st = d->sectionStates[size_t(d->pageIdx)][sb.key];
    const auto meta = d->delegate.pageMeta(d->pageIdx);
    const float fullDrawerH = bodyContentH > 0.f ? (bodyContentH + 18.f) : 0.f;
    const float drawerH = round(fullDrawerH * clamp(sb.openFrac, 0.f, 1.f));
    const float totalH = kSectionHeaderH + drawerH;

    sb.sec->setSize(kSectionSurfaceW, totalH);
    if (!sb.sec->children().empty())
        sb.sec->children().front()->setSize(kSectionSurfaceW, totalH);
    if (!d->col.reduce && st.flashStart && elapsed(st.flashStart) < clickFlashDuration) {
        Pulse p;
        p.mount(*sb.sec, d->col.look, 0.f);
        p.bleed->setZIndex(10);
        p.wash->setZIndex(10);
        p.start = st.flashStart;
        if (!p.draw(0.f, 0.f, kSectionSurfaceW, totalH))
            st.flashStart = 0;
    } else {
        st.flashStart = 0;
    }

    const float clampedOpen = clamp(sb.openFrac, 0.f, 1.f);
    sb.drawer->setSize(kSectionSurfaceW, drawerH);
    sb.drawer->setVisible(drawerH > 0.5f);
    if (d->cfg.edge == Edge::Right)
        sb.drawer->setOpacity(d->col.reduce ? 1.f : min(1.f, clampedOpen / 0.40f));
    place(*sb.body, meta.bodyInsetX, round(8.f - (1.f - clampedOpen) * 10.f), meta.bodyW, bodyContentH);

    if ((!st.expanded || drawerH < 4.f) && pruneBodyHits)
        pruneBodyHits(sb.savedOy + sb.topY + kSectionHeaderH);

    d->sectionMetrics.push_back({sb.key, st.expanded, sb.topY, sb.topY + totalH, sb.topY + kSectionHeaderH * 0.5f});
    registerWave(sb.sec, kSectionSurfaceX, sb.topY);

    originX = sb.savedOx;
    originY = sb.savedOy;
    return sb.topY + totalH + kSectionGap;
}

void SidebarShell::mountRetainedSectionHeader(Node &secNode, Renderer &r, string_view iconRel, bool draggable,
                                              RetainedHeaderHandles &out) {
    out.surface = box(secNode, d->col.sectionBg, 0.f);
    out.dragHighlight = box(secNode, d->col.selectedFill, 0.f);
    out.dragHighlight->setVisible(false);
    out.hoverOverlay = box(secNode, d->col.actionHover, 0.f);
    out.hoverOverlay->setOpacity(0.f);
    if (!iconRel.empty()) {
        out.icon = sidebarSvg(secNode, r, iconRel, sectionHeaderIconSize, d->col.accent);
        out.icon->setPosition(sectionHeaderInset, round((kSectionHeaderH - sectionHeaderIconSize) * 0.5f));
    }
    out.title = label(secNode, "", sectionHeaderTitleSize, d->col.inkColor, FontWeight::SemiBold);
    out.summary = label(secNode, "", 11.f, d->col.accent, FontWeight::Normal);
    out.summary->setVisible(false);
    out.chevWrap = child<Node>(secNode);
    out.chevWrap->setTransformOrigin(7.f, 7.f);
    out.chevron = svg(*out.chevWrap, r, "chevron-down.svg", 14.f, d->col.secondary);
    if (draggable) {
        const float gx0 = kSectionSurfaceW - 2.f - 15.f;
        const float gy0 = round((kSectionHeaderH - 10.f) * 0.5f);
        for (int row = 0; row < 3; ++row) {
            for (int c = 0; c < 2; ++c) {
                auto *dot = box(secNode, withAlpha(d->col.secondary, 0.42f), 1.f);
                place(*dot, gx0 + float(c) * 4.f, gy0 + float(row) * 4.f, 2.f, 2.f);
                out.gripDots[size_t(row * 2 + c)] = dot;
            }
        }
    }
    out.jumpFlash.mount(secNode, d->col.look, 0.f);
    if (out.jumpFlash.bleed)
        out.jumpFlash.bleed->setZIndex(10);
    if (out.jumpFlash.wash)
        out.jumpFlash.wash->setZIndex(10);
}

void SidebarShell::syncRetainedSectionHeader(Renderer &r, RetainedHeaderHandles &h, string_view title,
                                             string_view summary, optional<Color> summaryCol, float openFrac,
                                             bool dragging, float hoverFrac, float chevronFrac, long long &flashStart,
                                             float totalSectionH, bool &moving, bool summaryMono) {
    h.surface->setFill(d->col.sectionBg);
    h.surface->setBorder(d->col.accent, dragging ? 1.f : 0.f);
    place(*h.surface, 0.f, 0.f, kSectionSurfaceW, totalSectionH);

    h.dragHighlight->setVisible(dragging);
    h.dragHighlight->setFill(d->col.selectedFill);
    place(*h.dragHighlight, 0.f, 0.f, kSectionSurfaceW, kSectionHeaderH);

    h.hoverOverlay->setFill(d->col.actionHover);
    place(*h.hoverOverlay, 0.f, 0.f, kSectionSurfaceW, kSectionHeaderH);
    h.hoverOverlay->setOpacity(clamp(hoverFrac, 0.f, 1.f));

    const float colorT = dragging ? 1.f : clamp(openFrac, 0.f, 1.f);
    if (h.icon)
        h.icon->setForegroundTint(fixedColorSpec(lerpColor(d->col.secondary, d->col.accent, colorT)));

    float rightEdge = kSectionSurfaceW - 2.f;
    if (h.gripDots[0]) {
        const Color dotCol = withAlpha(dragging ? d->col.accent : d->col.secondary, dragging ? 1.f : 0.42f);
        for (auto *dot : h.gripDots)
            if (dot)
                dot->setFill(dotCol);
        rightEdge -= 24.f;
    } else {
        rightEdge -= 6.f;
    }

    constexpr float chevSize = 14.f;
    const float chevX = rightEdge - chevSize - 2.f;
    place(*h.chevWrap, chevX, round((kSectionHeaderH - chevSize) * 0.5f), chevSize, chevSize);
    h.chevWrap->setRotation(chevronFrac * -1.5707963f);
    h.chevron->setForegroundTint(fixedColorSpec(d->col.secondary));
    rightEdge = chevX - 8.f;

    if (!summary.empty()) {
        h.summary->setVisible(true);
        h.summary->setFontFamily(summaryMono
                                     ? (d->host.config.monoFontFamily.empty() ? "monospace"
                                                                              : d->host.config.monoFontFamily)
                                     : d->host.config.uiFontFamily);
        h.summary->setText(summary);
        h.summary->setColor(summaryCol.value_or(d->col.secondary));
        h.summary->setMaxWidth(136.f);
        h.summary->measure(r);
        h.summary->setPosition(round(rightEdge - h.summary->width()),
                               round(kSectionHeaderH * 0.5f - h.summary->height() * 0.5f));
        rightEdge -= h.summary->width() + 8.f;
    } else {
        h.summary->setVisible(false);
    }

    const float titleX = h.icon ? sectionHeaderTitleX : sectionHeaderInset;
    h.title->setText(title);
    h.title->setColor(lerpColor(d->col.secondary, d->col.inkColor, colorT));
    h.title->setMaxWidth(max(1.f, rightEdge - titleX));
    alignText(r, *h.title, titleX, kSectionHeaderH * 0.5f);

    h.jumpFlash.recolor(d->col.look, 0.f);
    if (!d->col.reduce && flashStart && elapsed(flashStart) < clickFlashDuration) {
        h.jumpFlash.start = flashStart;
        if (!h.jumpFlash.draw(0.f, 0.f, kSectionSurfaceW, totalSectionH))
            flashStart = 0;
        else
            moving = true;
    } else {
        flashStart = 0;
        h.jumpFlash.cancel();
    }
}

void SidebarShell::reloadLayoutSettings() {
    d->loadSettings();
    d->rebuildScopeChipNodes();
    d->scope = d->initialScope();
    d->dirty = true;
    requestUpdate();
}

Label *SidebarShell::drawLine(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth,
                              float size, FontWeight weight, bool dim, optional<Color> customColor) const {
    auto *l = label(parent, text, size, customColor.value_or(dim ? d->col.secondary : d->col.inkColor), weight);
    l->setMaxWidth(max(1.f, maxWidth));
    alignText(r, *l, x, cy);
    return l;
}

Label *SidebarShell::drawMonoLine(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth,
                                  float size, FontWeight weight, bool dim, optional<Color> customColor,
                                  bool rightAlign) const {
    auto *l = label(parent, text, size, customColor.value_or(dim ? d->col.secondary : d->col.inkColor), weight);
    l->setFontFamily(d->host.config.monoFontFamily.empty() ? "monospace" : d->host.config.monoFontFamily);
    l->setMaxWidth(max(1.f, maxWidth));
    l->measure(r);
    const float lx = rightAlign ? round(x - l->width()) : round(x);
    l->setPosition(lx, round(cy - l->height() * 0.5f));
    return l;
}

} // namespace sidebar
