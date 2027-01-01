#include "wallpaper_page.h"
#include "config_store.h"
#include "ui_controls.h"
#include "wallpaper_catalog.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <linux/input-event-codes.h>
#include <unordered_set>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace fs = std::filesystem;
using namespace std;
using namespace lazer;

namespace sidebar {
namespace {

using Json = nlohmann::ordered_json;

constexpr float kBodyX = kDefaultBodyInsetX;       // 22px (aligned with RightSidebar & SystemPage)
constexpr float kBodyW = kDefaultBodyW;            // 356px
constexpr float kGridGap = 8.f;
constexpr float kThumbW = (kBodyW - kGridGap) * 0.5f; // 174px
constexpr float kThumbH = 110.f;
constexpr float kHeroH = 152.f;
constexpr float kBtnGap = 6.f;
constexpr float kVirtualVisibleMargin = 240.f;
constexpr float kVirtualEvictMargin = 720.f;
constexpr size_t kEvictThreshold = 48;

struct ModeSpec {
    const char *id;
    const char *label;
};
constexpr array<ModeSpec, 5> kWallpaperModes = {{
    {"crop", "裁剪填充"},
    {"fit", "完整适应"},
    {"stretch", "拉伸填满"},
    {"tile", "平铺"},
    {"center", "居中"},
}};

struct IntervalSpec {
    int minutes;
    const char *descLabel;
};
constexpr array<IntervalSpec, 6> kCycleIntervals = {{
    {0, "已关闭"},
    {5, "每 5 分钟"},
    {15, "每 15 分钟"},
    {30, "每 30 分钟"},
    {60, "每 1 小时"},
    {1440, "每天"},
}};

struct SortSpec {
    const char *id;
    const char *chipLabel;
    const char *menuLabel;
};
constexpr array<SortSpec, 3> kSortModes = {{
    {"name", "排序 · 名称", "按名称排序"},
    {"mtime", "排序 · 最新", "按最新修改"},
    {"size", "排序 · 大小", "按文件大小"},
}};

enum class OrientFilter { All, Landscape, Portrait };
enum class WDrop { None, Mode, Interval, Sort };

enum class WPart {
    None,
    Header,
    HeaderGrip,
    HeroFav,
    SwitchBtn,       // sub: 0=prev, 1=random, 2=next
    SourceBtn,       // sub: 0=pick file, 1=pick dir
    ModeChoice,      // canonical dropdown header
    CycleChoice,     // canonical dropdown header
    OrderBtn,        // sub: 0=sequential, 1=random
    DirPick,         // click directory path in library toolbar
    DirRefresh,
    SortDropTrigger, // compact dropdown trigger in library toolbar
    RecursiveToggle,
    OrientBtn,       // sub: 0=all, 1=landscape, 2=portrait
    EmptyPickDir,    // pick dir button in empty library state
    FavCard,         // id = index in favItems
    FavStar,         // id = index in favItems
    LibCard,         // id = index in libItems
    LibStar,         // id = index in libItems
    DropOption,      // id = option index in active dropdown
    Dismiss,         // click outside open dropdown
};

struct WHit {
    WPart part = WPart::None;
    int id = -1;
    int sub = -1;
    bool operator==(const WHit &) const = default;
};

ImageScrim bottomThumbScrim() {
    ImageScrim s;
    s.enabled = true;
    s.direction = GradientDirection::Vertical;
    s.stops = {{
        {0.00f, rgba(0.f, 0.f, 0.f, 0.00f)},
        {0.46f, rgba(0.f, 0.f, 0.f, 0.04f)},
        {0.78f, rgba(0.f, 0.f, 0.f, 0.48f)},
        {1.00f, rgba(0.f, 0.f, 0.f, 0.84f)},
    }};
    return s;
}

string shortDimBadge(int w, int h) {
    if (w <= 0 || h <= 0)
        return {};
    const int longEdge = max(w, h);
    if (longEdge >= 7600)
        return "8K";
    if (longEdge >= 3800)
        return "4K";
    if (longEdge >= 2500)
        return "2K";
    if (longEdge >= 1900)
        return "1080p";
    return to_string(w) + "×" + to_string(h);
}

struct StarOverlayBtn {
    Box *bg = nullptr;
    Image *outline = nullptr;
    Image *filled = nullptr;
    Pulse flash{};
    Tween vis{}, hover{}, press{};

    void mount(Node &parent, Renderer &r, float iconSz, const Look &look, int zIndex = 5) {
        bg = box(parent, rgba(0.f, 0.f, 0.f, 0.48f), choiceRadius);
        bg->setZIndex(zIndex);
        outline = svg(*bg, r, "star.svg", iconSz, hex("#FFFFFF"));
        filled = svg(*bg, r, "star-filled.svg", iconSz, look.gold);
        flash.mount(*bg, look, choiceRadius);
    }

    void recolor(const Look &look) {
        if (!bg)
            return;
        filled->setForegroundTint(fixedColorSpec(look.gold));
        flash.recolor(look, choiceRadius);
    }

    void draw(float x, float y, float sz, float iconSz, bool isFav, bool visibleTarget, bool hovered, bool pressed,
              const Look &look, bool &moving, bool alwaysVisible = false) {
        if (!bg)
            return;
        if (!alwaysVisible) {
            vis.target(visibleTarget ? 1.f : 0.f);
            moving |= vis.advance(fast, look.reduce);
        } else {
            vis.jump(visibleTarget ? 1.f : 0.f);
        }
        const bool show = vis.current > 0.02f;
        bg->setVisible(show);
        if (!show)
            return;
        hover.target(hovered ? 1.f : 0.f);
        press.target(pressed ? 1.f : 0.f);
        moving |= hover.advance(fast, look.reduce);
        moving |= press.advance(fast, look.reduce);
        place(*bg, x, y, sz, sz);
        bg->setFill(lerpColor(rgba(0.f, 0.f, 0.f, 0.48f), rgba(0.f, 0.f, 0.f, 0.74f), hover.current));
        bg->setTransformOrigin(sz * 0.5f, sz * 0.5f);
        bg->setScale(1.f - 0.015f * press.current);
        bg->setOpacity(alwaysVisible ? 1.f : vis.current);
        const float pad = round((sz - iconSz) * 0.5f);
        outline->setPosition(pad, pad);
        filled->setPosition(pad, pad);
        outline->setVisible(!isFav);
        filled->setVisible(isFav);
        filled->setForegroundTint(fixedColorSpec(look.gold));
        moving |= flash.draw(0.f, 0.f, sz, sz);
    }
};

struct ThumbItemData {
    string path;
    string stem;
    string parentLabel;
    string foldedSearch;
    int width = 0;
    int height = 0;
    uint64_t sizeBytes = 0;
    bool isFav = false;
    bool exists = true;
};

struct ThumbCardNode {
    Node *root = nullptr;
    Box *bg = nullptr;
    Image *image = nullptr;
    Box *hoverVeil = nullptr;
    Box *borderBox = nullptr;
    Box *activeBadge = nullptr;
    Image *activeCheck = nullptr;
    StarOverlayBtn star{};
    Label *nameLbl = nullptr;
    Label *metaLbl = nullptr;
    Label *stateLbl = nullptr;
    Pulse flash{};
    Tween hover{}, pressed{}, borderT{};
    string loadedPath;
    float localX = 0.f, localY = 0.f;
    float absY = 0.f;
};

struct WSectionSlot {
    Node *root = nullptr;
    SidebarShell::RetainedHeaderHandles header{};
    Node *drawer = nullptr;
    Node *body = nullptr;
    string key;
    string title;
    string iconRel;
    float y = 0.f;
    float bodyH = 0.f;
    float totalH = 0.f;
    Tween headerHover{};
    bool visible = true;
};

} // namespace

struct WallpaperPage::Impl {
    SidebarShell &shell;
    Controls &controls;
    int pageIdx = 1;

    Node *hostNode = nullptr;
    Node *pageRoot = nullptr;
    bool mounted = false;

    Look look{};
    Color cardBg{}, actionHover{}, secondary{};

    array<WSectionSlot, 3> sections{}; // 0=switcher, 1=favorites, 2=library

    // Shared canonical dropdown menu (identical to SettingsPage)
    ui_controls::RetainedDropdownMenu dropdownMenu{};
    WDrop openDrop = WDrop::None;
    WDrop activeDrop = WDrop::None;
    int dropHighlighted = 0;
    bool ensureMenuVisible = false;
    float dropMenuX = 0.f, dropMenuY = 0.f, dropMenuW = kBodyW;

    // --- Section 0: Switcher Controls ---
    Box *heroCard = nullptr;
    Box *heroFloor = nullptr;
    Image *heroImage = nullptr;
    Image *heroEmptyIcon = nullptr;
    Label *heroEmptyLbl = nullptr;
    Box *heroIndexPill = nullptr;
    Label *heroIndexLbl = nullptr;
    StarOverlayBtn heroFav{};
    Label *heroTitle = nullptr;
    Label *heroMeta = nullptr;
    string heroLoadedPath;

    array<ui_controls::RetainedActionButton, 3> switchBtns{}; // prev, random, next
    array<ui_controls::RetainedActionButton, 2> sourceBtns{}; // pick file, pick dir

    ui_controls::RetainedChoiceCard modeChoice{};
    ui_controls::RetainedChoiceCard cycleChoice{};
    ui_controls::RetainedSegmentedStrip orderStrip{};

    Box *errorBanner = nullptr;
    Box *errorStripe = nullptr;
    Label *errorLbl = nullptr;

    // --- Section 1: Favorites ---
    Box *favEmptyCard = nullptr;
    Image *favEmptyIcon = nullptr;
    Label *favEmptyLbl = nullptr;
    vector<ThumbItemData> favItems;
    vector<ThumbCardNode> favNodes;
    float favGridTopLocalY = 0.f;

    // --- Section 2: Library ---
    Box *libToolbar = nullptr;
    Box *dirClickBg = nullptr;
    Image *dirIcon = nullptr;
    Label *dirPathLbl = nullptr;
    Pulse dirFlash{};
    Tween dirHover{}, dirPress{};
    ui_controls::RetainedActionButton refreshBtn{};

