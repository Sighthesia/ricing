#include "wallpaper_page.h"
#include "config_store.h"
#include "wallpaper_catalog.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <linux/input-event-codes.h>
#include <numbers>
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
    {"crop", "裁剪"},
    {"fit", "完整"},
    {"stretch", "拉伸"},
    {"tile", "平铺"},
    {"center", "居中"},
}};

struct IntervalSpec {
    int minutes;
    const char *shortLabel;
    const char *descLabel;
};
constexpr array<IntervalSpec, 6> kCycleIntervals = {{
    {0, "关闭", "已关闭"},
    {5, "5分", "每 5 分钟"},
    {15, "15分", "每 15 分钟"},
    {30, "30分", "每 30 分钟"},
    {60, "1时", "每 1 小时"},
    {1440, "每天", "每天"},
}};

enum class OrientFilter { All, Landscape, Portrait };

enum class WPart {
    None,
    Header,
    HeaderGrip,
    HeroFav,
    SwitchBtn,    // sub: 0=prev, 1=random, 2=next
    SourceBtn,    // sub: 0=pick file, 1=pick dir
    ModeBtn,      // sub: 0..4
    IntervalBtn,  // sub: 0..5
    OrderBtn,     // sub: 0=sequential, 1=random
    DirPick,      // click directory path in library toolbar
    DirRefresh,
    SortCycle,
    RecursiveToggle,
    OrientBtn,    // sub: 0=all, 1=landscape, 2=portrait
    EmptyPickDir, // pick dir button in empty library state
    FavCard,      // id = index in favItems
    FavStar,      // id = index in favItems
    LibCard,      // id = index in libItems
    LibStar,      // id = index in libItems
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

struct ActionBtnNode {
    Box *bg = nullptr;
    Image *icon = nullptr;
    Node *spinner = nullptr;
    Label *lbl = nullptr;
    Pulse flash{};
    Tween hover{}, pressed{};
};

struct PillNode {
    Box *bg = nullptr;
    Label *lbl = nullptr;
    Pulse flash{};
    Tween hover{}, pressed{};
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
    Box *starBg = nullptr;
    Image *starOutline = nullptr;
    Image *starFilled = nullptr;
    Label *nameLbl = nullptr;
    Label *metaLbl = nullptr;
    Label *stateLbl = nullptr;
    Pulse flash{};
    Pulse starFlash{};
    Tween hover{}, pressed{}, borderT{}, starVis{}, starHover{}, starPress{};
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
    Color panelBg{}, sectionBg{}, cardBg{}, actionBg{}, actionHover{}, primaryHover{}, dividerCol{}, secondary{};

    array<WSectionSlot, 3> sections{}; // 0=switcher, 1=favorites, 2=library

    // --- Section 0: Switcher Controls ---
    Box *heroCard = nullptr;
    Box *heroFloor = nullptr;
    Image *heroImage = nullptr;
    Box *heroEmptyIconWrap = nullptr;
    Image *heroEmptyIcon = nullptr;
    Label *heroEmptyLbl = nullptr;
    Box *heroIndexPill = nullptr;
    Label *heroIndexLbl = nullptr;
    Box *heroFavBg = nullptr;
    Image *heroFavOutline = nullptr;
    Image *heroFavFilled = nullptr;
    Pulse heroFavFlash{};
    Tween heroFavHover{}, heroFavPress{};
    Label *heroTitle = nullptr;
    Label *heroMeta = nullptr;
    string heroLoadedPath;

    array<ActionBtnNode, 3> switchBtns{}; // prev, random, next
    array<ActionBtnNode, 2> sourceBtns{}; // pick file, pick dir

    Box *modeCard = nullptr;
    Label *modeTitle = nullptr;
    Box *modeWell = nullptr;
    Box *modeActivePill = nullptr;
    Tween modeSlide{};
    bool modeSlideInit = false;
    array<PillNode, 5> modeBtns{};

    Box *cycleCard = nullptr;
    Label *cycleTitle = nullptr;
    Label *cycleStatus = nullptr;
    Box *cycleWell = nullptr;
    Box *intervalActivePill = nullptr;
    Tween intervalSlide{};
    bool intervalSlideInit = false;
    array<PillNode, 6> intervalBtns{};
    Box *orderWell = nullptr;
    Box *orderActivePill = nullptr;
    Tween orderSlide{};
    bool orderSlideInit = false;
    array<PillNode, 2> orderBtns{};

    Box *errorBanner = nullptr;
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
    Box *refreshBtnBg = nullptr;
    Image *refreshIcon = nullptr;
    Node *refreshSpinner = nullptr;
    Pulse refreshFlash{};
    Tween refreshHover{}, refreshPress{};

    Box *sortChipBg = nullptr;
    Label *sortChipLbl = nullptr;
    Pulse sortFlash{};
    Tween sortHover{}, sortPress{};

    Box *recChipBg = nullptr;
    Label *recChipLbl = nullptr;
    Pulse recFlash{};
    Tween recHover{}, recPress{};

    Box *orientWell = nullptr;
    Box *orientActivePill = nullptr;
    Tween orientSlide{};
    bool orientSlideInit = false;
    array<PillNode, 3> orientBtns{};

    Box *libEmptyCard = nullptr;
    Image *libEmptyIcon = nullptr;
    Node *libEmptySpinner = nullptr;
    Label *libEmptyLbl = nullptr;
    ActionBtnNode libEmptyPickBtn{};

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
    float ySwitchBar = 0.f, ySourceBar = 0.f, yModeCard = 0.f, yCycleCard = 0.f;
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
        panelBg = sc.panelBg;
        sectionBg = sc.sectionBg;
        cardBg = sc.cardBg;
        actionBg = sc.actionBg;
        actionHover = sc.actionHover;
        primaryHover = sc.primaryHover;
        dividerCol = sc.dividerCol;
        secondary = sc.secondary;