    Box *sortBtnBg = nullptr;
    Label *sortBtnLbl = nullptr;
    Image *sortArrowDown = nullptr;
    Image *sortArrowUp = nullptr;
    Pulse sortFlash{};
    Tween sortHover{}, sortPress{}, sortBorder{};

    ui_controls::RetainedActionButton recBtn{};
    ui_controls::RetainedSegmentedStrip orientStrip{};

    Box *libEmptyCard = nullptr;
    Image *libEmptyIcon = nullptr;
    Node *libEmptySpinner = nullptr;
    Label *libEmptyLbl = nullptr;
    ui_controls::RetainedActionButton libEmptyPickBtn{};

    vector<ThumbItemData> libItems;
    vector<ThumbCardNode> libNodes;
    float libGridTopLocalY = 0.f;

    // Interactive / filter state
    OrientFilter orientFilter = OrientFilter::All;
    string lastQuery;
    uint64_t lastCatalogRev = ~0ULL;
    size_t lastFavHash = 0;
    bool itemsDirty = true;
    string pendingFocusPath;

    WHit down{};
    float mouseX = -1.f, mouseY = -1.f;
    float lastContentX = 0.f, lastTopChromeH = kTitleBandH, lastViewH = 600.f, lastScrollY = 0.f;

    // Cached local vertical offsets inside Switcher section body for hit testing
    float ySwitchBar = 0.f, ySourceBar = 0.f, yModeChoice = 0.f, yCycleChoice = 0.f, yOrderStrip = 0.f;
    bool cycleOrderVisible = false;
    bool libEmptyBtnVisible = false;
    float libEmptyBtnY = 0.f;

    Impl(SidebarShell &s, Controls &c, int pIdx) : shell(s), controls(c), pageIdx(pIdx) {
        sections[0].key = "switcher";
        sections[0].title = "切换控制";
        sections[0].iconRel = "icons/shuffle.svg";
        sections[1].key = "favorites";
        sections[1].title = "收藏壁纸";
        sections[1].iconRel = "icons/star.svg";
        sections[2].key = "library";
        sections[2].title = "壁纸库";
        sections[2].iconRel = "icons/folder.svg";
    }

    int sectionIndexFor(string_view key) const {
        for (int i = 0; i < 3; ++i)
            if (sections[size_t(i)].key == key)
                return i;
        return -1;
    }

    int activeModeIndex() const {
        for (int k = 0; k < int(kWallpaperModes.size()); ++k)
            if (controls.config.wallpaperMode == kWallpaperModes[size_t(k)].id)
                return k;
        return 0;
    }

    int activeIntervalIndex() const {
        for (int k = 0; k < int(kCycleIntervals.size()); ++k)
            if (controls.config.wallpaperCycleInterval == kCycleIntervals[size_t(k)].minutes)
                return k;
        return 0;
    }

    int activeSortIndex() const {
        for (int k = 0; k < int(kSortModes.size()); ++k)
            if (controls.config.wallpaperSort == kSortModes[size_t(k)].id)
                return k;
        return 0;
    }

    int dropOptionCount(WDrop kind) const {
        if (kind == WDrop::Mode)
            return int(kWallpaperModes.size());
        if (kind == WDrop::Interval)
            return int(kCycleIntervals.size());
        if (kind == WDrop::Sort)
            return int(kSortModes.size());
        return 0;
    }

    int dropSelectedIndex(WDrop kind) const {
        if (kind == WDrop::Mode)
            return activeModeIndex();
        if (kind == WDrop::Interval)
            return activeIntervalIndex();
        if (kind == WDrop::Sort)
            return activeSortIndex();
        return 0;
    }

    string_view dropOptionLabel(WDrop kind, int idx) const {
        if (kind == WDrop::Mode && idx >= 0 && idx < int(kWallpaperModes.size()))
            return kWallpaperModes[size_t(idx)].label;
        if (kind == WDrop::Interval && idx >= 0 && idx < int(kCycleIntervals.size()))
            return kCycleIntervals[size_t(idx)].descLabel;
        if (kind == WDrop::Sort && idx >= 0 && idx < int(kSortModes.size()))
            return kSortModes[size_t(idx)].menuLabel;
        return {};
    }

    void dismissMenu() {
        openDrop = WDrop::None;
        dropdownMenu.close(look.reduce);
        shell.requestUpdate();
    }

    void toggleDrop(WDrop kind) {
        if (openDrop == kind) {
            dismissMenu();
            return;
        }
        openDrop = activeDrop = kind;
        dropHighlighted = dropSelectedIndex(kind);
        dropdownMenu.open(dropHighlighted, dropOptionCount(kind), look.reduce);
        ensureMenuVisible = true;
        shell.requestUpdate();
    }

    void commitDropOption(WDrop kind, int idx) {
        if (kind == WDrop::Mode && idx >= 0 && idx < int(kWallpaperModes.size()))
            writeAppearanceSetting("wallpaperMode", Json(kWallpaperModes[size_t(idx)].id).dump());
        else if (kind == WDrop::Interval && idx >= 0 && idx < int(kCycleIntervals.size()))
            writeAppearanceSetting("wallpaperCycleInterval", Json(kCycleIntervals[size_t(idx)].minutes).dump());
        else if (kind == WDrop::Sort && idx >= 0 && idx < int(kSortModes.size()))
            writeAppearanceSetting("wallpaperSort", Json(kSortModes[size_t(idx)].id).dump());
    }

    bool isFavorite(string_view path) const {
        if (path.empty())
            return false;
        const auto &favs = controls.config.wallpaperFavorites;
        return ranges::find(favs, path) != favs.end();
    }

    void toggleFavorite(const string &path) {
        if (path.empty() || controls.config.managed)
            return;
        const auto written = ConfigStore::update("settings", [&](Json &doc) {
            if (!doc.contains("appearance") || !doc["appearance"].is_object())
                doc["appearance"] = Json::object();
            auto &arr = doc["appearance"]["wallpaperFavorites"];
            if (!arr.is_array())
                arr = Json::array();
            bool removed = false;
            for (auto it = arr.begin(); it != arr.end();) {
                if (it->is_string() && it->get<string>() == path) {
                    it = arr.erase(it);
                    removed = true;
                } else {
                    ++it;
                }
            }
            if (!removed)
                arr.push_back(path);
        });
        if (written.ok) {
            itemsDirty = true;
            if (controls.onStandaloneConfigChanged)
                controls.onStandaloneConfigChanged();
        }
    }

    void writeAppearanceSetting(const string &subKey, const string &jsonValue) {
        if (controls.config.managed)
            return;
        const auto written = ConfigStore::set("settings", "appearance." + subKey, jsonValue);
        if (written.ok && controls.onStandaloneConfigChanged)
            controls.onStandaloneConfigChanged();
    }

    void syncColors() {
        const auto &sc = shell.colors();
        look = sc.look;
        cardBg = sc.cardBg;
        actionHover = sc.actionHover;
        secondary = sc.secondary;

        if (!mounted)
            return;

        dropdownMenu.recolor(look);

        heroCard->setFill(cardBg);
        heroFloor->setFill(look.controlSurface);
        heroEmptyIcon->setForegroundTint(fixedColorSpec(secondary));
        heroEmptyLbl->setColor(secondary);
        heroFav.recolor(look);

        for (auto &b : switchBtns)
            b.recolor(look);
        for (auto &b : sourceBtns)
            b.recolor(look);

        modeChoice.recolor(look);
        cycleChoice.recolor(look);
        orderStrip.recolor(look);

        errorBanner->setFill(dangerSurface(look));
        errorStripe->setFill(look.error);
        errorLbl->setColor(look.error);

        favEmptyCard->setFill(cardBg);
        favEmptyIcon->setForegroundTint(fixedColorSpec(secondary));
        favEmptyLbl->setColor(secondary);

        libToolbar->setFill(cardBg);
        dirIcon->setForegroundTint(fixedColorSpec(look.accent));
        dirPathLbl->setColor(look.ink);
        dirFlash.recolor(look, 4.f);
        refreshBtn.recolor(look);
        sortArrowDown->setForegroundTint(fixedColorSpec(look.inactive));
        sortArrowUp->setForegroundTint(fixedColorSpec(look.accent));
        sortFlash.recolor(look, choiceRadius);
        recBtn.recolor(look);
        orientStrip.recolor(look);

        libEmptyCard->setFill(cardBg);
        libEmptyIcon->setForegroundTint(fixedColorSpec(secondary));
        ui_controls::recolorSpinner(libEmptySpinner, look);
        libEmptyLbl->setColor(secondary);
        libEmptyPickBtn.recolor(look);

        auto recolorThumbs = [&](vector<ThumbCardNode> &nodes) {
            for (auto &c : nodes) {
                if (!c.root)
                    continue;
                c.bg->setFill(look.controlSurface);
                c.hoverVeil->setFill(actionHover);
                c.activeBadge->setFill(look.accent);
                c.activeCheck->setForegroundTint(fixedColorSpec(look.onPrimary));
                c.star.recolor(look);
                c.flash.recolor(look, cardRadius);
            }
        };
        recolorThumbs(favNodes);
        recolorThumbs(libNodes);
    }

    void teardownTree() {
        if (hostNode && pageRoot)
            hostNode->removeChild(pageRoot);
        pageRoot = nullptr;
        dropdownMenu.resetNodes();
        modeChoice.resetNodes();
        cycleChoice.resetNodes();
        orderStrip.resetNodes();
        orientStrip.resetNodes();
        for (auto &b : switchBtns)
            b.resetNodes();
        for (auto &b : sourceBtns)
            b.resetNodes();
        refreshBtn.resetNodes();
        recBtn.resetNodes();
        libEmptyPickBtn.resetNodes();
        favNodes.clear();
        libNodes.clear();
        for (auto &s : sections) {
            s.root = s.drawer = s.body = nullptr;
            s.header = {};
        }
        mounted = false;
    }