        if (!mounted)
            return;

        heroCard->setFill(cardBg);
        heroFloor->setFill(look.controlSurface);
        heroEmptyIcon->setForegroundTint(fixedColorSpec(secondary));
        heroEmptyLbl->setColor(secondary);
        heroFavFilled->setForegroundTint(fixedColorSpec(look.gold));
        heroFavFlash.recolor(look, choiceRadius);

        for (auto &b : switchBtns) {
            ui_controls::recolorSpinner(b.spinner, look);
            b.flash.recolor(look, choiceRadius);
        }
        for (auto &b : sourceBtns) {
            ui_controls::recolorSpinner(b.spinner, look);
            b.flash.recolor(look, choiceRadius);
        }

        modeCard->setFill(cardBg);
        modeTitle->setColor(look.inactive);
        modeWell->setFill(look.track);
        modeActivePill->setFill(look.accent);
        for (auto &p : modeBtns)
            p.flash.recolor(look, 4.f);

        cycleCard->setFill(cardBg);
        cycleTitle->setColor(look.inactive);
        cycleWell->setFill(look.track);
        intervalActivePill->setFill(look.accent);
        for (auto &p : intervalBtns)
            p.flash.recolor(look, 4.f);
        orderWell->setFill(look.track);
        orderActivePill->setFill(look.accent);
        for (auto &p : orderBtns)
            p.flash.recolor(look, 4.f);

        errorBanner->setFill(dangerSurface(look));
        errorLbl->setColor(look.error);

        favEmptyCard->setFill(cardBg);
        favEmptyIcon->setForegroundTint(fixedColorSpec(secondary));
        favEmptyLbl->setColor(secondary);

        libToolbar->setFill(cardBg);
        dirIcon->setForegroundTint(fixedColorSpec(look.accent));
        dirPathLbl->setColor(look.ink);
        dirFlash.recolor(look, 4.f);
        refreshIcon->setForegroundTint(fixedColorSpec(look.ink));
        ui_controls::recolorSpinner(refreshSpinner, look);
        refreshFlash.recolor(look, choiceRadius);
        sortFlash.recolor(look, choiceRadius);
        recFlash.recolor(look, choiceRadius);
        orientWell->setFill(look.track);
        orientActivePill->setFill(look.accent);
        for (auto &p : orientBtns)
            p.flash.recolor(look, 4.f);

        libEmptyCard->setFill(cardBg);
        libEmptyIcon->setForegroundTint(fixedColorSpec(secondary));
        ui_controls::recolorSpinner(libEmptySpinner, look);
        libEmptyLbl->setColor(secondary);
        ui_controls::recolorSpinner(libEmptyPickBtn.spinner, look);
        libEmptyPickBtn.flash.recolor(look, choiceRadius);

        auto recolorThumbs = [&](vector<ThumbCardNode> &nodes) {
            for (auto &c : nodes) {
                if (!c.root)
                    continue;
                c.bg->setFill(look.controlSurface);
                c.hoverVeil->setFill(actionHover);
                c.activeBadge->setFill(look.accent);
                c.activeCheck->setForegroundTint(fixedColorSpec(look.onPrimary));
                c.starFilled->setForegroundTint(fixedColorSpec(look.gold));
                c.flash.recolor(look, cardRadius);
                c.starFlash.recolor(look, choiceRadius);
            }
        };
        recolorThumbs(favNodes);
        recolorThumbs(libNodes);
    }

    void teardownThumbPool(Node *bodyParent, vector<ThumbCardNode> &pool) {
        if (bodyParent) {
            for (auto &c : pool)
                if (c.root)
                    bodyParent->removeChild(c.root);
        }
        pool.clear();
    }

    void teardownTree() {
        if (hostNode && pageRoot)
            hostNode->removeChild(pageRoot);
        pageRoot = nullptr;
        favNodes.clear();
        libNodes.clear();
        for (auto &s : sections) {
            s.root = s.drawer = s.body = nullptr;
            s.header = {};
        }
        mounted = false;
    }

    void mountActionBtn(Node &parent, Renderer &r, ActionBtnNode &btn, const char *iconName, const char *text,
                        float radius) {
        btn.bg = box(parent, actionBg, radius);
        btn.bg->setZIndex(2);
        btn.icon = svg(*btn.bg, r, iconName, 14.f, look.ink);
        btn.icon->setZIndex(2);
        btn.spinner = ui_controls::addSpinner(*btn.bg, 0.f, 0.f, 14.f, look);
        btn.spinner->setZIndex(2);
        btn.spinner->setVisible(false);
        btn.lbl = label(*btn.bg, text, 12.f, look.ink, FontWeight::Bold);
        btn.lbl->setZIndex(2);
        btn.flash.mount(*btn.bg, look, radius);
    }