    void mountThumbNode(ThumbCardNode &node, Node &bodyParent, Renderer &r) {
        node.root = child<Node>(bodyParent);
        node.bg = box(*node.root, look.controlSurface, cardRadius);
        node.bg->setZIndex(0);
        node.image = child<Image>(*node.root);
        node.image->setFit(ImageFit::Cover);
        node.image->setRadius(cardRadius);
        node.image->setScrim(bottomThumbScrim());
        node.image->setZIndex(1);
        node.image->setHitTestVisible(false);
        node.image->setAsyncReadyCallback([this] { shell.requestUpdate(); });

        node.hoverVeil = box(*node.root, actionHover, cardRadius);
        node.hoverVeil->setOpacity(0.f);
        node.hoverVeil->setZIndex(2);
        node.hoverVeil->setHitTestVisible(false);

        node.borderBox = box(*node.root, transparent, cardRadius);
        node.borderBox->setZIndex(3);
        node.borderBox->setHitTestVisible(false);

        node.activeBadge = box(*node.root, look.accent, choiceRadius);
        node.activeBadge->setZIndex(4);
        node.activeBadge->setVisible(false);
        node.activeCheck = svg(*node.activeBadge, r, "check.svg", 13.f, look.onPrimary);
        node.activeCheck->setPosition(4.5f, 4.5f);

        node.star.mount(*node.root, r, 13.f, look, 5);

        node.nameLbl = label(*node.root, "", 12.f, hex("#FFFFFF"), FontWeight::SemiBold);
        node.nameLbl->setZIndex(4);
        node.metaLbl = label(*node.root, "", 10.f, rgba(1.f, 1.f, 1.f, 0.78f), FontWeight::Normal);
        node.metaLbl->setFontFamily(ui_controls::resolvedMonoFont(controls.config.monoFontFamily));
        node.metaLbl->setZIndex(4);
        node.stateLbl = label(*node.root, "", 11.f, secondary, FontWeight::Normal);
        node.stateLbl->setZIndex(2);
        node.stateLbl->setVisible(false);

        node.flash.mount(*node.root, look, cardRadius);
        if (node.flash.bleed)
            node.flash.bleed->setZIndex(6);
        if (node.flash.wash)
            node.flash.wash->setZIndex(6);
    }

    void ensureMounted(Node &host, Renderer &r) {
        if (mounted && hostNode == &host && pageRoot)
            return;
        teardownTree();
        hostNode = &host;
        pageRoot = child<Node>(host);
        syncColors();

        for (int s = 0; s < 3; ++s) {
            auto &sec = sections[size_t(s)];
            sec.root = child<Node>(*pageRoot);
            shell.mountRetainedSectionHeader(*sec.root, r, sec.iconRel, true, sec.header);
            sec.drawer = child<Node>(*sec.root);
            place(*sec.drawer, 0.f, kSectionHeaderH, kSectionSurfaceW, 0.f);
            sec.drawer->setClipChildren(true);
            sec.body = child<Node>(*sec.drawer);
            place(*sec.body, kBodyX, 8.f, kBodyW, 0.f);
        }

        dropdownMenu.mount(*pageRoot, look, 30);

        // --- Mount Section 0 (Switcher) ---
        Node &b0 = *sections[0].body;
        heroCard = box(b0, cardBg, cardRadius);
        heroCard->setZIndex(1);
        heroFloor = box(*heroCard, look.controlSurface, 4.f);
        heroFloor->setZIndex(1);
        heroImage = child<Image>(*heroCard);
        heroImage->setFit(ImageFit::Cover);
        heroImage->setRadius(4.f);
        heroImage->setScrim(bottomThumbScrim());
        heroImage->setZIndex(2);
        heroImage->setHitTestVisible(false);
        heroImage->setAsyncReadyCallback([this] { shell.requestUpdate(); });

        heroEmptyIcon = svg(*heroCard, r, "wallpaper.svg", 20.f, secondary);
        heroEmptyIcon->setZIndex(3);
        heroEmptyLbl = label(*heroCard, "未设置壁纸", 12.f, secondary);
        heroEmptyLbl->setZIndex(3);

        heroIndexPill = box(*heroCard, rgba(0.f, 0.f, 0.f, 0.54f), 4.f);
        heroIndexPill->setZIndex(4);
        heroIndexLbl = label(*heroIndexPill, "", 11.f, hex("#FFFFFF"), FontWeight::SemiBold);
        heroIndexLbl->setFontFamily(ui_controls::resolvedMonoFont(controls.config.monoFontFamily));

        heroFav.mount(*heroCard, r, 15.f, look, 5);

        heroTitle = label(*heroCard, "", 13.f, hex("#FFFFFF"), FontWeight::SemiBold);
        heroTitle->setZIndex(4);
        heroMeta = label(*heroCard, "", 11.f, rgba(1.f, 1.f, 1.f, 0.78f), FontWeight::Normal);
        heroMeta->setFontFamily(ui_controls::resolvedMonoFont(controls.config.monoFontFamily));
        heroMeta->setZIndex(4);

        switchBtns[0].mount(b0, r, "previous.svg", "上一张", look, choiceRadius);
        switchBtns[1].mount(b0, r, "shuffle.svg", "随机", look, choiceRadius);
        switchBtns[2].mount(b0, r, "next.svg", "下一张", look, choiceRadius);

        sourceBtns[0].mount(b0, r, "folder.svg", "选择文件", look, choiceRadius);
        sourceBtns[1].mount(b0, r, "folder.svg", "更换目录", look, choiceRadius);

        modeChoice.mount(b0, r, "显示模式", look);
        cycleChoice.mount(b0, r, "定时自动切换", look);
        static constexpr array<string_view, 2> kOrderLabels = {"顺序循环", "随机不重复"};
        orderStrip.mount(b0, kOrderLabels, look, false, choiceRadius);

        errorBanner = box(b0, dangerSurface(look), cardRadius);
        errorBanner->setZIndex(2);
        errorBanner->setVisible(false);
        errorStripe = box(*errorBanner, look.error, 1.f);
        errorStripe->setZIndex(2);
        errorLbl = label(*errorBanner, "", 12.f, look.error, FontWeight::Medium);

        // --- Mount Section 1 (Favorites) ---
        Node &b1 = *sections[1].body;
        favEmptyCard = box(b1, cardBg, cardRadius);
        favEmptyIcon = svg(*favEmptyCard, r, "star.svg", 20.f, secondary);
        favEmptyLbl = label(*favEmptyCard, "点击壁纸右上角星标即可收藏常用壁纸", 12.f, secondary);

        // --- Mount Section 2 (Library) ---
        Node &b2 = *sections[2].body;
        libToolbar = box(b2, cardBg, cardRadius);
        libToolbar->setZIndex(2);
        dirClickBg = box(*libToolbar, transparent, 4.f);
        dirIcon = svg(*dirClickBg, r, "folder.svg", 14.f, look.accent);
        dirPathLbl = label(*dirClickBg, "", 12.f, look.ink, FontWeight::SemiBold);
        dirFlash.mount(*dirClickBg, look, 4.f);

        refreshBtn.mount(*libToolbar, r, "refresh.svg", {}, look, choiceRadius);

        sortBtnBg = box(*libToolbar, inlineActionSurface(look), choiceRadius);
        sortBtnBg->setZIndex(2);
        sortBtnLbl = label(*sortBtnBg, "", 11.f, look.ink, FontWeight::SemiBold);
        sortArrowDown = svg(*sortBtnBg, r, "chevron-down.svg", 12.f, look.inactive);
        sortArrowUp = svg(*sortBtnBg, r, "chevron-up.svg", 12.f, look.accent);
        sortArrowUp->setVisible(false);
        sortFlash.mount(*sortBtnBg, look, choiceRadius);

        recBtn.mount(*libToolbar, r, "check.svg", "含子目录", look, choiceRadius, 11.f, FontWeight::SemiBold);
        static constexpr array<string_view, 3> kOrientLabels = {"全部", "横屏", "竖屏"};
        orientStrip.mount(*libToolbar, kOrientLabels, look, true, 4.f);

        libEmptyCard = box(b2, cardBg, cardRadius);
        libEmptyIcon = svg(*libEmptyCard, r, "wallpaper.svg", 20.f, secondary);
        libEmptySpinner = ui_controls::addSpinner(*libEmptyCard, 0.f, 0.f, 20.f, look);
        libEmptySpinner->setVisible(false);
        libEmptyLbl = label(*libEmptyCard, "", 12.f, secondary);
        libEmptyPickBtn.mount(*libEmptyCard, r, "folder.svg", "选择壁纸目录", look, choiceRadius);

        mounted = true;
        itemsDirty = true;
    }

    size_t computeFavHash() const {
        size_t h = controls.config.wallpaperFavorites.size();
        for (const auto &s : controls.config.wallpaperFavorites)
            h = h * 131 + hash<string>{}(s);
        return h;
    }

    void rebuildFilteredItems(string_view foldedQuery) {
        const auto *cat = controls.wallpaperCatalog;
        const uint64_t catRev = cat ? cat->revision() : 0;
        const size_t favHash = computeFavHash();
        if (!itemsDirty && catRev == lastCatalogRev && favHash == lastFavHash && foldedQuery == lastQuery)
            return;

        itemsDirty = false;
        lastCatalogRev = catRev;
        lastFavHash = favHash;
        lastQuery = string(foldedQuery);

        unordered_set<string> favSet(controls.config.wallpaperFavorites.begin(),
                                     controls.config.wallpaperFavorites.end());

        // Rebuild favorites
        vector<ThumbItemData> nextFavs;
        nextFavs.reserve(controls.config.wallpaperFavorites.size());
        error_code ec;
        for (const auto &p : controls.config.wallpaperFavorites) {
            if (p.empty())
                continue;
            ThumbItemData item;
            item.path = p;
            item.isFav = true;
            if (cat) {
                if (const auto *found = cat->findByPath(p)) {
                    item.stem = found->stem;
                    item.parentLabel = found->parentLabel;
                    item.foldedSearch = found->foldedSearch;
                    item.width = found->width;
                    item.height = found->height;
                    item.sizeBytes = found->sizeBytes;
                    item.exists = true;
                }
            }
            if (item.stem.empty()) {
                const fs::path fp(p);
                item.stem = fp.stem().string();
                item.foldedSearch = fold(fp.filename().string());
                item.exists = fs::is_regular_file(fp, ec);
                if (item.exists) {
                    wallpaper_util::probeImageDimensions(p, item.width, item.height);
                    item.sizeBytes = fs::file_size(fp, ec);
                }
            }
            if (!foldedQuery.empty() && !item.foldedSearch.contains(foldedQuery))
                continue;
            if (item.exists)
                nextFavs.push_back(std::move(item));
        }

        // Rebuild library
        vector<ThumbItemData> nextLib;
        if (cat) {
            nextLib.reserve(cat->entries().size());
            for (const auto &e : cat->entries()) {
                if (!foldedQuery.empty() && !e.foldedSearch.contains(foldedQuery))
                    continue;
                if (orientFilter == OrientFilter::Landscape && (e.width <= 0 || e.height <= 0 || e.width < e.height))
                    continue;
                if (orientFilter == OrientFilter::Portrait && (e.width <= 0 || e.height <= 0 || e.height <= e.width))
                    continue;
                ThumbItemData item;
                item.path = e.path;
                item.stem = e.stem;
                item.parentLabel = e.parentLabel;
                item.foldedSearch = e.foldedSearch;
                item.width = e.width;
                item.height = e.height;
                item.sizeBytes = e.sizeBytes;
                item.isFav = favSet.contains(e.path);
                item.exists = true;
                nextLib.push_back(std::move(item));
            }
        }

        auto syncPool = [&](Node *bodyParent, vector<ThumbCardNode> &pool, const vector<ThumbItemData> &items) {
            while (pool.size() > items.size()) {
                if (bodyParent && pool.back().root)
                    bodyParent->removeChild(pool.back().root);
                pool.pop_back();
            }
            pool.resize(items.size());
        };
        favItems = std::move(nextFavs);
        libItems = std::move(nextLib);
        if (mounted) {
            syncPool(sections[1].body, favNodes, favItems);
            syncPool(sections[2].body, libNodes, libItems);
        }
    }