    void mountPill(Node &parent, PillNode &p, const char *text, float radius) {
        p.bg = box(parent, transparent, radius);
        p.bg->setZIndex(2);
        p.lbl = label(*p.bg, text, 11.f, look.ink, FontWeight::SemiBold);
        p.lbl->setZIndex(2);
        p.flash.mount(*p.bg, look, radius);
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

        node.starBg = box(*node.root, rgba(0.f, 0.f, 0.f, 0.48f), choiceRadius);
        node.starBg->setZIndex(5);
        node.starOutline = svg(*node.starBg, r, "star.svg", 13.f, hex("#FFFFFF"));
        node.starOutline->setPosition(5.5f, 5.5f);
        node.starFilled = svg(*node.starBg, r, "star-filled.svg", 13.f, look.gold);
        node.starFilled->setPosition(5.5f, 5.5f);
        node.starFlash.mount(*node.starBg, look, choiceRadius);

        node.nameLbl = label(*node.root, "", 12.f, hex("#FFFFFF"), FontWeight::SemiBold);
        node.nameLbl->setZIndex(4);
        node.metaLbl = label(*node.root, "", 10.f, rgba(1.f, 1.f, 1.f, 0.78f), FontWeight::Normal);
        node.metaLbl->setFontFamily(controls.config.monoFontFamily.empty() ? "monospace"
                                                                           : controls.config.monoFontFamily);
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

        heroEmptyIconWrap = box(*heroCard, transparent, 0.f);
        heroEmptyIconWrap->setZIndex(3);
        heroEmptyIcon = svg(*heroEmptyIconWrap, r, "wallpaper.svg", 20.f, secondary);
        heroEmptyLbl = label(*heroCard, "未设置壁纸", 12.f, secondary);
        heroEmptyLbl->setZIndex(3);

        heroIndexPill = box(*heroCard, rgba(0.f, 0.f, 0.f, 0.54f), 4.f);
        heroIndexPill->setZIndex(4);
        heroIndexLbl = label(*heroIndexPill, "", 11.f, hex("#FFFFFF"), FontWeight::SemiBold);
        heroIndexLbl->setFontFamily(controls.config.monoFontFamily.empty() ? "monospace"
                                                                          : controls.config.monoFontFamily);

        heroFavBg = box(*heroCard, rgba(0.f, 0.f, 0.f, 0.48f), choiceRadius);
        heroFavBg->setZIndex(5);
        heroFavOutline = svg(*heroFavBg, r, "star.svg", 15.f, hex("#FFFFFF"));
        heroFavOutline->setPosition(6.5f, 6.5f);
        heroFavFilled = svg(*heroFavBg, r, "star-filled.svg", 15.f, look.gold);
        heroFavFilled->setPosition(6.5f, 6.5f);
        heroFavFlash.mount(*heroFavBg, look, choiceRadius);

        heroTitle = label(*heroCard, "", 13.f, hex("#FFFFFF"), FontWeight::SemiBold);
        heroTitle->setZIndex(4);
        heroMeta = label(*heroCard, "", 11.f, rgba(1.f, 1.f, 1.f, 0.78f), FontWeight::Normal);
        heroMeta->setFontFamily(controls.config.monoFontFamily.empty() ? "monospace"
                                                                       : controls.config.monoFontFamily);
        heroMeta->setZIndex(4);

        mountActionBtn(b0, r, switchBtns[0], "previous.svg", "上一张", choiceRadius);
        mountActionBtn(b0, r, switchBtns[1], "shuffle.svg", "随机", choiceRadius);
        mountActionBtn(b0, r, switchBtns[2], "next.svg", "下一张", choiceRadius);

        mountActionBtn(b0, r, sourceBtns[0], "folder.svg", "选择文件", choiceRadius);
        mountActionBtn(b0, r, sourceBtns[1], "folder.svg", "更换目录", choiceRadius);

        modeCard = box(b0, cardBg, cardRadius);
        modeCard->setZIndex(1);
        modeTitle = label(*modeCard, "显示模式", 11.f, look.inactive);
        modeWell = box(*modeCard, look.track, choiceRadius);
        modeActivePill = box(*modeWell, look.accent, 4.f);
        modeActivePill->setZIndex(1);
        for (size_t i = 0; i < kWallpaperModes.size(); ++i)
            mountPill(*modeWell, modeBtns[i], kWallpaperModes[i].label, 4.f);

        cycleCard = box(b0, cardBg, cardRadius);
        cycleCard->setZIndex(1);
        cycleTitle = label(*cycleCard, "定时自动切换", 11.f, look.inactive);
        cycleStatus = label(*cycleCard, "", 11.f, secondary);
        cycleWell = box(*cycleCard, look.track, choiceRadius);
        intervalActivePill = box(*cycleWell, look.accent, 4.f);
        intervalActivePill->setZIndex(1);
        for (size_t i = 0; i < kCycleIntervals.size(); ++i)
            mountPill(*cycleWell, intervalBtns[i], kCycleIntervals[i].shortLabel, 4.f);
        orderWell = box(*cycleCard, look.track, choiceRadius);
        orderActivePill = box(*orderWell, look.accent, 4.f);
        orderActivePill->setZIndex(1);
        mountPill(*orderWell, orderBtns[0], "顺序循环", 4.f);
        mountPill(*orderWell, orderBtns[1], "随机不重复", 4.f);

        errorBanner = box(b0, dangerSurface(look), cardRadius);
        errorBanner->setZIndex(2);
        errorBanner->setVisible(false);
        errorLbl = label(*errorBanner, "", 12.f, look.error);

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

        refreshBtnBg = box(*libToolbar, inlineActionSurface(look), choiceRadius);
        refreshIcon = svg(*refreshBtnBg, r, "refresh.svg", 14.f, look.ink);
        refreshSpinner = ui_controls::addSpinner(*refreshBtnBg, 6.f, 6.f, 14.f, look);
        refreshSpinner->setVisible(false);
        refreshFlash.mount(*refreshBtnBg, look, choiceRadius);

        sortChipBg = box(*libToolbar, inlineActionSurface(look), choiceRadius);
        sortChipLbl = label(*sortChipBg, "", 11.f, look.ink, FontWeight::SemiBold);
        sortFlash.mount(*sortChipBg, look, choiceRadius);

        recChipBg = box(*libToolbar, inlineActionSurface(look), choiceRadius);
        recChipLbl = label(*recChipBg, "含子目录", 11.f, look.ink, FontWeight::SemiBold);
        recFlash.mount(*recChipBg, look, choiceRadius);

        orientWell = box(*libToolbar, look.track, choiceRadius);
        orientActivePill = box(*orientWell, look.accent, 4.f);
        orientActivePill->setZIndex(1);
        mountPill(*orientWell, orientBtns[0], "全部", 4.f);
        mountPill(*orientWell, orientBtns[1], "横屏", 4.f);
        mountPill(*orientWell, orientBtns[2], "竖屏", 4.f);

        libEmptyCard = box(b2, cardBg, cardRadius);
        libEmptyIcon = svg(*libEmptyCard, r, "wallpaper.svg", 20.f, secondary);
        libEmptySpinner = ui_controls::addSpinner(*libEmptyCard, 0.f, 0.f, 20.f, look);
        libEmptySpinner->setVisible(false);
        libEmptyLbl = label(*libEmptyCard, "", 12.f, secondary);
        mountActionBtn(*libEmptyCard, r, libEmptyPickBtn, "folder.svg", "选择壁纸目录", choiceRadius);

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

    WHit hitContent(float localX, float sy) const {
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
                    if (by >= yModeCard + 26.f && by < yModeCard + 54.f && bx >= 8.f && bx < kBodyW - 8.f) {
                        const float cell = (kBodyW - 16.f) / 5.f;
                        const int idx = clamp(int((bx - 8.f) / cell), 0, 4);
                        return {WPart::ModeBtn, 0, idx};
                    }
                    if (by >= yCycleCard + 26.f && by < yCycleCard + 54.f && bx >= 8.f && bx < kBodyW - 8.f) {
                        const float cell = (kBodyW - 16.f) / 6.f;
                        const int k = clamp(int((bx - 8.f) / cell), 0, 5);
                        return {WPart::IntervalBtn, 0, k};
                    }
                    if (cycleOrderVisible && by >= yCycleCard + 62.f && by < yCycleCard + 90.f && bx >= 8.f &&
                        bx < kBodyW - 8.f) {
                        const float cell = (kBodyW - 16.f) * 0.5f;
                        return {WPart::OrderBtn, 0, bx < 8.f + cell ? 0 : 1};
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
                            return {WPart::SortCycle};
                        if (bx >= 116.f && bx < 194.f)
                            return {WPart::RecursiveToggle};
                        if (bx >= 200.f && bx < kBodyW - 8.f) {
                            const float cell = (kBodyW - 8.f - 200.f) / 3.f;
                            const int idx = clamp(int((bx - 200.f) / cell), 0, 2);
                            return {WPart::OrientBtn, 0, idx};
                        }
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

    void drawActionBtn(Renderer &r, ActionBtnNode &btn, float x, float y, float w, float h, bool hovered, bool pressed,
                       bool enabled, bool busy, bool accentStyle, float spinAngle, bool &moving) {
        btn.hover.target(enabled && !busy && hovered ? 1.f : 0.f);
        btn.pressed.target(enabled && !busy && pressed ? 1.f : 0.f);
        moving |= btn.hover.advance(fast, look.reduce);
        moving |= btn.pressed.advance(fast, look.reduce);

        const Color base = (accentStyle && enabled) ? look.accent : actionBg;
        const Color veil = (accentStyle && enabled) ? primaryHover : actionHover;
        const Color hoverFill = blendColor(base, withAlpha(veil, 1.f), veil.a);
        const Color fg = (accentStyle && enabled) ? look.onPrimary : (enabled ? look.ink : secondary);

        place(*btn.bg, x, y, w, h);
        btn.bg->setFill(lerpColor(base, hoverFill, btn.hover.current));
        btn.bg->setOpacity(enabled ? (busy ? 0.78f : 1.f) : kDisabledButtonOpacity);
        btn.bg->setTransformOrigin(w * 0.5f, h * 0.5f);
        btn.bg->setScale(1.f - 0.015f * btn.pressed.current);

        btn.lbl->setColor(fg);
        btn.lbl->setMaxWidth(max(1.f, w - 30.f));
        btn.lbl->measure(r);
        const float groupW = 14.f + 6.f + btn.lbl->width();
        const float gx = round((w - groupW) * 0.5f);
        btn.icon->setVisible(!busy);
        btn.spinner->setVisible(busy);
        if (busy) {
            place(*btn.spinner, gx, round((h - 14.f) * 0.5f), 14.f, 14.f);
            btn.spinner->setRotation(spinAngle);
            if (!look.reduce)
                moving = true;
        } else {
            btn.icon->setPosition(gx, round((h - 14.f) * 0.5f));
            btn.icon->setForegroundTint(fixedColorSpec(fg));
        }
        btn.lbl->setPosition(gx + 20.f, round((h - btn.lbl->height()) * 0.5f));
        moving |= btn.flash.draw(0.f, 0.f, w, h);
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
            node.starVis.target((item.isFav || isCardHover || isStarHover) ? 1.f : 0.f);
            node.starHover.target(isStarHover ? 1.f : 0.f);
            node.starPress.target(isStarPress ? 1.f : 0.f);

            moving |= node.hover.advance(fast, look.reduce);
            moving |= node.pressed.advance(fast, look.reduce);
            moving |= node.borderT.advance(fast, look.reduce);
            moving |= node.starVis.advance(fast, look.reduce);
            moving |= node.starHover.advance(fast, look.reduce);
            moving |= node.starPress.advance(fast, look.reduce);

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

            const bool showStar = node.starVis.current > 0.02f;
            node.starBg->setVisible(showStar);
            if (showStar) {
                place(*node.starBg, kThumbW - 30.f, 6.f, 24.f, 24.f);
                node.starBg->setFill(lerpColor(rgba(0.f, 0.f, 0.f, 0.48f), rgba(0.f, 0.f, 0.f, 0.74f),
                                               node.starHover.current));
                node.starBg->setTransformOrigin(12.f, 12.f);
                node.starBg->setScale(1.f - 0.015f * node.starPress.current);
                node.starBg->setOpacity(node.starVis.current);
                node.starOutline->setVisible(!item.isFav);
                node.starFilled->setVisible(item.isFav);
                node.starFilled->setForegroundTint(fixedColorSpec(look.gold));
                moving |= node.starFlash.draw(0.f, 0.f, 24.f, 24.f);
            }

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

    float layoutSwitcherBody(Renderer &r, const WHit &hover, float spinAngle, bool &moving) {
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
        heroEmptyIconWrap->setVisible(!hasImg);
        heroEmptyLbl->setVisible(!hasImg);
        if (!hasImg) {
            place(*heroEmptyIconWrap, round(kBodyW * 0.5f - 10.f), round(kHeroH * 0.5f - 22.f), 20.f, 20.f);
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

        heroFavBg->setVisible(!curPath.empty());
        if (!curPath.empty()) {
            heroFavHover.target(hover.part == WPart::HeroFav ? 1.f : 0.f);
            heroFavPress.target(down.part == WPart::HeroFav ? 1.f : 0.f);
            moving |= heroFavHover.advance(fast, look.reduce);
            moving |= heroFavPress.advance(fast, look.reduce);
            place(*heroFavBg, kBodyW - 38.f, 12.f, 28.f, 28.f);
            heroFavBg->setFill(
                lerpColor(rgba(0.f, 0.f, 0.f, 0.48f), rgba(0.f, 0.f, 0.f, 0.74f), heroFavHover.current));
            heroFavBg->setTransformOrigin(14.f, 14.f);
            heroFavBg->setScale(1.f - 0.015f * heroFavPress.current);
            heroFavOutline->setVisible(!curFav);
            heroFavFilled->setVisible(curFav);
            heroFavFilled->setForegroundTint(fixedColorSpec(look.gold));
            moving |= heroFavFlash.draw(0.f, 0.f, 28.f, 28.f);
        }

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
            drawActionBtn(r, switchBtns[size_t(k)], float(k) * (swW + kBtnGap), cy, swW, 36.f,
                          hover == WHit{WPart::SwitchBtn, 0, k}, down == WHit{WPart::SwitchBtn, 0, k}, canStep, false,
                          k == 1, spinAngle, moving);
        }
        cy += 36.f + 6.f;

        // 3. Source pickers: Pick File / Pick Dir
        ySourceBar = cy;
        const float srcW = (kBodyW - kBtnGap) * 0.5f;
        drawActionBtn(r, sourceBtns[0], 0.f, cy, srcW, 34.f, hover == WHit{WPart::SourceBtn, 0, 0},
                      down == WHit{WPart::SourceBtn, 0, 0}, true, controls.wallpaperFilePickerBusy, false, spinAngle,
                      moving);
        drawActionBtn(r, sourceBtns[1], srcW + kBtnGap, cy, srcW, 34.f, hover == WHit{WPart::SourceBtn, 0, 1},
                      down == WHit{WPart::SourceBtn, 0, 1}, true, controls.wallpaperDirPickerBusy, false, spinAngle,
                      moving);
        cy += 34.f + 8.f;

        // 4. Display mode strip
        yModeCard = cy;
        constexpr float modeCardH = 62.f;
        place(*modeCard, 0.f, cy, kBodyW, modeCardH);
        modeCard->setFill(cardBg);
        alignText(r, *modeTitle, 12.f, 14.f);

        const float wellW = kBodyW - 16.f;
        place(*modeWell, 8.f, 26.f, wellW, 28.f);
        modeWell->setFill(look.track);
        int activeMode = 0;
        for (int k = 0; k < 5; ++k)
            if (controls.config.wallpaperMode == kWallpaperModes[size_t(k)].id)
                activeMode = k;
        const float cellW = wellW / 5.f;
        if (!modeSlideInit) {
            modeSlide.jump(float(activeMode));
            modeSlideInit = true;
        } else {
            modeSlide.target(float(activeMode));
        }
        moving |= modeSlide.advance(barFillSettle, look.reduce);
        place(*modeActivePill, 2.f + modeSlide.current * cellW, 2.f, max(1.f, cellW - 4.f), 24.f);
        modeActivePill->setFill(look.accent);

        for (int k = 0; k < 5; ++k) {
            auto &p = modeBtns[size_t(k)];
            const bool isSel = k == activeMode;
            const bool isHov = hover == WHit{WPart::ModeBtn, 0, k};
            p.hover.target(isHov && !isSel ? 1.f : 0.f);
            p.pressed.target(down == WHit{WPart::ModeBtn, 0, k} ? 1.f : 0.f);
            moving |= p.hover.advance(fast, look.reduce);
            moving |= p.pressed.advance(fast, look.reduce);
            const float pw = max(1.f, cellW - 4.f);
            place(*p.bg, float(k) * cellW + 2.f, 2.f, pw, 24.f);
            p.bg->setFill(lerpColor(withAlpha(actionHover, 0.f), actionHover, p.hover.current));
            p.bg->setTransformOrigin(pw * 0.5f, 12.f);
            p.bg->setScale(1.f - 0.015f * p.pressed.current);
            p.lbl->setColor(isSel ? look.onPrimary : lerpColor(secondary, look.ink, p.hover.current));
            alignText(r, *p.lbl, pw * 0.5f, 12.f, true);
            moving |= p.flash.draw(0.f, 0.f, pw, 24.f);
        }
        cy += modeCardH + 8.f;

        // 5. Auto-cycle card
        yCycleCard = cy;
        const int curInterval = controls.config.wallpaperCycleInterval;
        cycleOrderVisible = curInterval > 0;
        const float cycleCardH = cycleOrderVisible ? 98.f : 62.f;
        place(*cycleCard, 0.f, cy, kBodyW, cycleCardH);
        cycleCard->setFill(cardBg);
        alignText(r, *cycleTitle, 12.f, 14.f);

        string statusTxt = "已关闭";
        int activeIntervalIdx = 0;
        for (int k = 0; k < 6; ++k) {
            if (kCycleIntervals[size_t(k)].minutes == curInterval) {
                statusTxt = kCycleIntervals[size_t(k)].descLabel;
                activeIntervalIdx = k;
                break;
            }
        }
        if (curInterval > 0)
            statusTxt += controls.config.wallpaperCycleOrder == "random" ? " · 随机" : " · 顺序";
        cycleStatus->setText(statusTxt);
        cycleStatus->setColor(curInterval > 0 ? look.accent : secondary);
        cycleStatus->measure(r);
        cycleStatus->setPosition(round(kBodyW - 12.f - cycleStatus->width()),
                                 round(14.f - cycleStatus->height() * 0.5f));

        place(*cycleWell, 8.f, 26.f, wellW, 28.f);
        cycleWell->setFill(look.track);
        const float pillCell = wellW / 6.f;
        if (!intervalSlideInit) {
            intervalSlide.jump(float(activeIntervalIdx));
            intervalSlideInit = true;
        } else {
            intervalSlide.target(float(activeIntervalIdx));
        }
        moving |= intervalSlide.advance(barFillSettle, look.reduce);
        place(*intervalActivePill, 2.f + intervalSlide.current * pillCell, 2.f, max(1.f, pillCell - 4.f), 24.f);
        intervalActivePill->setFill(look.accent);

        for (int k = 0; k < 6; ++k) {
            auto &p = intervalBtns[size_t(k)];
            const bool isSel = k == activeIntervalIdx;
            const bool isHov = hover == WHit{WPart::IntervalBtn, 0, k};
            p.hover.target(isHov && !isSel ? 1.f : 0.f);
            p.pressed.target(down == WHit{WPart::IntervalBtn, 0, k} ? 1.f : 0.f);
            moving |= p.hover.advance(fast, look.reduce);
            moving |= p.pressed.advance(fast, look.reduce);
            const float pw = max(1.f, pillCell - 4.f);
            place(*p.bg, float(k) * pillCell + 2.f, 2.f, pw, 24.f);
            p.bg->setFill(lerpColor(withAlpha(actionHover, 0.f), actionHover, p.hover.current));
            p.bg->setTransformOrigin(pw * 0.5f, 12.f);
            p.bg->setScale(1.f - 0.015f * p.pressed.current);
            p.lbl->setColor(isSel ? look.onPrimary : lerpColor(secondary, look.ink, p.hover.current));
            alignText(r, *p.lbl, pw * 0.5f, 12.f, true);
            moving |= p.flash.draw(0.f, 0.f, pw, 24.f);
        }

        orderWell->setVisible(cycleOrderVisible);
        if (cycleOrderVisible) {
            place(*orderWell, 8.f, 62.f, wellW, 28.f);
            orderWell->setFill(look.track);
            const int activeOrder = controls.config.wallpaperCycleOrder == "random" ? 1 : 0;
            const float orderCell = wellW * 0.5f;
            if (!orderSlideInit) {
                orderSlide.jump(float(activeOrder));
                orderSlideInit = true;
            } else {
                orderSlide.target(float(activeOrder));
            }
            moving |= orderSlide.advance(barFillSettle, look.reduce);
            place(*orderActivePill, 2.f + orderSlide.current * orderCell, 2.f, max(1.f, orderCell - 4.f), 24.f);
            orderActivePill->setFill(look.accent);
            for (int k = 0; k < 2; ++k) {
                auto &p = orderBtns[size_t(k)];
                const bool isSel = k == activeOrder;
                const bool isHov = hover == WHit{WPart::OrderBtn, 0, k};
                p.hover.target(isHov && !isSel ? 1.f : 0.f);
                p.pressed.target(down == WHit{WPart::OrderBtn, 0, k} ? 1.f : 0.f);
                moving |= p.hover.advance(fast, look.reduce);
                moving |= p.pressed.advance(fast, look.reduce);
                const float pw = max(1.f, orderCell - 4.f);
                place(*p.bg, float(k) * orderCell + 2.f, 2.f, pw, 24.f);
                p.bg->setFill(lerpColor(withAlpha(actionHover, 0.f), actionHover, p.hover.current));
                p.bg->setTransformOrigin(pw * 0.5f, 12.f);
                p.bg->setScale(1.f - 0.015f * p.pressed.current);
                p.lbl->setColor(isSel ? look.onPrimary : lerpColor(secondary, look.ink, p.hover.current));
                alignText(r, *p.lbl, pw * 0.5f, 12.f, true);
                moving |= p.flash.draw(0.f, 0.f, pw, 24.f);
            }
        }
        cy += cycleCardH;

        // 6. Optional error banner
        const string errMsg = !controls.wallpaperPathError.empty() ? controls.wallpaperPathError
                                                                   : controls.wallpaperDirError;
        errorBanner->setVisible(!errMsg.empty());
        if (!errMsg.empty()) {
            cy += 8.f;
            place(*errorBanner, 0.f, cy, kBodyW, 34.f);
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

        refreshHover.target(!scanning && hover.part == WPart::DirRefresh ? 1.f : 0.f);
        refreshPress.target(!scanning && down.part == WPart::DirRefresh ? 1.f : 0.f);
        moving |= refreshHover.advance(fast, look.reduce);
        moving |= refreshPress.advance(fast, look.reduce);
        const Color nestedBtn = inlineActionSurface(look);
        const Color btnHov = blendColor(nestedBtn, withAlpha(actionHover, 1.f), actionHover.a);
        place(*refreshBtnBg, kBodyW - 34.f, 6.f, 26.f, 26.f);
        refreshBtnBg->setFill(lerpColor(nestedBtn, btnHov, refreshHover.current));
        refreshBtnBg->setTransformOrigin(13.f, 13.f);
        refreshBtnBg->setScale(1.f - 0.015f * refreshPress.current);
        refreshIcon->setVisible(!scanning);
        refreshSpinner->setVisible(scanning);
        if (scanning) {
            place(*refreshSpinner, 6.f, 6.f, 14.f, 14.f);
            refreshSpinner->setRotation(spinAngle);
            if (!look.reduce)
                moving = true;
        } else {
            refreshIcon->setPosition(6.f, 6.f);
        }
        moving |= refreshFlash.draw(0.f, 0.f, 26.f, 26.f);

        // Bottom row of toolbar: Sort (102) | Recursive (78) | Orient (148)
        sortHover.target(hover.part == WPart::SortCycle ? 1.f : 0.f);
        sortPress.target(down.part == WPart::SortCycle ? 1.f : 0.f);
        moving |= sortHover.advance(fast, look.reduce);
        moving |= sortPress.advance(fast, look.reduce);
        place(*sortChipBg, 8.f, 38.f, 102.f, 26.f);
        sortChipBg->setFill(lerpColor(nestedBtn, btnHov, sortHover.current));
        sortChipBg->setTransformOrigin(51.f, 13.f);
        sortChipBg->setScale(1.f - 0.015f * sortPress.current);
        const string sortTxt = controls.config.wallpaperSort == "mtime"  ? "排序 · 最新"
                               : controls.config.wallpaperSort == "size" ? "排序 · 大小"
                                                                         : "排序 · 名称";
        sortChipLbl->setText(sortTxt);
        sortChipLbl->setColor(look.ink);
        alignText(r, *sortChipLbl, 51.f, 13.f, true);
        moving |= sortFlash.draw(0.f, 0.f, 102.f, 26.f);

        const bool recOn = controls.config.wallpaperRecursive;
        recHover.target(hover.part == WPart::RecursiveToggle ? 1.f : 0.f);
        recPress.target(down.part == WPart::RecursiveToggle ? 1.f : 0.f);
        moving |= recHover.advance(fast, look.reduce);
        moving |= recPress.advance(fast, look.reduce);
        const Color recBase = recOn ? look.selectedFill : nestedBtn;
        const Color recHov = blendColor(recBase, withAlpha(actionHover, 1.f), actionHover.a);
        place(*recChipBg, 116.f, 38.f, 78.f, 26.f);
        recChipBg->setFill(lerpColor(recBase, recHov, recHover.current));
        recChipBg->clearBorder();
        recChipBg->setTransformOrigin(39.f, 13.f);
        recChipBg->setScale(1.f - 0.015f * recPress.current);
        recChipLbl->setColor(recOn ? look.ink : secondary);
        alignText(r, *recChipLbl, 39.f, 13.f, true);
        moving |= recFlash.draw(0.f, 0.f, 78.f, 26.f);

        const float orientW = kBodyW - 8.f - 200.f; // 148px
        place(*orientWell, 200.f, 38.f, orientW, 26.f);
        orientWell->setFill(look.track);
        const int activeOrient = orientFilter == OrientFilter::Landscape ? 1
                                 : orientFilter == OrientFilter::Portrait ? 2
                                                                          : 0;
        const float oCell = orientW / 3.f;
        if (!orientSlideInit) {
            orientSlide.jump(float(activeOrient));
            orientSlideInit = true;
        } else {
            orientSlide.target(float(activeOrient));
        }
        moving |= orientSlide.advance(barFillSettle, look.reduce);
        place(*orientActivePill, 2.f + orientSlide.current * oCell, 2.f, max(1.f, oCell - 4.f), 22.f);
        orientActivePill->setFill(look.accent);
        for (int k = 0; k < 3; ++k) {
            auto &p = orientBtns[size_t(k)];
            const bool isSel = k == activeOrient;
            const bool isHov = hover == WHit{WPart::OrientBtn, 0, k};
            p.hover.target(isHov && !isSel ? 1.f : 0.f);
            p.pressed.target(down == WHit{WPart::OrientBtn, 0, k} ? 1.f : 0.f);
            moving |= p.hover.advance(fast, look.reduce);
            moving |= p.pressed.advance(fast, look.reduce);
            const float pw = max(1.f, oCell - 4.f);
            place(*p.bg, float(k) * oCell + 2.f, 2.f, pw, 22.f);
            p.bg->setFill(lerpColor(withAlpha(actionHover, 0.f), actionHover, p.hover.current));
            p.bg->setTransformOrigin(pw * 0.5f, 11.f);
            p.bg->setScale(1.f - 0.015f * p.pressed.current);
            p.lbl->setColor(isSel ? look.onPrimary : lerpColor(secondary, look.ink, p.hover.current));
            alignText(r, *p.lbl, pw * 0.5f, 11.f, true);
            moving |= p.flash.draw(0.f, 0.f, pw, 22.f);
        }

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

            libEmptyPickBtn.bg->setVisible(showPick);
            if (showPick) {
                libEmptyBtnY = libGridTopLocalY + 68.f;
                drawActionBtn(r, libEmptyPickBtn, 84.f, 68.f, kBodyW - 168.f, 34.f, hover.part == WPart::EmptyPickDir,
                              down.part == WPart::EmptyPickDir, true, controls.wallpaperDirPickerBusy, false,
                              spinAngle, moving);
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

        rebuildFilteredItems(foldedQuery);

        const bool filtering = !foldedQuery.empty();
        const float localX = mouseX >= 0.f ? (mouseX - lastContentX) : -1.f;
        const WHit hover = hitContent(localX, mouseY);
        const float spinAngle =
            look.reduce ? 0.f : fmod(float(micros() % 960000) / 960000.f, 1.f) * 2.f * numbers::pi_v<float>;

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
                    bodyH = layoutSwitcherBody(r, hover, spinAngle, moving);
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

        if (e.type == P::Motion)
            return false;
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
        case WPart::Header:
        case WPart::HeaderGrip:
            if (at.id >= 0 && at.id < 3) {
                const auto &sk = sections[size_t(at.id)].key;
                shell.setSectionExpanded(pageIdx, sk, !shell.isSectionExpanded(pageIdx, sk), true);
            }
            return true;
        case WPart::HeroFav:
            if (!controls.config.wallpaperPath.empty()) {
                heroFavFlash.restart(look.reduce);
                toggleFavorite(controls.config.wallpaperPath);
            }
            return true;
        case WPart::SwitchBtn:
            if (at.sub >= 0 && at.sub < 3) {
                switchBtns[size_t(at.sub)].flash.restart(look.reduce);
                if (controls.onStepWallpaper)
                    controls.onStepWallpaper(at.sub == 0 ? -1 : (at.sub == 1 ? 0 : 1));
            }
            return true;
        case WPart::SourceBtn:
            if (at.sub == 0) {
                sourceBtns[0].flash.restart(look.reduce);
                if (controls.onPickWallpaperFile)
                    controls.onPickWallpaperFile();
            } else if (at.sub == 1) {
                sourceBtns[1].flash.restart(look.reduce);
                if (controls.onPickWallpaperDir)
                    controls.onPickWallpaperDir();
            }
            return true;
        case WPart::ModeBtn:
            if (at.sub >= 0 && at.sub < 5) {
                modeBtns[size_t(at.sub)].flash.restart(look.reduce);
                writeAppearanceSetting("wallpaperMode", Json(kWallpaperModes[size_t(at.sub)].id).dump());
            }
            return true;
        case WPart::IntervalBtn:
            if (at.sub >= 0 && at.sub < 6) {
                intervalBtns[size_t(at.sub)].flash.restart(look.reduce);
                writeAppearanceSetting("wallpaperCycleInterval", Json(kCycleIntervals[size_t(at.sub)].minutes).dump());
            }
            return true;
        case WPart::OrderBtn:
            if (at.sub == 0 || at.sub == 1) {
                orderBtns[size_t(at.sub)].flash.restart(look.reduce);
                writeAppearanceSetting("wallpaperCycleOrder", Json(at.sub == 1 ? "random" : "sequential").dump());
            }
            return true;
        case WPart::DirPick:
        case WPart::EmptyPickDir:
            if (at.part == WPart::DirPick)
                dirFlash.restart(look.reduce);
            else
                libEmptyPickBtn.flash.restart(look.reduce);
            if (controls.onPickWallpaperDir)
                controls.onPickWallpaperDir();
            return true;
        case WPart::DirRefresh:
            refreshFlash.restart(look.reduce);
            if (controls.onRefreshWallpaperCatalog)
                controls.onRefreshWallpaperCatalog();
            return true;
        case WPart::SortCycle: {
            sortFlash.restart(look.reduce);
            const string next = controls.config.wallpaperSort == "name"  ? "mtime"
                                : controls.config.wallpaperSort == "mtime" ? "size"
                                                                           : "name";
            writeAppearanceSetting("wallpaperSort", Json(next).dump());
            return true;
        }
        case WPart::RecursiveToggle:
            recFlash.restart(look.reduce);
            writeAppearanceSetting("wallpaperRecursive", Json(!controls.config.wallpaperRecursive).dump());
            return true;
        case WPart::OrientBtn:
            if (at.sub >= 0 && at.sub < 3) {
                orientBtns[size_t(at.sub)].flash.restart(look.reduce);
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
                    favNodes[size_t(at.id)].starFlash.restart(look.reduce);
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
                    libNodes[size_t(at.id)].starFlash.restart(look.reduce);
                toggleFavorite(libItems[size_t(at.id)].path);
            }
            return true;
        default:
            return false;
        }
    }

    bool handleKey(const KeyboardEvent &e) {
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
    d->modeSlideInit = false;
    if (d->controls.onWallpaperPageOpened)
        d->controls.onWallpaperPageOpened();
}

void WallpaperPage::onClose() { d->down = {}; }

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

bool WallpaperPage::handleKey(const KeyboardEvent &e) { return d->handleKey(e); }

void WallpaperPage::onPointerLeave() {
    d->mouseX = d->mouseY = -1.f;
    d->down = {};
}

} // namespace sidebar