    bool pointOverMenu(float localX, float sy) const {
        if (openDrop == WDrop::None)
            return false;
        const float screenMenuY = dropMenuY + lastTopChromeH - lastScrollY;
        return sy >= lastTopChromeH && sy <= lastTopChromeH + lastViewH &&
               dropdownMenu.contains(localX, sy, dropMenuX, screenMenuY, dropMenuW);
    }

    WHit hitContent(float localX, float sy) const {
        if (openDrop != WDrop::None) {
            if (sy >= lastTopChromeH && sy <= lastTopChromeH + lastViewH) {
                const float screenMenuY = dropMenuY + lastTopChromeH - lastScrollY;
                const int optIdx = dropdownMenu.hitOption(localX, sy, dropMenuX, screenMenuY, dropMenuW);
                if (optIdx >= 0)
                    return {WPart::DropOption, optIdx};
            }
            return {WPart::Dismiss};
        }

        if (localX < 0.f || localX >= kContentW || sy < lastTopChromeH || sy >= lastTopChromeH + lastViewH)
            return {};
        const float py = sy - lastTopChromeH + lastScrollY;

        for (int s = 0; s < 3; ++s) {
            const auto &sec = sections[size_t(s)];
            if (!sec.visible)
                continue;
            if (py >= sec.y && py < sec.y + kSectionHeaderH) {
                if (localX >= kSectionSurfaceW - 26.f)
                    return {WPart::HeaderGrip, s};
                return {WPart::Header, s};
            }
        }

        const float bx = localX - kBodyX;
        if (bx < 0.f || bx >= kBodyW)
            return {};

        // Section 0: Switcher
        {
            const auto &sec = sections[0];
            if (sec.visible && shell.isSectionExpanded(pageIdx, sec.key) &&
                shell.sectionOpenFrac(pageIdx, sec.key) > 0.5f) {
                const float by = py - (sec.y + kSectionHeaderH + 8.f);
                if (by >= 0.f && by < sec.bodyH) {
                    if (!controls.config.wallpaperPath.empty() && bx >= kBodyW - 38.f && bx < kBodyW - 10.f &&
                        by >= 12.f && by < 40.f)
                        return {WPart::HeroFav};
                    if (by >= ySwitchBar && by < ySwitchBar + 36.f) {
                        const float bw = (kBodyW - 2.f * kBtnGap) / 3.f;
                        for (int k = 0; k < 3; ++k) {
                            const float x0 = float(k) * (bw + kBtnGap);
                            if (bx >= x0 && bx < x0 + bw)
                                return {WPart::SwitchBtn, 0, k};
                        }
                    }
                    if (by >= ySourceBar && by < ySourceBar + 34.f) {
                        const float bw = (kBodyW - kBtnGap) * 0.5f;
                        if (bx < bw)
                            return {WPart::SourceBtn, 0, 0};
                        if (bx >= bw + kBtnGap)
                            return {WPart::SourceBtn, 0, 1};
                    }
                    if (by >= yModeChoice && by < yModeChoice + ui_controls::kChoiceHeaderH)
                        return {WPart::ModeChoice};
                    if (by >= yCycleChoice && by < yCycleChoice + ui_controls::kChoiceHeaderH)
                        return {WPart::CycleChoice};
                    if (cycleOrderVisible) {
                        const int oi = orderStrip.hitIndex(bx, by, 0.f, yOrderStrip, kBodyW, 38.f);
                        if (oi >= 0)
                            return {WPart::OrderBtn, 0, oi};
                    }
                }
            }
        }

        // Section 1: Favorites
        {
            const auto &sec = sections[1];
            if (sec.visible && shell.isSectionExpanded(pageIdx, sec.key) &&
                shell.sectionOpenFrac(pageIdx, sec.key) > 0.5f) {
                const float by = py - (sec.y + kSectionHeaderH + 8.f);
                if (by >= 0.f && by < sec.bodyH) {
                    for (int i = 0; i < int(favNodes.size()); ++i) {
                        const auto &n = favNodes[size_t(i)];
                        if (bx >= n.localX && bx < n.localX + kThumbW && by >= n.localY && by < n.localY + kThumbH) {
                            if (bx >= n.localX + kThumbW - 30.f && bx < n.localX + kThumbW - 6.f &&
                                by >= n.localY + 6.f && by < n.localY + 30.f)
                                return {WPart::FavStar, i};
                            return {WPart::FavCard, i};
                        }
                    }
                }
            }
        }

        // Section 2: Library
        {
            const auto &sec = sections[2];
            if (sec.visible && shell.isSectionExpanded(pageIdx, sec.key) &&
                shell.sectionOpenFrac(pageIdx, sec.key) > 0.5f) {
                const float by = py - (sec.y + kSectionHeaderH + 8.f);
                if (by >= 0.f && by < sec.bodyH) {
                    if (by >= 6.f && by < 32.f) {
                        if (bx >= kBodyW - 34.f && bx < kBodyW - 8.f)
                            return {WPart::DirRefresh};
                        if (bx >= 8.f && bx < kBodyW - 40.f)
                            return {WPart::DirPick};
                    }
                    if (by >= 38.f && by < 64.f) {
                        if (bx >= 8.f && bx < 110.f)
                            return {WPart::SortDropTrigger};
                        if (bx >= 116.f && bx < 194.f)
                            return {WPart::RecursiveToggle};
                        const int oi = orientStrip.hitIndex(bx, by, 200.f, 38.f, kBodyW - 8.f - 200.f, 26.f);
                        if (oi >= 0)
                            return {WPart::OrientBtn, 0, oi};
                    }
                    if (libEmptyBtnVisible && by >= libEmptyBtnY && by < libEmptyBtnY + 34.f && bx >= 84.f &&
                        bx < kBodyW - 84.f)
                        return {WPart::EmptyPickDir};

                    for (int i = 0; i < int(libNodes.size()); ++i) {
                        const auto &n = libNodes[size_t(i)];
                        if (bx >= n.localX && bx < n.localX + kThumbW && by >= n.localY && by < n.localY + kThumbH) {
                            if (bx >= n.localX + kThumbW - 30.f && bx < n.localX + kThumbW - 6.f &&
                                by >= n.localY + 6.f && by < n.localY + 30.f)
                                return {WPart::LibStar, i};
                            return {WPart::LibCard, i};
                        }
                    }
                }
            }
        }

        return {};
    }

    void drawThumbGrid(Renderer &r, Node &bodyParent, const vector<ThumbItemData> &items, vector<ThumbCardNode> &nodes,
                       float startLocalY, float bodyAbsTop, WPart cardPart, WPart starPart, const WHit &hover,
                       bool &moving) {
        const bool evictFar = items.size() > kEvictThreshold;
        const string &activePath = controls.config.wallpaperPath;
        for (size_t i = 0; i < items.size(); ++i) {
            auto &node = nodes[i];
            const auto &item = items[i];
            const int col = int(i % 2);
            const int row = int(i / 2);
            node.localX = float(col) * (kThumbW + kGridGap);
            node.localY = startLocalY + float(row) * (kThumbH + kGridGap);
            node.absY = bodyAbsTop + node.localY;

            const float screenTop = node.absY - lastScrollY;
            const bool inView =
                screenTop + kThumbH >= -kVirtualVisibleMargin && screenTop <= lastViewH + kVirtualVisibleMargin;
            if (!inView) {
                if (node.root) {
                    node.root->setVisible(false);
                    if (evictFar && !node.loadedPath.empty() &&
                        (screenTop + kThumbH < -kVirtualEvictMargin || screenTop > lastViewH + kVirtualEvictMargin)) {
                        node.image->clear(r);
                        node.loadedPath.clear();
                    }
                }
                continue;
            }
            if (!node.root)
                mountThumbNode(node, bodyParent, r);
            node.root->setVisible(true);

            const bool isCurrent = !activePath.empty() && item.path == activePath;
            const bool isCardHover = hover.part == cardPart && hover.id == int(i);
            const bool isStarHover = hover.part == starPart && hover.id == int(i);
            const bool isCardPress = down.part == cardPart && down.id == int(i);
            const bool isStarPress = down.part == starPart && down.id == int(i);

            node.hover.target((isCardHover || isStarHover) ? 1.f : 0.f);
            node.pressed.target(isCardPress ? 1.f : 0.f);
            node.borderT.target(isCurrent ? 2.f : 0.f);

            moving |= node.hover.advance(fast, look.reduce);
            moving |= node.pressed.advance(fast, look.reduce);
            moving |= node.borderT.advance(fast, look.reduce);

            place(*node.root, node.localX, node.localY, kThumbW, kThumbH);
            node.root->setTransformOrigin(kThumbW * 0.5f, kThumbH * 0.5f);
            node.root->setScale(1.f - 0.015f * node.pressed.current);

            place(*node.bg, 0.f, 0.f, kThumbW, kThumbH);
            node.bg->setFill(look.controlSurface);
            place(*node.image, 0.f, 0.f, kThumbW, kThumbH);

            if (node.loadedPath != item.path) {
                node.loadedPath = item.path;
                node.image->setSourceFile(r, item.path, {.targetSize = 360});
            }

            const bool failed = node.image->loadState() == ImageLoadState::Failed;
            const bool ready = node.image->hasImage();
            node.image->setVisible(ready);
            node.stateLbl->setVisible(!ready);
            if (!ready) {
                node.stateLbl->setText(failed ? "无法预览" : "加载中…");
                node.stateLbl->setColor(secondary);
                alignText(r, *node.stateLbl, kThumbW * 0.5f, kThumbH * 0.45f, true);
            }

            place(*node.hoverVeil, 0.f, 0.f, kThumbW, kThumbH);
            node.hoverVeil->setOpacity(node.hover.current);

            place(*node.borderBox, 0.f, 0.f, kThumbW, kThumbH);
            if (node.borderT.current > 0.05f)
                node.borderBox->setBorder(look.accent, node.borderT.current);
            else
                node.borderBox->clearBorder();

            node.activeBadge->setVisible(isCurrent);
            if (isCurrent) {
                node.activeBadge->setFill(look.accent);
                place(*node.activeBadge, 6.f, 6.f, 22.f, 22.f);
            }

            node.star.draw(kThumbW - 30.f, 6.f, 24.f, 13.f, item.isFav, item.isFav || isCardHover || isStarHover,
                           isStarHover, isStarPress, look, moving, false);

            const string badge = shortDimBadge(item.width, item.height);
            float rightReserve = 8.f;
            if (!badge.empty()) {
                node.metaLbl->setVisible(true);
                node.metaLbl->setText(badge);
                node.metaLbl->measure(r);
                node.metaLbl->setPosition(round(kThumbW - 8.f - node.metaLbl->width()),
                                          round(kThumbH - 13.f - node.metaLbl->height() * 0.5f));
                rightReserve = node.metaLbl->width() + 14.f;
            } else {
                node.metaLbl->setVisible(false);
            }

            node.nameLbl->setText(item.stem);
            node.nameLbl->setMaxWidth(max(24.f, kThumbW - 8.f - rightReserve));
            alignText(r, *node.nameLbl, 8.f, kThumbH - 13.f);

            moving |= node.flash.draw(0.f, 0.f, kThumbW, kThumbH);
        }
    }

    float layoutSwitcherBody(Renderer &r, float bodyAbsTop, const WHit &hover, float spinAngle, bool &moving) {
        const auto *cat = controls.wallpaperCatalog;
        const string &curPath = controls.config.wallpaperPath;
        const int totalCount = cat ? int(cat->entries().size()) : 0;
        const int curIdx = (cat && !curPath.empty()) ? cat->indexOfPath(curPath) : -1;
        const bool curFav = isFavorite(curPath);

        float cy = 0.f;

        // 1. Current wallpaper hero card
        place(*heroCard, 0.f, cy, kBodyW, kHeroH);
        heroCard->setFill(cardBg);
        const float imgX = 6.f, imgY = 6.f, imgW = kBodyW - 12.f, imgH = kHeroH - 12.f;
        place(*heroFloor, imgX, imgY, imgW, imgH);
        place(*heroImage, imgX, imgY, imgW, imgH);

        if (heroLoadedPath != curPath) {
            heroLoadedPath = curPath;
            if (curPath.empty())
                heroImage->clear(r);
            else
                heroImage->setSourceFile(r, curPath, {.targetSize = 720});
        }
        const bool hasImg = !curPath.empty() && heroImage->hasImage();
        heroImage->setVisible(hasImg);
        heroEmptyIcon->setVisible(!hasImg);
        heroEmptyLbl->setVisible(!hasImg);
        if (!hasImg) {
            heroEmptyIcon->setPosition(round(kBodyW * 0.5f - 10.f), round(kHeroH * 0.5f - 22.f));
            heroEmptyLbl->setText(curPath.empty() ? "未设置壁纸"
                                                  : (heroImage->loadState() == ImageLoadState::Loading ? "加载预览…"
                                                                                                       : "壁纸不可用"));
            alignText(r, *heroEmptyLbl, kBodyW * 0.5f, kHeroH * 0.5f + 12.f, true);
        }

        if (curIdx >= 0 && totalCount > 0) {
            heroIndexPill->setVisible(true);
            heroIndexLbl->setText(to_string(curIdx + 1) + " / " + to_string(totalCount));
            heroIndexLbl->measure(r);
            const float pw = heroIndexLbl->width() + 14.f;
            place(*heroIndexPill, 12.f, 12.f, pw, 22.f);
            heroIndexLbl->setPosition(7.f, round((22.f - heroIndexLbl->height()) * 0.5f));
        } else {
            heroIndexPill->setVisible(false);
        }

        heroFav.draw(kBodyW - 38.f, 12.f, 28.f, 15.f, curFav, !curPath.empty(), hover.part == WPart::HeroFav,
                     down.part == WPart::HeroFav, look, moving, true);

        if (!curPath.empty()) {
            heroTitle->setVisible(true);
            heroMeta->setVisible(true);
            const fs::path fp(curPath);
            heroTitle->setText(fp.stem().string());
            heroTitle->setMaxWidth(imgW - 20.f);
            alignText(r, *heroTitle, 16.f, kHeroH - 36.f);

            string meta;
            int w = heroImage->sourceWidth(), h = heroImage->sourceHeight();
            uint64_t sz = 0;
            if (cat) {
                if (const auto *e = cat->findByPath(curPath)) {
                    if (w <= 0)
                        w = e->width;
                    if (h <= 0)
                        h = e->height;
                    sz = e->sizeBytes;
                }
            }
            if (w > 0 && h > 0)
                meta = wallpaper_util::formatWallpaperDims(w, h);
            if (sz > 0)
                meta += (meta.empty() ? "" : " · ") + wallpaper_util::formatFileSize(sz);
            if (meta.empty())
                meta = wallpaper_util::shortenHomePath(fp.parent_path().string());
            heroMeta->setText(meta);
            heroMeta->setMaxWidth(imgW - 20.f);
            alignText(r, *heroMeta, 16.f, kHeroH - 18.f);
        } else {
            heroTitle->setVisible(false);
            heroMeta->setVisible(false);
        }
        cy += kHeroH + 8.f;

        // 2. Switcher bar: Prev / Random / Next
        ySwitchBar = cy;
        const bool canStep = totalCount > 1 || (totalCount == 1 && curPath.empty()) ||
                             (totalCount == 0 && controls.config.wallpaperFavorites.size() > 1);
        const float swW = (kBodyW - 2.f * kBtnGap) / 3.f;
        for (int k = 0; k < 3; ++k) {
            switchBtns[size_t(k)].draw(r, float(k) * (swW + kBtnGap), cy, swW, 36.f,
                                       hover == WHit{WPart::SwitchBtn, 0, k}, down == WHit{WPart::SwitchBtn, 0, k},
                                       canStep, false, k == 1, false, false, spinAngle, look, moving);
        }
        cy += 36.f + 6.f;

        // 3. Source pickers: Pick File / Pick Dir
        ySourceBar = cy;
        const float srcW = (kBodyW - kBtnGap) * 0.5f;
        sourceBtns[0].draw(r, 0.f, cy, srcW, 34.f, hover == WHit{WPart::SourceBtn, 0, 0},
                           down == WHit{WPart::SourceBtn, 0, 0}, true, controls.wallpaperFilePickerBusy, false, false,
                           false, spinAngle, look, moving);
        sourceBtns[1].draw(r, srcW + kBtnGap, cy, srcW, 34.f, hover == WHit{WPart::SourceBtn, 0, 1},
                           down == WHit{WPart::SourceBtn, 0, 1}, true, controls.wallpaperDirPickerBusy, false, false,
                           false, spinAngle, look, moving);
        cy += 34.f + 8.f;

        // 4. Display mode canonical Choice dropdown (replaces 5-pill bespoke strip)
        yModeChoice = cy;
        const int modeIdx = activeModeIndex();
        modeChoice.draw(r, 0.f, cy, kBodyW, kWallpaperModes[size_t(modeIdx)].label, openDrop == WDrop::Mode,
                        hover.part == WPart::ModeChoice, down.part == WPart::ModeChoice, !controls.config.managed, look,
                        moving);
        if (activeDrop == WDrop::Mode) {
            dropMenuX = kBodyX;
            dropMenuY = bodyAbsTop + cy + ui_controls::kChoiceHeaderH + ui_controls::kDropdownGap;
            dropMenuW = kBodyW;
        }
        cy += ui_controls::kChoiceHeaderH + (activeDrop == WDrop::Mode ? dropdownMenu.pushHeight() : 0.f) + 8.f;

        // 5. Auto-cycle canonical Choice dropdown (replaces cramped 6-pill strip)
        yCycleChoice = cy;
        const int intIdx = activeIntervalIndex();
        cycleChoice.draw(r, 0.f, cy, kBodyW, kCycleIntervals[size_t(intIdx)].descLabel, openDrop == WDrop::Interval,
                         hover.part == WPart::CycleChoice, down.part == WPart::CycleChoice, !controls.config.managed,
                         look, moving);
        if (activeDrop == WDrop::Interval) {
            dropMenuX = kBodyX;
            dropMenuY = bodyAbsTop + cy + ui_controls::kChoiceHeaderH + ui_controls::kDropdownGap;
            dropMenuW = kBodyW;
        }
        cy += ui_controls::kChoiceHeaderH + (activeDrop == WDrop::Interval ? dropdownMenu.pushHeight() : 0.f);

        // 6. Auto-cycle order 2-way canonical SegmentedStrip (visible only when auto-cycle enabled)
        cycleOrderVisible = controls.config.wallpaperCycleInterval > 0;
        orderStrip.setVisible(cycleOrderVisible);
        if (cycleOrderVisible) {
            cy += 8.f;
            yOrderStrip = cy;
            const int activeOrder = controls.config.wallpaperCycleOrder == "random" ? 1 : 0;
            const int hovOrd = hover.part == WPart::OrderBtn ? hover.sub : -1;
            const int prsOrd = down.part == WPart::OrderBtn ? down.sub : -1;
            orderStrip.layout(r, 0.f, cy, kBodyW, 38.f, activeOrder, hovOrd, prsOrd, look, moving);
            cy += 38.f;
        }

        // 7. Optional error banner (with canonical flush-left 3px error bar)
        const string errMsg = !controls.wallpaperPathError.empty() ? controls.wallpaperPathError
                                                                   : controls.wallpaperDirError;
        errorBanner->setVisible(!errMsg.empty());
        if (!errMsg.empty()) {
            cy += 8.f;
            place(*errorBanner, 0.f, cy, kBodyW, 34.f);
            place(*errorStripe, 0.f, 6.f, 3.f, 22.f);
            errorLbl->setText(errMsg);
            errorLbl->setMaxWidth(kBodyW - 24.f);
            alignText(r, *errorLbl, 12.f, 17.f);
            cy += 34.f;
        }
        return cy;
    }

    float layoutFavoritesBody(Renderer &r, float bodyAbsTop, const WHit &hover, bool &moving) {
        favGridTopLocalY = 0.f;
        if (favItems.empty()) {
            favEmptyCard->setVisible(true);
            place(*favEmptyCard, 0.f, 0.f, kBodyW, 52.f);
            favEmptyIcon->setPosition(14.f, 16.f);
            favEmptyLbl->setText(lastQuery.empty() ? "点击壁纸右上角星标收藏常用壁纸" : "收藏中无匹配壁纸");
            favEmptyLbl->setMaxWidth(kBodyW - 52.f);
            alignText(r, *favEmptyLbl, 42.f, 26.f);
            return 52.f;
        }
        favEmptyCard->setVisible(false);
        drawThumbGrid(r, *sections[1].body, favItems, favNodes, 0.f, bodyAbsTop, WPart::FavCard, WPart::FavStar, hover,
                      moving);
        const int rows = int((favItems.size() + 1) / 2);
        return float(rows) * kThumbH + float(max(0, rows - 1)) * kGridGap;
    }

    float layoutLibraryBody(Renderer &r, float bodyAbsTop, const WHit &hover, float spinAngle, bool &moving) {
        const auto *cat = controls.wallpaperCatalog;
        const bool scanning = cat && cat->scanning();

        // 1. Toolbar card (72px)
        constexpr float toolbarH = 72.f;
        place(*libToolbar, 0.f, 0.f, kBodyW, toolbarH);
        libToolbar->setFill(cardBg);

        dirHover.target(hover.part == WPart::DirPick ? 1.f : 0.f);
        dirPress.target(down.part == WPart::DirPick ? 1.f : 0.f);
        moving |= dirHover.advance(fast, look.reduce);
        moving |= dirPress.advance(fast, look.reduce);
        const float dirW = kBodyW - 48.f;
        place(*dirClickBg, 8.f, 6.f, dirW, 26.f);
        dirClickBg->setFill(lerpColor(withAlpha(actionHover, 0.f), actionHover, dirHover.current));
        dirClickBg->setTransformOrigin(dirW * 0.5f, 13.f);
        dirClickBg->setScale(1.f - 0.015f * dirPress.current);
        dirIcon->setPosition(6.f, 6.f);
        const string shownDir = (cat && !cat->resolvedDir().empty())
                                    ? wallpaper_util::shortenHomePath(cat->resolvedDir())
                                    : (!controls.config.wallpaperDir.empty()
                                           ? wallpaper_util::shortenHomePath(controls.config.wallpaperDir)
                                           : string("点击选择壁纸目录"));
        dirPathLbl->setText(shownDir);
        dirPathLbl->setMaxWidth(max(24.f, dirW - 30.f));
        alignText(r, *dirPathLbl, 26.f, 13.f);
        moving |= dirFlash.draw(0.f, 0.f, dirW, 26.f);

        refreshBtn.draw(r, kBodyW - 34.f, 6.f, 26.f, 26.f, hover.part == WPart::DirRefresh,
                        down.part == WPart::DirRefresh, true, scanning, false, true, false, spinAngle, look, moving);

        // Bottom row of toolbar: Sort dropdown trigger (102) | Recursive toggle (78) | Orient segmented (148)
        const bool sortOpen = (openDrop == WDrop::Sort);
        sortHover.target((hover.part == WPart::SortDropTrigger || sortOpen) ? 1.f : 0.f);
        sortPress.target(down.part == WPart::SortDropTrigger ? 1.f : 0.f);
        sortBorder.target(sortOpen ? 1.5f : 0.f);
        moving |= sortHover.advance(fast, look.reduce);
        moving |= sortPress.advance(fast, look.reduce);
        moving |= sortBorder.advance(fast, look.reduce);
        const Color nestedBtn = inlineActionSurface(look);
        const Color btnHov = compositeVeil(nestedBtn, actionHover);
        place(*sortBtnBg, 8.f, 38.f, 102.f, 26.f);
        sortBtnBg->setFill(lerpColor(nestedBtn, btnHov, sortHover.current));
        sortBtnBg->setTransformOrigin(51.f, 13.f);
        sortBtnBg->setScale(1.f - 0.015f * sortPress.current);
        if (sortBorder.current > 0.05f)
            sortBtnBg->setBorder(look.accent, sortBorder.current);
        else
            sortBtnBg->clearBorder();
        sortBtnLbl->setText(kSortModes[size_t(activeSortIndex())].chipLabel);
        sortBtnLbl->setColor(look.ink);
        sortBtnLbl->setMaxWidth(76.f);
        alignText(r, *sortBtnLbl, 8.f, 13.f);
        sortArrowDown->setVisible(!sortOpen);
        sortArrowDown->setPosition(84.f, 7.f);
        sortArrowUp->setVisible(sortOpen);
        sortArrowUp->setPosition(84.f, 7.f);
        moving |= sortFlash.draw(0.f, 0.f, 102.f, 26.f);
        if (activeDrop == WDrop::Sort) {
            dropMenuX = kBodyX + 8.f;
            dropMenuY = bodyAbsTop + 64.f + ui_controls::kDropdownGap;
            dropMenuW = 152.f;
        }

        const bool recOn = controls.config.wallpaperRecursive;
        recBtn.draw(r, 116.f, 38.f, 78.f, 26.f, hover.part == WPart::RecursiveToggle,
                    down.part == WPart::RecursiveToggle, true, false, false, true, recOn, spinAngle, look, moving,
                    nullopt, recOn);

        const float orientW = kBodyW - 8.f - 200.f; // 148px
        const int activeOrient = orientFilter == OrientFilter::Landscape ? 1
                                 : orientFilter == OrientFilter::Portrait ? 2
                                                                          : 0;
        orientStrip.layout(r, 200.f, 38.f, orientW, 26.f, activeOrient,
                           hover.part == WPart::OrientBtn ? hover.sub : -1,
                           down.part == WPart::OrientBtn ? down.sub : -1, look, moving);

        libGridTopLocalY = toolbarH + 8.f;

        if (libItems.empty()) {
            libEmptyCard->setVisible(true);
            const bool showPick = !scanning && lastQuery.empty() && orientFilter == OrientFilter::All;
            libEmptyBtnVisible = showPick;
            const float emptyH = showPick ? 116.f : 72.f;
            place(*libEmptyCard, 0.f, libGridTopLocalY, kBodyW, emptyH);
            libEmptyIcon->setVisible(!scanning);
            libEmptySpinner->setVisible(scanning);
            if (scanning) {
                place(*libEmptySpinner, round(kBodyW * 0.5f - 10.f), 14.f, 20.f, 20.f);
                libEmptySpinner->setRotation(spinAngle);
                if (!look.reduce)
                    moving = true;
            } else {
                libEmptyIcon->setPosition(round(kBodyW * 0.5f - 10.f), 14.f);
            }
            string msg;
            if (scanning)
                msg = "正在扫描壁纸目录…";
            else if (!lastQuery.empty())
                msg = "未找到匹配壁纸";
            else if (orientFilter != OrientFilter::All)
                msg = orientFilter == OrientFilter::Landscape ? "当前目录下没有横屏壁纸" : "当前目录下没有竖屏壁纸";
            else if (cat && !cat->error().empty())
                msg = cat->error();
            else
                msg = "当前目录暂无可用壁纸";
            libEmptyLbl->setText(msg);
            alignText(r, *libEmptyLbl, kBodyW * 0.5f, 48.f, true);

            libEmptyPickBtn.setVisible(showPick);
            if (showPick) {
                libEmptyBtnY = libGridTopLocalY + 68.f;
                // inlineNested=true fixes light-mode contrast inside libEmptyCard (look.face)
                libEmptyPickBtn.draw(r, 84.f, 68.f, kBodyW - 168.f, 34.f, hover.part == WPart::EmptyPickDir,
                                     down.part == WPart::EmptyPickDir, true, controls.wallpaperDirPickerBusy, false,
                                     true, false, spinAngle, look, moving);
            }
            return libGridTopLocalY + emptyH;
        }

        libEmptyCard->setVisible(false);
        libEmptyBtnVisible = false;
        drawThumbGrid(r, *sections[2].body, libItems, libNodes, libGridTopLocalY, bodyAbsTop, WPart::LibCard,
                      WPart::LibStar, hover, moving);
        const int rows = int((libItems.size() + 1) / 2);
        return libGridTopLocalY + float(rows) * kThumbH + float(max(0, rows - 1)) * kGridGap;
    }

    float layoutAndDraw(Node &host, Renderer &r, float viewH, float scrollY, string_view foldedQuery, bool &moving) {
        ensureMounted(host, r);
        pageRoot->setVisible(true);
        lastViewH = viewH;
        lastScrollY = scrollY;
        lastTopChromeH = shell.topChromeHeight();
        lastContentX = shell.contentNode() ? shell.contentNode()->x() : 0.f;

        if (activeDrop != WDrop::None) {
            moving |= dropdownMenu.advance(look.reduce);
            if (openDrop == WDrop::None && !dropdownMenu.visible())
                activeDrop = WDrop::None;
        }
        if (foldedQuery != lastQuery && openDrop != WDrop::None) {
            openDrop = activeDrop = WDrop::None;
            dropdownMenu.jumpClosed();
        }

        rebuildFilteredItems(foldedQuery);

        const bool filtering = !foldedQuery.empty();
        const float localX = mouseX >= 0.f ? (mouseX - lastContentX) : -1.f;
        const WHit hover = hitContent(localX, mouseY);
        const float spinAngle = ui_controls::spinnerAngle(look.reduce);

        const auto &order = shell.sectionOrder(pageIdx);
        vector<int> ordered;
        ordered.reserve(3);
        for (const auto &k : order)
            if (const int idx = sectionIndexFor(k); idx >= 0)
                ordered.push_back(idx);
        for (int s = 0; s < 3; ++s)
            if (ranges::find(ordered, s) == ordered.end())
                ordered.push_back(s);

        const auto *cat = controls.wallpaperCatalog;
        const int totalCount = cat ? int(cat->entries().size()) : 0;
        const int curIdx = (cat && !controls.config.wallpaperPath.empty())
                               ? cat->indexOfPath(controls.config.wallpaperPath)
                               : -1;

        float y = 0.f;
        vector<SectionMetric> metrics;
        for (int s : ordered) {
            auto &sec = sections[size_t(s)];
            const bool showSec = !filtering || (s == 1 && !favItems.empty()) || s == 2;
            sec.visible = showSec;
            if (filtering)
                shell.setSectionSearchMatched(pageIdx, sec.key, showSec);
            if (!showSec) {
                sec.root->setVisible(false);
                continue;
            }
            sec.root->setVisible(true);
            sec.y = y;

            const bool expanded = shell.isSectionExpanded(pageIdx, sec.key);
            const float openFrac = shell.sectionOpenFrac(pageIdx, sec.key);
            const float chevFrac = shell.sectionChevronFrac(pageIdx, sec.key);
            const bool isDragging = shell.isDraggingSection(pageIdx, sec.key);
            const float bodyAbsTop = sec.y + kSectionHeaderH + 8.f;

            float bodyH = 0.f;
            if (openFrac > 0.001f) {
                if (s == 0)
                    bodyH = layoutSwitcherBody(r, bodyAbsTop, hover, spinAngle, moving);
                else if (s == 1)
                    bodyH = layoutFavoritesBody(r, bodyAbsTop, hover, moving);
                else
                    bodyH = layoutLibraryBody(r, bodyAbsTop, hover, spinAngle, moving);
            }
            sec.bodyH = bodyH;

            const float fullDrawerH = bodyH > 0.f ? (bodyH + 18.f) : 0.f;
            const float drawerH = round(fullDrawerH * clamp(openFrac, 0.f, 1.f));
            sec.totalH = kSectionHeaderH + drawerH;

            place(*sec.root, 0.f, sec.y, kSectionSurfaceW, sec.totalH);
            sec.root->setZIndex(isDragging ? 20 : 1);
            sec.root->setOpacity(isDragging ? 0.94f : 1.f);

            string summary;
            optional<Color> summaryCol;
            bool summaryMono = false;
            if (s == 0) {
                if (curIdx >= 0 && totalCount > 0) {
                    summary = to_string(curIdx + 1) + " / " + to_string(totalCount);
                    summaryMono = true;
                } else if (controls.config.wallpaperCycleInterval > 0) {
                    summary = "定时开启";
                    summaryCol = look.accent;
                }
            } else if (s == 1) {
                if (!favItems.empty()) {
                    summary = to_string(favItems.size()) + " 张";
                    summaryMono = true;
                }
            } else {
                if (cat && cat->scanning()) {
                    summary = "扫描中…";
                } else {
                    summary = to_string(libItems.size()) + " 张";
                    summaryMono = true;
                }
            }

            const bool hdrHover = (hover.part == WPart::Header || hover.part == WPart::HeaderGrip) && hover.id == s;
            sec.headerHover.target(hdrHover ? 1.f : 0.f);
            moving |= sec.headerHover.advance(fast, look.reduce);
            long long flashStart = shell.sectionFlashStart(pageIdx, sec.key);
            shell.syncRetainedSectionHeader(r, sec.header, sec.title, summary, summaryCol, openFrac, isDragging,
                                            sec.headerHover.current, chevFrac, flashStart, sec.totalH, moving,
                                            summaryMono);
            if (!flashStart)
                shell.clearSectionFlash(pageIdx, sec.key);

            const float clampedOpen = clamp(openFrac, 0.f, 1.f);
            place(*sec.drawer, 0.f, kSectionHeaderH, kSectionSurfaceW, drawerH);
            sec.drawer->setVisible(drawerH > 0.5f);
            sec.drawer->setOpacity(look.reduce ? 1.f : min(1.f, clampedOpen / 0.40f));
            place(*sec.body, kBodyX, round(8.f - (1.f - clampedOpen) * 10.f), kBodyW, bodyH);

            metrics.push_back({sec.key, expanded, sec.y, sec.y + sec.totalH, sec.y + kSectionHeaderH * 0.5f});
            y += sec.totalH + kSectionGap;
        }

        shell.setSectionMetrics(std::move(metrics));

        if (ensureMenuVisible && openDrop != WDrop::None) {
            ensureMenuVisible = false;
            const float neededBottom = dropMenuY + dropdownMenu.targetHeight + 12.f;
            if (neededBottom > shell.scrollTargetY() + viewH)
                shell.setScrollTarget(max(0.f, neededBottom - viewH), false);
        }

        if (activeDrop != WDrop::None && dropdownMenu.visible()) {
            const WDrop kind = activeDrop;
            moving |= dropdownMenu.layoutAndDraw(
                r, dropMenuX, dropMenuY, dropMenuW, dropOptionCount(kind),
                [&](int idx) { return dropOptionLabel(kind, idx); }, dropSelectedIndex(kind), dropHighlighted, look,
                13.f);
        }

        if (!pendingFocusPath.empty()) {
            const string target = exchange(pendingFocusPath, {});
            for (size_t i = 0; i < libItems.size(); ++i) {
                if (libItems[i].path == target) {
                    shell.ensureSectionExpanded(pageIdx, "library", false);
                    const float targetScroll = max(0.f, libNodes[i].absY - max(0.f, (viewH - kThumbH) * 0.5f));
                    shell.setScrollTarget(targetScroll, false);
                    if (libNodes[i].root)
                        libNodes[i].flash.restart(look.reduce);
                    break;
                }
            }
        }

        return max(y, 1.f);
    }

    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH) {
        using P = PointerEvent::Type;
        mouseX = e.sx;
        mouseY = e.sy;
        lastContentX = contentX;
        lastTopChromeH = topChromeH;
        lastViewH = viewH;

        const float localX = e.sx - contentX;
        const WHit at = hitContent(localX, e.sy);

        if (e.type == P::Motion) {
            if (at.part == WPart::DropOption)
                dropHighlighted = at.id;
            return openDrop != WDrop::None;
        }
        if (e.type != P::Button || e.button != BTN_LEFT)
            return false;

        if (e.pressed) {
            down = at;
            if (at.part == WPart::HeaderGrip && at.id >= 0 && at.id < 3) {
                shell.beginHeaderReorder(pageIdx, sections[size_t(at.id)].key, e.sy);
                return true;
            }
            return at.part != WPart::None;
        }

        const WHit start = exchange(down, WHit{});
        if (at != start)
            return false;

        switch (at.part) {
        case WPart::Dismiss:
            dismissMenu();
            return true;
        case WPart::DropOption:
            dropdownMenu.flashOption(at.id, look.reduce);
            commitDropOption(openDrop, at.id);
            dismissMenu();
            return true;
        case WPart::Header:
        case WPart::HeaderGrip:
            if (at.id >= 0 && at.id < 3) {
                const auto &sk = sections[size_t(at.id)].key;
                shell.setSectionExpanded(pageIdx, sk, !shell.isSectionExpanded(pageIdx, sk), true);
            }
            return true;
        case WPart::HeroFav:
            if (!controls.config.wallpaperPath.empty()) {
                heroFav.flash.restart(look.reduce);
                toggleFavorite(controls.config.wallpaperPath);
            }
            return true;
        case WPart::SwitchBtn:
            if (at.sub >= 0 && at.sub < 3) {
                switchBtns[size_t(at.sub)].triggerFlash(look.reduce);
                if (controls.onStepWallpaper)
                    controls.onStepWallpaper(at.sub == 0 ? -1 : (at.sub == 1 ? 0 : 1));
            }
            return true;
        case WPart::SourceBtn:
            if (at.sub == 0) {
                sourceBtns[0].triggerFlash(look.reduce);
                if (controls.onPickWallpaperFile)
                    controls.onPickWallpaperFile();
            } else if (at.sub == 1) {
                sourceBtns[1].triggerFlash(look.reduce);
                if (controls.onPickWallpaperDir)
                    controls.onPickWallpaperDir();
            }
            return true;
        case WPart::ModeChoice:
            if (!controls.config.managed) {
                modeChoice.triggerFlash(look.reduce);
                toggleDrop(WDrop::Mode);
            }
            return true;
        case WPart::CycleChoice:
            if (!controls.config.managed) {
                cycleChoice.triggerFlash(look.reduce);
                toggleDrop(WDrop::Interval);
            }
            return true;
        case WPart::OrderBtn:
            if (at.sub == 0 || at.sub == 1) {
                orderStrip.flash(at.sub, look.reduce);
                writeAppearanceSetting("wallpaperCycleOrder", Json(at.sub == 1 ? "random" : "sequential").dump());
            }
            return true;
        case WPart::DirPick:
        case WPart::EmptyPickDir:
            if (at.part == WPart::DirPick)
                dirFlash.restart(look.reduce);
            else
                libEmptyPickBtn.triggerFlash(look.reduce);
            if (controls.onPickWallpaperDir)
                controls.onPickWallpaperDir();
            return true;
        case WPart::DirRefresh:
            refreshBtn.triggerFlash(look.reduce);
            if (controls.onRefreshWallpaperCatalog)
                controls.onRefreshWallpaperCatalog();
            return true;
        case WPart::SortDropTrigger:
            sortFlash.restart(look.reduce);
            toggleDrop(WDrop::Sort);
            return true;
        case WPart::RecursiveToggle:
            recBtn.triggerFlash(look.reduce);
            writeAppearanceSetting("wallpaperRecursive", Json(!controls.config.wallpaperRecursive).dump());
            return true;
        case WPart::OrientBtn:
            if (at.sub >= 0 && at.sub < 3) {
                orientStrip.flash(at.sub, look.reduce);
                orientFilter = at.sub == 1 ? OrientFilter::Landscape
                               : at.sub == 2 ? OrientFilter::Portrait
                                             : OrientFilter::All;
                itemsDirty = true;
                shell.markDirty();
            }
            return true;
        case WPart::FavCard:
            if (at.id >= 0 && at.id < int(favItems.size())) {
                if (favNodes[size_t(at.id)].root)
                    favNodes[size_t(at.id)].flash.restart(look.reduce);
                if (controls.onSetWallpaper)
                    controls.onSetWallpaper(favItems[size_t(at.id)].path, shell.targetOutput(), true, e.sx,
                                            e.sy + float(shell.topInset()));
            }
            return true;
        case WPart::FavStar:
            if (at.id >= 0 && at.id < int(favItems.size())) {
                if (favNodes[size_t(at.id)].root)
                    favNodes[size_t(at.id)].star.flash.restart(look.reduce);
                toggleFavorite(favItems[size_t(at.id)].path);
            }
            return true;
        case WPart::LibCard:
            if (at.id >= 0 && at.id < int(libItems.size())) {
                if (libNodes[size_t(at.id)].root)
                    libNodes[size_t(at.id)].flash.restart(look.reduce);
                if (controls.onSetWallpaper)
                    controls.onSetWallpaper(libItems[size_t(at.id)].path, shell.targetOutput(), true, e.sx,
                                            e.sy + float(shell.topInset()));
            }
            return true;
        case WPart::LibStar:
            if (at.id >= 0 && at.id < int(libItems.size())) {
                if (libNodes[size_t(at.id)].root)
                    libNodes[size_t(at.id)].star.flash.restart(look.reduce);
                toggleFavorite(libItems[size_t(at.id)].path);
            }
            return true;
        default:
            return false;
        }
    }

    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH) {
        lastContentX = contentX;
        lastTopChromeH = topChromeH;
        if (openDrop != WDrop::None) {
            if (pointOverMenu(sx - contentX, sy) && dropdownMenu.scrollWheel(delta, dropOptionCount(openDrop)))
                return true;
            dismissMenu();
        }
        return false;
    }

    bool handleKey(const KeyboardEvent &e) {
        if (openDrop != WDrop::None) {
            if (!e.pressed)
                return true;
            const auto sym = e.sym;
            if (sym == XKB_KEY_Tab) {
                dismissMenu();
                return true;
            }
            if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) {
                if (!e.repeat)
                    commitDropOption(openDrop, dropHighlighted);
                dismissMenu();
                return true;
            }
            const int cnt = dropOptionCount(openDrop);
            int n = dropHighlighted;
            if (sym == XKB_KEY_Home) n = 0;
            else if (sym == XKB_KEY_End) n = cnt - 1;
            else if (sym == XKB_KEY_Down) ++n;
            else if (sym == XKB_KEY_Up) --n;
            dropHighlighted = clamp(n, 0, max(0, cnt - 1));
            dropdownMenu.firstOption =
                clamp(dropdownMenu.firstOption, max(0, dropHighlighted - dropdownMenu.visibleCount + 1),
                      min(dropHighlighted, max(0, cnt - dropdownMenu.visibleCount)));
            return true;
        }
        if (!e.pressed || shell.editorOwner() != SidebarShell::EditorOwner::None)
            return false;
        if (e.sym == XKB_KEY_bracketleft || e.sym == XKB_KEY_Left) {
            if (controls.onStepWallpaper)
                controls.onStepWallpaper(-1);
            return true;
        }
        if (e.sym == XKB_KEY_bracketright || e.sym == XKB_KEY_Right) {
            if (controls.onStepWallpaper)
                controls.onStepWallpaper(1);
            return true;
        }
        if (e.sym == XKB_KEY_r || e.sym == XKB_KEY_R) {
            if (controls.onStepWallpaper)
                controls.onStepWallpaper(0);
            return true;
        }
        return false;
    }
};

WallpaperPage::WallpaperPage(SidebarShell &shell, Controls &controls, int pageIndex)
    : d(make_unique<Impl>(shell, controls, pageIndex)) {}
WallpaperPage::~WallpaperPage() = default;

vector<SubSectionDef> WallpaperPage::defaultSubSections() const {
    return {
        {"switcher", "切换控制", "icons/shuffle.svg"},
        {"favorites", "收藏壁纸", "icons/star.svg"},
        {"library", "壁纸库", "icons/folder.svg"},
    };
}

string WallpaperPage::badge() const {
    if (!d->controls.wallpaperCatalog || !d->controls.wallpaperCatalog->loaded())
        return {};
    const size_t n = d->controls.wallpaperCatalog->entries().size();
    return n > 0 ? to_string(n) : string{};
}

vector<BottomAction> WallpaperPage::bottomActions() const {
    const bool scanning = d->controls.wallpaperCatalog && d->controls.wallpaperCatalog->scanning();
    return {
        {.id = "wallpaper-random",
         .iconPath = "icons/shuffle.svg",
         .label = "随机壁纸",
         .active = false,
         .busy = false,
         .onInvoke =
             [this] {
                 if (d->controls.onStepWallpaper)
                     d->controls.onStepWallpaper(0);
             }},
        {.id = "wallpaper-refresh",
         .iconPath = "icons/refresh.svg",
         .label = scanning ? "正在刷新…" : "刷新目录",
         .active = scanning,
         .busy = scanning,
         .onInvoke =
             [this] {
                 if (d->controls.onRefreshWallpaperCatalog)
                     d->controls.onRefreshWallpaperCatalog();
             }},
    };
}

float WallpaperPage::layoutAndDraw(Node &host, Renderer &r, float viewH, float scrollY, string_view foldedQuery,
                                   bool &moving) {
    return d->layoutAndDraw(host, r, viewH, scrollY, foldedQuery, moving);
}

void WallpaperPage::hide() {
    d->down = {};
    if (d->openDrop != WDrop::None)
        d->dismissMenu();
    if (d->pageRoot)
        d->pageRoot->setVisible(false);
}

void WallpaperPage::refresh() {
    d->syncColors();
    d->itemsDirty = true;
}

void WallpaperPage::onLookChanged(const SidebarColors &) { d->syncColors(); }

void WallpaperPage::onOpen() {
    d->syncColors();
    d->down = {};
    d->itemsDirty = true;
    d->orderStrip.resetSlide();
    d->orientStrip.resetSlide();
    d->openDrop = d->activeDrop = WDrop::None;
    d->dropdownMenu.jumpClosed();
    if (d->controls.onWallpaperPageOpened)
        d->controls.onWallpaperPageOpened();
}

void WallpaperPage::onClose() {
    d->down = {};
    d->openDrop = d->activeDrop = WDrop::None;
    d->dropdownMenu.jumpClosed();
}

void WallpaperPage::onSectionCollapsed(string_view secKey) {
    if (d->openDrop == WDrop::None)
        return;
    if ((secKey == "switcher" && (d->openDrop == WDrop::Mode || d->openDrop == WDrop::Interval)) ||
        (secKey == "library" && d->openDrop == WDrop::Sort)) {
        d->dismissMenu();
    }
}

bool WallpaperPage::hasDropdownOpen() const { return d->openDrop != WDrop::None; }
void WallpaperPage::dismissDropdown() { d->dismissMenu(); }

void WallpaperPage::focusWallpaperPath(string_view path) {
    if (path.empty())
        return;
    d->orientFilter = OrientFilter::All;
    d->itemsDirty = true;
    d->pendingFocusPath = string(path);
    d->shell.ensureSectionExpanded(d->pageIdx, "library", false);
    d->shell.markDirty();
}

vector<SearchHit> WallpaperPage::searchHits(string_view foldedQuery) const {
    vector<SearchHit> out;
    if (foldedQuery.empty())
        return out;

    const auto matchTerm = [&](string_view hay) { return fold(string(hay)).contains(foldedQuery); };
    if (matchTerm("壁纸切换 随机壁纸 定时切换 自动切换 显示模式 switcher random cycle")) {
        out.push_back({.pageIdx = d->pageIdx,
                       .sectionKey = "switcher",
                       .itemKey = "switcher",
                       .rowIndex = -1,
                       .title = "壁纸切换与定时轮换",
                       .subtitle = "切换控制",
                       .stateText = d->controls.config.wallpaperCycleInterval > 0 ? "定时开启" : "",
                       .iconRel = "icons/shuffle.svg",
                       .accentState = d->controls.config.wallpaperCycleInterval > 0});
    }

    const auto *cat = d->controls.wallpaperCatalog;
    if (!cat)
        return out;
    const string &activePath = d->controls.config.wallpaperPath;
    constexpr size_t kMaxCrossHits = 24;
    for (const auto &e : cat->entries()) {
        if (out.size() >= kMaxCrossHits)
            break;
        if (!e.foldedSearch.contains(foldedQuery))
            continue;
        const bool isCurrent = !activePath.empty() && e.path == activePath;
        out.push_back({.pageIdx = d->pageIdx,
                       .sectionKey = "library",
                       .itemKey = e.path,
                       .rowIndex = -1,
                       .title = e.stem,
                       .subtitle = e.parentLabel.empty() ? wallpaper_util::formatWallpaperDims(e.width, e.height)
                                                         : e.parentLabel,
                       .stateText = isCurrent ? "当前" : shortDimBadge(e.width, e.height),
                       .iconRel = "icons/wallpaper.svg",
                       .accentState = isCurrent});
    }
    return out;
}

bool WallpaperPage::handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH) {
    return d->handlePointer(e, contentX, topChromeH, viewH);
}

bool WallpaperPage::handleWheel(float delta, float sx, float sy, float contentX, float topChromeH) {
    return d->handleWheel(delta, sx, sy, contentX, topChromeH);
}

bool WallpaperPage::handleKey(const KeyboardEvent &e) { return d->handleKey(e); }

void WallpaperPage::onPointerLeave() {
    d->mouseX = d->mouseY = -1.f;
    d->down = {};
}

} // namespace sidebar
