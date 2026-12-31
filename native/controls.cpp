#include "controls.h"
#include "left_sidebar.h"
#include "right_sidebar.h"
#include "sidebar_search.h"
#include "cards.h"
#include "config_lease.h"
#include "config_snapshot.h"
#include "config_store.h"
#include "launcher_motion.h"
#include "layout_edit.h"
#include "power_policy.h"
#include "style.h"
#include "spectrum_view.h"
#include "ui_controls.h"
#include "widget_settings.h"
#include "window_hint_view.h"
#include "core/ui_phase.h"
#include "render/core/texture_manager.h"
#include "ui/controls/glyph.h"
#include <functional>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <optional>

using namespace std;
using namespace lazer;

namespace {
struct Rect {
    float x, y, w, h;
    bool contains(float a, float b) const { return a >= x && b >= y && a < x + w && b < y + h; }
    InputRect input() const { return {int(floor(x)), int(floor(y)), int(ceil(w)), int(ceil(h))}; }
};
struct Action {
    enum Type {
        Dismiss,
        Menu,
        Submenu,
        Device,
        Mute,
        Volume,
        TrayIcon,
        TrayMenu,
        TrayPin,
        DrawerRow,
        DrawerOpenMenu,
        DrawerBack,
        Prev,
        Today,
        Next,
        Notice,
        Clear,
        Dnd,
        Mark,
        Track,
        Transport,
        Seek,
        MediaPin,
        BrightnessSet,
        LidToggle,
        EnergyFold,
        EnergyModeSet,
        EnergyOptionToggle,
        PowerProfileSet,
        WifiToggle,
        WifiScan,
        WifiConnect,
        WifiDisconnect,
        BtToggle,
        BtScan,
        BtDevice,
        OpenSidebar,
        AudioTab,
        BtTab,
        NetTab,
        StreamRoute,
        WifiPasswordSubmit,
        WifiPasswordCancel,
        ContextAction,
        ScreenshotAction,
        CtxPage,
        CtxAddWidget,
        CtxSettingToggle,
        CtxSettingSlider,
        CtxSettingSwatch,
        CtxSettingChoiceHead,
        CtxSettingChoiceOpt,
        CtxSettingReset,
        FocusWindow,
        SelectDay,
        ToggleEvent,
        WeatherRefresh
    } type;
    int id = 0;
    Audio::Kind kind = Audio::Output;
    uint32_t device = 0;
    string key{};
    bool operator==(const Action &) const = default;
};
struct Region {
    Rect rect;
    Action action;
    int column;
    Box *hover;
    Node *overlay;
    float radius = 0.f;
    Tween level{};
    Pulse pulse{};
    SliderTick slider{};
    Node *pressNode = nullptr;
    Tween pressT{};
    ui_controls::SwitchHandles toggleSw{};
    float toggleX = 0.f, toggleY = 0.f;
    bool toggleChecked = false;
    string settingKey{};
    bool settingReset = false;
};
string percent(int n) { return n < 0 ? "—" : to_string(n) + "%"; }
string encodeToken(string_view text) {
    static constexpr char hexDigits[] = "0123456789ABCDEF";
    string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out.push_back(char(c));
        } else {
            out.push_back('%');
            out.push_back(hexDigits[c >> 4]);
            out.push_back(hexDigits[c & 0xF]);
        }
    }
    return out;
}
string formatMediaUs(int64_t us) {
    if (us <= 0)
        return "0:00";
    const int64_t totalSec = us / 1000000;
    const int64_t h = totalSec / 3600;
    const int64_t m = (totalSec % 3600) / 60;
    const int64_t s = totalSec % 60;
    char buf[32];
    if (h > 0)
        snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", (long long)h, (long long)m, (long long)s);
    else
        snprintf(buf, sizeof(buf), "%lld:%02lld", (long long)m, (long long)s);
    return buf;
}
void sendHost(string_view line) {
    fwrite(line.data(), 1, line.size(), stdout);
    fputc('\n', stdout);
    fflush(stdout);
}
string soundGlyph(bool muted, int volume) {
    if (muted || !volume)
        return "volume-3";
    return volume < 50 ? "volume-2" : "volume";
}
const Audio::Device *device(const Audio &audio, Audio::Kind kind, uint32_t id) {
    for (auto &d : audio.devices)
        if (d.kind == kind && d.id == id)
            return &d;
    return nullptr;
}
Lyrics::Playback lyricsPlayback(const Media::Player *p) {
    Lyrics::Playback playback;
    if (p) {
        playback.hasPlayer = true;
        playback.playing = p->playing;
        playback.title = p->title;
        playback.artist = p->artist;
        playback.positionMs = p->position > 0 ? p->position / 1000 : 0;
    }
    return playback;
}
void drawIconSpec(Node &parent, Renderer &r, string_view spec, float cx, float cy, float size, Color color) {
    Image *img = nullptr;
    if (spec.starts_with("bar:"))
        img = barSvg(parent, r, string(spec.substr(4)), size, color);
    else if (spec.starts_with("lazer:"))
        img = svg(parent, r, string(spec.substr(6)), size, color);
    else
        img = svg(parent, r, string(spec), size, color);
    if (img)
        img->setPosition(round(cx - size / 2.f), round(cy - size / 2.f));
}
Color ctxResetSurface(const Look &look, bool hovered) { return hovered ? look.resetHover : look.resetSurface; }
Color ctxSwatchFill(string_view src, const Look &look, Color secondary) {
    return lazer::dividerSwatchColor(src, look, secondary);
}
nlohmann::ordered_json readWidgetSettingValue(string_view widgetId, string_view instanceKey, string_view settingKey) {
    const auto snap = ConfigSnapshot::read();
    if (snap.settings.state == ConfigSnapshot::Document::Loaded && snap.settings.data.is_object()) {
        if (auto instIt = snap.settings.data.find("widgetInstanceSettings");
            instIt != snap.settings.data.end() && instIt->is_object()) {
            if (auto keyIt = instIt->find(string(instanceKey)); keyIt != instIt->end() && keyIt->is_object()) {
                if (auto valIt = keyIt->find(string(settingKey)); valIt != keyIt->end() && !valIt->is_null())
                    return *valIt;
            }
        }
    }
    const auto defs = widgetDefaults(widgetId);
    if (auto it = defs.find(string(settingKey)); it != defs.end())
        return *it;
    return nullptr;
}
int ctxSectionIndexFromKey(const BarSettings &cfg, string_view instanceKey, int &outIndex) {
    for (int s = 0; s < 3; ++s) {
        for (size_t i = 0; i < cfg.instanceKeys[size_t(s)].size(); ++i) {
            if (cfg.instanceKeys[size_t(s)][i] == instanceKey) {
                outIndex = int(i);
                return s;
            }
        }
    }
    outIndex = -1;
    return -1;
}
} // namespace

class Flyout final : public Surface {
    Controls &host;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    Node root;
    Node *face = nullptr, *subClip = nullptr, *sub = nullptr, *subHeader = nullptr, *subBodyLayer = nullptr,
         *subPaneClip = nullptr;
    Box *subScrollThumb = nullptr;
    float subContentLen = 0.f;
    Node *headerLayer = nullptr, *bodyLayer = nullptr, *bodyClip = nullptr, *bodyContents = nullptr;
    Node *outHeader = nullptr, *outBody = nullptr, *outTabContents = nullptr;
    float headerBaseY = 0.f, bodyBaseY = 0.f, bodyClipTop = 0.f;
    float fromBodyY = 0.f, fromBodyH = 0.f, fromFaceW = 0.f;
    float tabFromH = 0.f, outTabBaseY = 0.f;
    bool hasHeaderLayer = true, fromHasHeader = true;
    bool captureOutgoing = false, captureOutgoingTab = false, tabSwapping = false;
    int audioTab = 0; // 0=output, 1=input, 2=apps
    int btTab = 0;    // 0=paired, 1=nearby
    int netTab = 0;   // 0=wifi, 1=wired
    launcher::Trail tabTrail{};
    Box *tabMark = nullptr;
    float tabBarX = 8.f, tabBarY = 0.f, tabMarkW = 40.f;
    Tween tabSlide{};
    float tabSlideSign = 1.f;
    Node *spinNode = nullptr;
    long long spinStart = 0;
    bool flyoutEnergyOpen = false, flyoutModeInit = false;
    Tween flyoutEnergySlide{}, flyoutProfileSlide{}, flyoutEnergyModeSlide{};
    string flyoutPowerError;
    string wifiPromptSsid, wifiPassword;
    bool leafDismissPending = false;
    clock_easter::RollStrip popClockDigits[6]{};
    clock_easter::RollStrip calHeaderDigits[6]{};
    struct CalCellAnim {
        Node *wrap = nullptr;
        Box *bg = nullptr;
        Label *dayLbl = nullptr;
        float baseX = 0.f, baseY = 0.f;
        int row = 0, col = 0;
        bool isToday = false, inMonth = true;
    };
    vector<CalCellAnim> calCellAnims;
    Label *calDateLbl = nullptr;
    Box *calYearBadge = nullptr;
    Label *calYearBadgeLbl = nullptr;
    clock_easter::Tier calEasterTier = clock_easter::Tier::None;
    long long calEasterStart = 0;
    long long calEasterUntil = 0;
    uint64_t calEasterSeenSeq = 0;
    string popClockDateKey;
    bool popClockInit = false;
    Color paper, inkColor, secondary;
    Color accent, selectedFill;
    Look look;
    vector<Region> regions;
    vector<int> path;
    optional<Action> pressed, highlight, flash;
    int highlightIdx = -1;
    long long flashStart = 0;
    optional<Region> drag;
    Rect mainRect{}, subRect{};
    Tween reveal, slide, handoffT, scroll[2];
    bool handoff = false;
    float fromX = 0, fromW = 0, fromH = 0, handoffDir = 1.f, handoffDur = page, handoffBaseDur = page;
    bool handoffShortened = false;
    float handoffStartP = 0.f, handoffShortDur = page, handoffShortRatio = 1.f;
    long long handoffShortStart = 0;
    Control pendingOwner{};
    float pendingAnchor = 0.f;
    bool pendingPin = false, hasPending = false;
    float maxScroll[2]{};
    float px = -1, py = -1, anchor;
    int monthOffset = 0;
    string selectedDate;
    long long clockDue = 0;
    gint64 lastClockSec = 0;
    bool dirty = true, moving = false, reduce = reducedMotion();
    bool keyboardMode = false, submenuLeft = false, collapsing = false;
    int hoveredParent = -1;
    long long submenuDue = 0;
    // Tray menu / submenu morph & async loading state (BarTrayMenuContent.qml).
    static constexpr float kMenuW = 260.f, kMenuPad = 8.f, kMenuContentW = 244.f;
    static constexpr float kMenuRowH = 32.f, kMenuBlockGap = 6.f, kMenuCardR = 6.f;
    static constexpr float kSubmenuGap = 0.f, kSubmenuHeaderH = 48.f;
    string heldTrayKey;
    float heldTrayHeight = 0.f;
    bool subShownValid = false, subDataStale = false, subGeomInit = false, subGeomAnimating = false;
    int subShownId = -1;
    string subShownTitle;
    vector<Tray::Entry> subShownEntries;
    Tween subGeomT{};
    float subFromY = 0.f, subFromH = 0.f, subTargetY = 0.f, subTargetH = 0.f, subCurrY = 0.f, subCurrH = 0.f;
    Rect subEnvRect{}, bridgeRect{};
    vector<pair<Image *, Color>> trayImages;
    // Paged tray drawer state (BarTrayDrawerContent.qml).
    string drawerPage, drawerOutgoingPage, drawerMenuKey;
    Tween drawerSlide{};
    float drawerSlideSign = 1.f, drawerFromH = 0.f, drawerTargetH = 0.f;
    bool drawerSwapActive = false;
    Node *drawerHeaderNode = nullptr, *drawerPageClip = nullptr, *drawerListNode = nullptr, *drawerMenuNode = nullptr;
    uint32_t lastWheel = 0;
    vector<InputRect> input;
    float originX = 0, originY = 0;
    int column = 0;
    SpectrumView mediaSpectrum;
    uint32_t mediaSpectrumBeat = 0;
    // Persistent Window Hint view & header state (survives in-place snapshot refreshes).
    unique_ptr<WindowHintView> hintView;
    Label *hintTitleLbl = nullptr;
    Label *hintOutTitleLbl = nullptr;
    Label *hintSummaryLbl = nullptr;
    string hintTitleText, hintSummaryText;
    Tween hintTitleFade;
    Pulse hintRailPulse{};
    int hintLastBindToken = 0;
    // Paged bar right-click context menu state (BarContextPopupActions.qml).
    string ctxPage, ctxOutgoingPage, ctxTargetKey;
    Tween ctxSlide{};
    float ctxSlideSign = 1.f, ctxFromH = 0.f, ctxTargetH = 0.f;
    bool ctxSwapActive = false;
    Node *ctxHeaderNode = nullptr, *ctxPageClip = nullptr;
    unordered_map<string, Node *> ctxPageNodes;
    unordered_map<string, float> ctxPageHeights;
    unordered_map<string, bool> ctxChoiceOpen;
    struct OutFlash {
        Pulse pulse{};
        float w = 0.f, h = 0.f;
    };
    vector<OutFlash> ctxOutFlashes;
    struct CtxSettingLive {
        WidgetControlSpec spec;
        float y = 0.f, bodyH = 0.f, rowW = 244.f;
        bool isDefault = true;
        Tween revertT{};
        Node *revertNode = nullptr;
        Box *revertBg = nullptr;
        Image *revertIcon = nullptr;
        Box *cardBg = nullptr;
        ui_controls::SwitchHandles toggleSw{};
        float toggleX = 0.f, toggleY = 0.f;
        bool toggleVal = false;
        Node *sliderTrack = nullptr;
        Box *sliderFill = nullptr;
        Box *sliderThumb = nullptr;
        Label *sliderLbl = nullptr;
        int sliderVal = 0;
        float sliderTrackW = 0.f;
        Pulse sliderPulse{};
        SliderTick sliderTick{};
        Label *choiceLbl = nullptr;
        string choiceVal;
        Box *swatchIndicator = nullptr;
        Tween swatchT{};
        int swatchIdx = -1;
        string swatchVal;
        vector<Box *> swatchRings;
        Pulse swatchPulse{};
        long long swatchFlashStart = 0;
        int swatchFlashIdx = -1;
    };
    vector<CtxSettingLive> ctxSettingsLive;
    bool bottom() const { return host.config.bottom; }

    Label *line(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth, float size = titleSize,
                FontWeight weight = FontWeight::Normal, bool dim = false) {
        auto l = label(parent, text, size, dim ? secondary : inkColor, weight);
        l->setMaxWidth(max(1.f, maxWidth));
        alignText(r, *l, x, cy);
        return l;
    }
    void glyph(Node &node, Renderer &r, string_view name, float cx, float cy, float size, Color color) {
        auto mark = child<Glyph>(node);
        mark->setGlyph(name);
        mark->setGlyphSize(size);
        mark->setColor(color);
        mark->measure(r);
        mark->setPosition(round(cx - mark->width() / 2), round(cy - mark->height() / 2));
    }
    void action(Node &n, Rect rect, Action a, float radius = 0.f, Color hoverColor = transparent) {
        auto hover = box(n, hoverColor.a > 0.001f ? hoverColor : actionHoverVeil(look), radius);
        place(*hover, rect.x, rect.y, rect.w, rect.h);
        hover->setOpacity(0);
        rect.x += originX;
        rect.y += originY;
        Region reg{rect, std::move(a), column, hover, &n, radius};
        reg.pressT.jump(1.f);
        regions.push_back(std::move(reg));
    }
    void header(Renderer &r, string title, string icon, float w, bool showClose = false,
                string_view sidebarPage = {}) {
        // Quick BarPopupIdentity.qml: dedicated 48px settingsRail layer above body.
        // Icon uses barIcon (inkColor), never accent. Close button is context-menu only;
        // hover menus with a sidebar counterpart show sidebar-right.svg instead.
        auto *hl = child<Node>(*face);
        hl->setZIndex(2);
        headerBaseY = bottom() ? max(0.f, mainRect.h - 48.f) : 0.f;
        place(*hl, 0.f, headerBaseY, w, 48.f);
        headerLayer = hl;
        hasHeaderLayer = true;
        place(*box(*hl, look.railInk), 0.f, 0.f, w, 48.f);
        glyph(*hl, r, icon, 20.f, 24.f, 16.f, inkColor);
        const bool hasBtn = showClose || !sidebarPage.empty();
        line(*hl, r, title, 36.f, 24.f, w - (hasBtn ? 88.f : 48.f), 13.f, FontWeight::Bold);
        if (hasBtn) {
            const float savedOriginY = originY;
            originY = mainRect.y + headerBaseY;
            if (showClose) {
                action(*hl, {w - 40.f, 8.f, 32.f, 32.f}, {Action::Dismiss}, 0.f);
                glyph(*hl, r, "x", w - 24.f, 24.f, 14.f, secondary);
            } else {
                action(*hl, {w - 40.f, 8.f, 32.f, 32.f},
                       {Action::OpenSidebar, 0, Audio::Output, 0, string(sidebarPage)}, 0.f);
                svg(*hl, r, "sidebar-right.svg", 14.f, secondary)->setPosition(w - 31.f, 17.f);
            }
            originY = savedOriginY;
        }
    }
    // Shared LazerSettingsRow (split, 52px) + LazerSettingsSlider (30px).
    void splitSliderRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                        string_view valueTxt, float frac, Action act, int sliderVal, bool muted = false,
                        bool enabled = true) {
        auto built = ui_controls::buildSplitSliderRow(parent, r, x, y, w, labelTxt, valueTxt, frac, look,
                                                      host.config.monoFontFamily, muted, enabled);
        if (enabled) {
            action(parent, {built.layout.trackX, built.layout.trackY, built.layout.trackW, built.layout.trackH},
                   std::move(act), built.radius);
            regions.back().slider = {built.track, built.fill, sliderVal};
        }
    }
    // Shared LazerSettingsRow (44px single-line / measured two-line) + 44x20 switch with 14px knob.
    float toggleRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt, bool checked,
                    Action act, bool enabled = true, string_view subtitle = {}) {
        auto built = ui_controls::buildToggleCard(parent, r, x, y, w, labelTxt, subtitle, checked, look, enabled, true);
        if (enabled) {
            const float savedX = originX, savedY = originY;
            originX += x;
            originY += y;
            action(*built.row, {0.f, 0.f, w, built.height}, std::move(act), built.radius);
            originX = savedX;
            originY = savedY;
            regions.back().pressNode = built.row;
            regions.back().toggleSw = built.sw;
            regions.back().toggleX = w - 12.f - ui_controls::kSwitchTrackW;
            regions.back().toggleY = round((built.height - ui_controls::kSwitchTrackH) * 0.5f);
            regions.back().toggleChecked = checked;
        }
        return built.height;
    }
    // Shared action row (scan / disclosure) with left-aligned icon or spinner.
    float actionRow(Node &parent, Renderer &r, float x, float y, float w, string_view title, string_view icon,
                    Action act, bool busy = false, bool enabled = true, optional<float> expansion = nullopt) {
        auto built = ui_controls::buildActionRow(parent, r, x, y, w, title, icon, look, busy, enabled, expansion, true);
        if (built.spinner) {
            spinNode = built.spinner;
            if (!spinStart)
                spinStart = micros();
        } else if (enabled) {
            const float savedX = originX, savedY = originY;
            originX += x;
            originY += y;
            action(*built.row, {0.f, 0.f, w, built.height}, std::move(act), built.radius);
            originX = savedX;
            originY = savedY;
            regions.back().pressNode = built.row;
        }
        return built.height;
    }
    // Shared LazerSettingsActionButton (compact 36px centered icon/spinner + bold label).
    void actionButton(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                      string_view iconSvg, Action act, bool active = false, bool enabled = true, bool busy = false,
                      bool danger = false) {
        auto built = ui_controls::buildActionButton(parent, r, x, y, w, labelTxt, iconSvg, look, active, enabled, busy,
                                                    danger, false, true);
        if (built.spinner) {
            spinNode = built.spinner;
            if (!spinStart)
                spinStart = micros();
        }
        if (enabled) {
            const float savedX = originX, savedY = originY;
            originX += x;
            originY += y;
            action(*built.row, {0.f, 0.f, w, built.height}, std::move(act), built.radius, built.hoverColor);
            originX = savedX;
            originY = savedY;
            regions.back().pressNode = built.row;
        }
    }
    // Shared LazerSelectableRow (36px card, trailing check when selected, bold only when selected).
    void selectableRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                       string_view stateTxt, bool selected, Action act, optional<Color> stateColor = nullopt) {
        auto built =
            ui_controls::buildSelectableRow(parent, r, x, y, w, labelTxt, stateTxt, selected, look, stateColor, true);
        const float savedX = originX, savedY = originY;
        originX += x;
        originY += y;
        action(*built.row, {0.f, 0.f, w, built.height}, std::move(act), built.radius);
        originX = savedX;
        originY = savedY;
        regions.back().pressNode = built.row;
    }
    // Shared SegmentedTabBar with dual-speed TrailIndicator (launcher::Trail).
    struct TabSpec {
        const char *label;
        int count;
    };
    void segmentedTabs(Node &parent, Renderer &r, float x, float y, float w, const vector<TabSpec> &tabs, int activeIdx,
                       Action::Type actType) {
        if (tabs.empty())
            return;
        const float tabW = w / float(tabs.size());
        for (int t = 0; t < int(tabs.size()); ++t) {
            const float tx = x + float(t) * tabW;
            const bool sel = activeIdx == t;
            action(parent, {tx, y, tabW, 30.f}, {actType, t}, 0.f);
            string lblTxt = tabs[t].label;
            if (tabs[t].count > 0)
                lblTxt += " " + to_string(tabs[t].count);
            alignText(r,
                      *label(parent, lblTxt, 11.f, sel ? inkColor : look.inactive,
                             sel ? FontWeight::SemiBold : FontWeight::Normal),
                      tx + tabW / 2.f, y + 14.f, true);
        }
        place(*box(parent, withAlpha(secondary, .24f)), x, y + 29.f, w, 1.f);
        tabBarX = x;
        tabBarY = y + 27.f;
        tabMarkW = max(16.f, tabW - 20.f);
        const float targetLeft = x + float(activeIdx) * tabW + (tabW - tabMarkW) / 2.f;
        tabTrail.pulse.mount(parent, look, 1.5f, true);
        tabTrail.target(activeIdx, targetLeft, reduce);
        tabMark = box(parent, accent, 1.5f);
        tabTrail.paint(*tabMark, tabBarY, tabMarkW, 3.f, false, look.light);
    }
    Node &pane(Node &layer, float w, float h, float top, float length, int which) {
        auto clip = child<Node>(layer);
        place(*clip, 0, top, w, h - top);
        clip->setClipChildren(true);
        auto contents = child<Node>(*clip);
        if (which == 0) {
            bodyClip = clip;
            bodyClipTop = top;
            bodyContents = contents;
        }
        maxScroll[which] = max(0.f, length - (h - top));
        auto &s = scroll[which];
        if (s.to > maxScroll[which] || s.current > maxScroll[which])
            s.jump(maxScroll[which]);
        place(*contents, 0, -s.current, w, length);
        originY += top - s.current;
        const bool scrolling = fabsf(s.to - s.current) > 0.5f;
        Box *thumb = mountScrollbar(*clip, w, h - top, length, s.current, maxScroll[which], look, scrolling);
        if (which == 1) {
            subPaneClip = clip;
            subScrollThumb = thumb;
            subContentLen = length;
        }
        return *contents;
    }
    void clearOutgoing() {
        if (face) {
            if (outHeader)
                face->removeChild(outHeader);
            if (outBody)
                face->removeChild(outBody);
        }
        outHeader = outBody = nullptr;
    }
    void rootPanel(float w, float h, bool withHeader = true) {
        w = min(w, float(width()));
        h = min(h, float(height()));
        float x = round(clamp(anchor - w / 2, 0.f, float(width()) - w));
        mainRect = {x, bottom() ? height() - h : 0, w, h};
        column = 0;
        hasHeaderLayer = withHeader;
        if (!face) {
            face = child<Node>(root);
            face->setClipChildren(true);
        }
        place(*face, x, mainRect.y, w, h);
        // Body layer sits beneath headerLayer (z=0), tucked 1px under the 48px
        // rail so no dark seam appears between the two layers during reveal.
        bodyBaseY = withHeader ? (bottom() ? 0.f : 47.f) : 0.f;
        const float bodyH = withHeader ? max(1.f, h - 47.f) : h;
        bodyLayer = box(*face, paper);
        bodyLayer->setZIndex(1);
        place(*bodyLayer, 0.f, bodyBaseY, w, bodyH);
        bodyLayer->setClipChildren(true);
        originX = x;
        originY = mainRect.y + bodyBaseY;
    }
    float bodyHeight() const { return hasHeaderLayer ? max(1.f, mainRect.h - 47.f) : mainRect.h; }
    void audioPanel(Renderer &r) {
        auto &audio = *host.audio;
        const auto *activeSink = host.sink();
        const int masterVol = activeSink ? activeSink->volume : 0;
        const bool masterMuted = activeSink ? activeSink->muted : false;
        const Audio::Kind tabKind = audioTab == 1 ? Audio::Input : audioTab == 2 ? Audio::Stream : Audio::Output;
        vector<const Audio::Device *> items;
        for (auto &d : audio.devices)
            if (d.kind == tabKind)
                items.push_back(&d);
        const float w = 360.f;
        const float innerW = w - 16.f;
        // Fixed top inside bodyLayer: 8px margin + 52px master slider + 8px gap + 44px mute row + 8px gap + 30px tab bar + 8px gap = 158px
        const float pinnedTop = 158.f;
        const float rowH = tabKind == Audio::Stream ? 66.f : 36.f;
        const float rowGap = 6.f;
        const float listLen = items.empty() ? 38.f : (float(items.size()) * (rowH + rowGap) - rowGap + 8.f);
        const float listViewport = min(listLen, 340.f);
        rootPanel(w, 48.f + pinnedTop + listViewport);
        header(r, "音量", soundGlyph(masterMuted, masterVol), w, false, "audio");

        // Pinned master slider + mute toggle row (BarPopupSlider.qml)
        splitSliderRow(*bodyLayer, r, 8.f, 8.f, innerW, "音量", percent(masterVol),
                       clamp(masterVol / 150.f, 0.f, 1.f),
                       activeSink ? Action{Action::Volume, 0, activeSink->kind, activeSink->id} : Action{Action::Volume},
                       masterVol, masterMuted, activeSink && activeSink->volumeWritable);
        toggleRow(*bodyLayer, r, 8.f, 68.f, innerW, "静音", masterMuted,
                  activeSink ? Action{Action::Mute, 0, activeSink->kind, activeSink->id} : Action{Action::Mute},
                  activeSink != nullptr);

        // SegmentedTabBar (Output / Input / Applications) with dual-speed TrailIndicator.
        const float tabY = 120.f;
        const vector<TabSpec> audioTabs = {
            {"输出设备", int(ranges::count(audio.devices, Audio::Output, &Audio::Device::kind))},
            {"输入设备", int(ranges::count(audio.devices, Audio::Input, &Audio::Device::kind))},
            {"应用音量", int(ranges::count(audio.devices, Audio::Stream, &Audio::Device::kind))},
        };
        segmentedTabs(*bodyLayer, r, 8.f, tabY, innerW, audioTabs, audioTab, Action::AudioTab);

        auto &body = pane(*bodyLayer, w, bodyHeight(), pinnedTop, listLen, 0);
        if (items.empty()) {
            const char *emptyMsg = !audio.connected        ? "音频服务未连接"
                                   : tabKind == Audio::Stream ? "暂无应用音频流"
                                   : tabKind == Audio::Input  ? "暂无输入设备"
                                                              : "暂无输出设备";
            alignText(r, *label(body, emptyMsg, 11.f, secondary), w / 2.f, 18.f, true);
            return;
        }
        vector<const Audio::Device *> sinks;
        for (auto &s : audio.devices)
            if (s.kind == Audio::Output)
                sinks.push_back(&s);
        float y = 0.f;
        for (const auto *d : items) {
            const string title = d->title.empty() ? d->name : d->title;
            if (tabKind != Audio::Stream) {
                selectableRow(body, r, 8.f, y, innerW, title, percent(d->volume), d->active,
                              {Action::Device, 0, d->kind, d->id});
            } else {
                place(*box(body, look.face, 6.f), 8.f, y, innerW, 66.f);
                const bool canRoute = sinks.size() > 1;
                string sinkLabel;
                uint32_t nextSinkId = 0;
                for (size_t si = 0; si < sinks.size(); ++si) {
                    if (sinks[si]->id == d->sinkId) {
                        sinkLabel = sinks[si]->title.empty() ? sinks[si]->name : sinks[si]->title;
                        if (canRoute)
                            nextSinkId = sinks[(si + 1) % sinks.size()]->id;
                        break;
                    }
                }
                if (canRoute && !nextSinkId && !sinks.empty())
                    nextSinkId = sinks.front()->id;
                const float routeReserve = canRoute ? 96.f : 0.f;
                line(body, r, title, 50.f, y + 16.f, max(40.f, innerW - 110.f - routeReserve), 12.f, FontWeight::Bold);
                if (canRoute) {
                    const float chipW = 88.f;
                    const float chipX = w - 66.f - chipW;
                    place(*box(body, look.track, 4.f), chipX, y + 6.f, chipW, 20.f);
                    action(body, {chipX, y + 6.f, chipW, 20.f},
                           {Action::StreamRoute, int(nextSinkId), Audio::Stream, d->id}, 4.f);
                    line(body, r, sinkLabel.empty() ? "切换输出" : sinkLabel, chipX + 6.f, y + 16.f, chipW - 12.f,
                         10.f, FontWeight::SemiBold, true);
                }
                line(body, r, percent(d->volume), w - 60.f, y + 16.f, 44.f, 11.f, FontWeight::SemiBold, d->muted);
                action(body, {12.f, y + 12.f, 32.f, 42.f}, {Action::Mute, 0, d->kind, d->id}, 4.f);
                glyph(body, r, soundGlyph(d->muted, d->volume), 28.f, y + 33.f, 16.f, d->muted ? secondary : inkColor);
                const float slW = max(1.f, innerW - 56.f);
                const float fillW = 8.f + clamp(d->volume / 150.f, 0.f, 1.f) * max(0.f, slW - 16.f);
                if (d->volumeWritable)
                    action(body, {50.f, y + 32.f, slW, 26.f}, {Action::Volume, 0, d->kind, d->id}, 4.f);
                auto *track = child<Node>(body);
                place(*track, 50.f, y + 32.f, slW, 26.f);
                track->setTransformOrigin(slW / 2.f, 13.f);
                place(*box(*track, look.track, 4.f), 0.f, 0.f, slW, 26.f);
                auto *fill = box(*track, d->muted ? secondary : accent, 4.f);
                place(*fill, 0.f, 0.f, fillW, 26.f);
                place(*box(*track, d->muted ? secondary : look.sliderThumb, 5.f),
                      clamp(fillW - 5.f, 0.f, max(0.f, slW - 10.f)), 0.f, 10.f, 26.f);
                if (d->volumeWritable)
                    regions.back().slider = {track, fill, d->volume};
            }
            y += rowH + rowGap;
        }
    }

    using Entries = vector<Tray::Entry>;
    static vector<vector<const Tray::Entry *>> sectionizeEntries(const Entries &entries) {
        vector<vector<const Tray::Entry *>> sections;
        for (const auto &e : entries) {
            if (e.separator) {
                if (!sections.empty() && !sections.back().empty())
                    sections.emplace_back();
                continue;
            }
            if (sections.empty())
                sections.emplace_back();
            sections.back().push_back(&e);
        }
        if (!sections.empty() && sections.back().empty())
            sections.pop_back();
        return sections;
    }
    static float measureMenuHeight(const Entries &entries, bool includePadY = true) {
        const auto sections = sectionizeEntries(entries);
        if (sections.empty())
            return includePadY ? 48.f : 32.f;
        float h = includePadY ? kMenuPad * 2.f : 0.f;
        for (size_t s = 0; s < sections.size(); ++s) {
            if (s > 0)
                h += kMenuBlockGap;
            h += float(sections[s].size()) * kMenuRowH;
        }
        return h;
    }
    bool isTrayPinned(const Tray::Item &item) const {
        const string key = trayPinKey(item);
        return !key.empty() && ranges::find(host.config.pinnedTrayKeys, key) != host.config.pinnedTrayKeys.end();
    }
    void toggleTrayPinned(const string &pinKey) {
        if (pinKey.empty())
            return;
        auto mutate = [pinKey](nlohmann::ordered_json &doc) {
            if (!doc.is_object())
                doc = nlohmann::ordered_json::object();
            if (!doc.contains("tray") || !doc["tray"].is_object())
                doc["tray"] = nlohmann::ordered_json::object();
            string current;
            if (auto it = doc["tray"].find("pinnedIds"); it != doc["tray"].end() && it->is_string())
                current = it->get<string>();
            vector<string> keys;
            bool removed = false;
            size_t start = 0;
            while (start <= current.size()) {
                size_t end = current.find('\n', start);
                if (end == string::npos)
                    end = current.size();
                string tok = current.substr(start, end - start);
                auto first = tok.find_first_not_of(" \t\r");
                if (first != string::npos) {
                    auto last = tok.find_last_not_of(" \t\r");
                    tok = tok.substr(first, last - first + 1);
                    if (tok == pinKey)
                        removed = true;
                    else
                        keys.push_back(std::move(tok));
                }
                start = end + 1;
            }
            if (!removed)
                keys.push_back(pinKey);
            string joined;
            for (size_t i = 0; i < keys.size(); ++i) {
                if (i > 0)
                    joined.push_back('\n');
                joined += keys[i];
            }
            doc["tray"]["pinnedIds"] = std::move(joined);
        };
        if (host.config.managed) {
            if (host.configLease && host.configLease->ready()) {
                host.configLease->request(
                    ConfigLease::Domain::Settings,
                    [mutate] {
                        const auto written = ConfigStore::update("settings", mutate);
                        if (written.ok)
                            trace("config_write", "domain=settings ok=1 key=tray.pinnedIds");
                        return written.ok;
                    },
                    [] {});
            }
            return;
        }
        const auto written = ConfigStore::update("settings", mutate);
        if (written.ok) {
            trace("config_write", "domain=settings ok=1 key=tray.pinnedIds via=standalone");
            if (host.onStandaloneConfigChanged)
                host.onStandaloneConfigChanged();
        } else {
            trace("config_write_failed", "domain=settings error=%s key=tray.pinnedIds", written.error.c_str());
        }
    }
    Image *drawTrayIcon(Node &parent, Renderer &r, const Tray::Item &item, float x, float y, float size, Color tint) {
        auto *image = child<Image>(parent);
        image->setFit(ImageFit::Contain);
        image->setHitTestVisible(false);
        place(*image, round(x), round(y), size, size);
        if (!item.rgba.empty() && item.width > 0 && item.height > 0) {
            image->setSourceRaw(r, item.rgba.data(), item.rgba.size(), item.width, item.height, item.width * 4,
                                PixmapFormat::RGBA);
            return image;
        }
        const string path = !item.resolvedIcon.empty() ? item.resolvedIcon : host.index.iconPath(item.iconName);
        if (path.empty() || path.contains("-symbolic."))
            image->setForegroundTint(fixedColorSpec(tint));
        image->setAsyncReadyCallback([this]() { requestUpdate(); });
        image->setSourceFile(r, path.empty() ? iconRoot() + "/apps.svg" : path, {.targetSize = int(ceil(size))});
        trayImages.emplace_back(image, tint);
        return image;
    }
    string activeTrayKey() const {
        if (owner.type == Control::Item)
            return owner.key;
        if (owner.type == Control::Drawer && (drawerPage == "menu" || drawerOutgoingPage == "menu"))
            return drawerMenuKey;
        return {};
    }
    bool isTrayMenuSurface() const {
        return owner.type == Control::Item || (owner.type == Control::Drawer && drawerPage == "menu");
    }
    bool subInteractable() const {
        return sub && !collapsing && !subDataStale && slide.current >= 0.99f && subGeomT.current >= 0.95f;
    }
    void resetDrawerState() {
        drawerPage.clear();
        drawerOutgoingPage.clear();
        drawerMenuKey.clear();
        drawerSlide.jump(1.f);
        drawerFromH = drawerTargetH = 0.f;
        drawerSwapActive = false;
        drawerHeaderNode = drawerPageClip = drawerListNode = drawerMenuNode = nullptr;
    }
    void resetSubmenuState() {
        path.clear();
        collapsing = false;
        slide.jump(0.f);
        subShownValid = false;
        subDataStale = false;
        subShownId = -1;
        subShownTitle.clear();
        subShownEntries.clear();
        subGeomInit = false;
        subGeomAnimating = false;
        subGeomT.jump(1.f);
        subEnvRect = bridgeRect = {};
        hoveredParent = -1;
        submenuDue = 0;
        leafDismissPending = false;
        scroll[1].jump(0.f);
    }
    void beginDrawerPageSwap(const string &next, float sign, float curH) {
        if (next == drawerPage && drawerOutgoingPage.empty())
            return;
        drawerFromH = curH > 0.f ? curH : drawerTargetH;
        drawerSlideSign = sign < 0.f ? -1.f : 1.f;
        if (reduce) {
            drawerSwapActive = false;
            drawerOutgoingPage.clear();
            drawerPage = next;
            drawerSlide.jump(1.f);
            if (next.empty())
                drawerMenuKey.clear();
            refresh();
            return;
        }
        drawerSwapActive = true;
        drawerSlide.jump(0.f);
        drawerSlide.target(1.f);
        drawerOutgoingPage = drawerPage;
        drawerPage = next;
        refresh();
    }
    float drawerHeaderWeight() const {
        if (!drawerSwapActive)
            return drawerPage.empty() ? 0.f : 1.f;
        if (drawerOutgoingPage.empty())
            return drawerPage.empty() ? 0.f : drawerSlide.current;
        if (drawerPage.empty())
            return 1.f - drawerSlide.current;
        return 1.f;
    }
    vector<const Tray::Item *> drawerItems() const {
        vector<const Tray::Item *> out;
        if (!host.tray)
            return out;
        for (const auto &it : host.tray->items) {
            if (!isTrayPinned(it))
                out.push_back(&it);
        }
        for (const auto &it : host.tray->items) {
            if (isTrayPinned(it) && host.isTrayElided(output, it.key))
                out.push_back(&it);
        }
        return out;
    }
    float measureDrawerListHeight(const vector<const Tray::Item *> &items) const {
        if (items.empty())
            return 36.f;
        return float(items.size()) * 36.f + float(items.size() - 1) * 4.f;
    }
    float menuRowOffsetY(const Entries &entries, int targetId, float padY = kMenuPad) const {
        const auto sections = sectionizeEntries(entries);
        float y = padY;
        for (size_t s = 0; s < sections.size(); ++s) {
            if (s > 0)
                y += kMenuBlockGap;
            for (const auto *e : sections[s]) {
                if (e->id == targetId)
                    return y;
                y += kMenuRowH;
            }
        }
        return padY;
    }
    // Render grouped menu rows matching BarContextPopupActions / ContextMenuRow:
    // separator-delimited 6px-rounded `look.face` blocks separated by 6px gaps,
    // no hairline dividers, shared leading icon/toggle rail, and subtle press scale.
    void renderMenuBody(Node &n, Renderer &r, const Entries &entries, bool loading, bool allowHit, float padX = kMenuPad,
                        float padY = kMenuPad) {
        if (loading) {
            place(*box(n, look.face, kMenuCardR), padX, padY, kMenuContentW, 56.f);
            alignText(r, *label(n, "正在加载菜单…", 12.f, secondary), padX + kMenuContentW * 0.5f, padY + 28.f, true);
            return;
        }
        const auto sections = sectionizeEntries(entries);
        if (sections.empty()) {
            place(*box(n, look.face, kMenuCardR), padX, padY, kMenuContentW, 32.f);
            alignText(r, *label(n, "暂无菜单项", 12.f, secondary), padX + kMenuContentW * 0.5f, padY + 16.f, true);
            return;
        }
        bool hasRail = false;
        for (const auto &sec : sections) {
            for (const auto *e : sec) {
                if (e->isToggle() || e->checked || !e->iconName.empty()) {
                    hasRail = true;
                    break;
                }
            }
            if (hasRail)
                break;
        }
        const float labelX = hasRail ? 36.f : 12.f;
        const float baseOx = originX, baseOy = originY;
        float y = padY;
        for (size_t s = 0; s < sections.size(); ++s) {
            if (s > 0)
                y += kMenuBlockGap;
            const auto &sec = sections[s];
            const float bh = float(sec.size()) * kMenuRowH;
            place(*box(n, look.face, kMenuCardR), padX, y, kMenuContentW, bh);
            for (size_t i = 0; i < sec.size(); ++i) {
                const auto &e = *sec[i];
                const float ry = y + float(i) * kMenuRowH;
                auto *rn = child<Node>(n);
                place(*rn, padX, ry, kMenuContentW, kMenuRowH);
                rn->setTransformOrigin(kMenuContentW * 0.5f, kMenuRowH * 0.5f);
                rn->setOpacity(e.enabled ? 1.f : 0.42f);
                if (allowHit && e.enabled) {
                    originX = baseOx + padX;
                    originY = baseOy + ry;
                    action(*rn, {0.f, 0.f, kMenuContentW, kMenuRowH},
                           {e.submenu ? Action::Submenu : Action::Menu, e.id}, kMenuCardR);
                    regions.back().pressNode = rn;
                }
                if (e.toggle == Tray::Entry::Toggle::Radio) {
                    auto *ring = box(*rn, transparent, 6.f);
                    ring->setBorder(e.checked ? accent : withAlpha(secondary, 0.7f), 1.5f);
                    place(*ring, 12.f, 10.f, 12.f, 12.f);
                    if (e.checked)
                        place(*box(*rn, accent, 3.f), 15.f, 13.f, 6.f, 6.f);
                } else if (e.checked) {
                    glyph(*rn, r, "check", 18.f, kMenuRowH * 0.5f, 14.f, accent);
                } else if (e.toggle == Tray::Entry::Toggle::Check) {
                    auto *sq = box(*rn, transparent, 3.f);
                    sq->setBorder(withAlpha(secondary, 0.45f), 1.25f);
                    place(*sq, 12.f, 10.f, 12.f, 12.f);
                } else if (!e.iconName.empty()) {
                    const string icon = host.index.iconPath(e.iconName);
                    if (!icon.empty()) {
                        auto *img = child<Image>(*rn);
                        img->setFit(ImageFit::Contain);
                        img->setHitTestVisible(false);
                        place(*img, 10.f, 8.f, 16.f, 16.f);
                        if (icon.contains("-symbolic."))
                            img->setForegroundTint(fixedColorSpec(secondary));
                        img->setAsyncReadyCallback([this]() { requestUpdate(); });
                        img->setSourceFile(r, icon, {.targetSize = 16});
                    }
                }
                const float trailReserve = e.submenu ? 28.f : 10.f;
                line(*rn, r, e.label, labelX, kMenuRowH * 0.5f, kMenuContentW - labelX - trailReserve, 13.f,
                     FontWeight::Normal, !e.enabled);
                if (e.submenu)
                    drawIconSpec(*rn, r, submenuLeft ? "lazer:chevron-left.svg" : "lazer:chevron-right.svg",
                                 kMenuContentW - 15.f, kMenuRowH * 0.5f, 14.f, secondary);
            }
            y += bh;
        }
        originX = baseOx;
        originY = baseOy;
    }
    void mountSubmenu(Renderer &r, const Entries &rootEntries, float triggerLocalY) {
        if (path.empty())
            return;
        const Tray::Entry *liveSub = findTrayEntry(rootEntries, path.back());
        if (!collapsing && liveSub) {
            if (!liveSub->children.empty()) {
                if (subShownId != liveSub->id)
                    scroll[1].jump(0.f);
                subShownId = liveSub->id;
                subShownTitle = liveSub->label;
                subShownEntries = liveSub->children;
                subShownValid = true;
                subDataStale = false;
            } else if (subShownValid && subShownId != liveSub->id) {
                subDataStale = true;
            } else if (!subShownValid) {
                subShownId = liveSub->id;
                subShownTitle = liveSub->label;
                subShownEntries.clear();
                subDataStale = true;
            }
        }
        if (!subShownValid && subShownEntries.empty() && !subDataStale)
            return;

        const float rightSpace = float(width()) - (mainRect.x + mainRect.w);
        const float leftSpace = mainRect.x;
        submenuLeft = rightSpace < (kMenuW + kSubmenuGap) && leftSpace >= (kMenuW + kSubmenuGap);

        const float subContentLen = subShownEntries.empty() ? (subDataStale ? 72.f : 48.f) : measureMenuHeight(subShownEntries);
        // Align with Quickshell BarTrayMenuContent.qml: clamp the submenu inside
        // the primary menu bounds (tall submenus scroll internally) and slide
        // horizontally at full height instead of unfolding vertically.
        const float mainTop = mainRect.y;
        const float mainBottom = mainRect.y + mainRect.h;
        const float targetH = min(mainRect.h, kSubmenuHeaderH + subContentLen);
        const float clampedTriggerY = clamp(mainRect.y + triggerLocalY, mainRect.y + bodyBaseY,
                                            max(mainRect.y + bodyBaseY, mainBottom - kMenuRowH));
        const float firstRowOff = bottom() ? kMenuPad : (47.f + kMenuPad);
        const float targetY = clamp(clampedTriggerY - firstRowOff, mainTop, max(mainTop, mainBottom - targetH));
        const float targetX = submenuLeft ? (mainRect.x - kSubmenuGap - kMenuW) : (mainRect.x + mainRect.w + kSubmenuGap);

        if (!subGeomInit || reduce) {
            subFromY = subTargetY = subCurrY = targetY;
            subFromH = subTargetH = subCurrH = targetH;
            subGeomT.jump(1.f);
            subGeomInit = true;
            subGeomAnimating = false;
        } else if (fabsf(targetY - subTargetY) > 0.5f || fabsf(targetH - subTargetH) > 0.5f) {
            subFromY = subCurrY;
            subFromH = subCurrH;
            subTargetY = targetY;
            subTargetH = targetH;
            subGeomT.jump(0.f);
            subGeomT.target(1.f);
            subGeomAnimating = true;
        }

        const float envY = min(subCurrY, subTargetY);
        const float envBottom = max(subCurrY + subCurrH, subTargetY + subTargetH);
        subRect = {targetX, subCurrY, kMenuW, subCurrH};
        subEnvRect = {targetX, envY, kMenuW, max(1.f, envBottom - envY)};
        const float bx = submenuLeft ? (targetX + kMenuW) : (mainRect.x + mainRect.w);
        const float bw = submenuLeft ? max(0.f, mainRect.x - bx) : max(0.f, targetX - bx);
        const float by = min(mainRect.y, subEnvRect.y);
        const float bh = max(mainRect.y + mainRect.h, subEnvRect.y + subEnvRect.h) - by;
        bridgeRect = bw > 0.f && bh > 0.f ? Rect{bx, by, bw, bh} : Rect{};

        // Stationary clip frame tucked 1px behind opaque `face` so zero subpixel
        // seam appears at fractional scales (e.g. 1.75x) with kSubmenuGap = 0.
        subClip = child<Node>(root);
        subClip->setZIndex(0);
        subClip->setClipChildren(true);
        const float seamX = round(mainRect.x);
        const float seamRight = round(mainRect.x + mainRect.w);
        if (submenuLeft)
            place(*subClip, 0.f, 0.f, max(1.f, seamX + 1.f), float(height()));
        else
            place(*subClip, max(0.f, seamRight - 1.f), 0.f, max(1.f, float(width()) - max(0.f, seamRight - 1.f)),
                  float(height()));

        sub = box(*subClip, paper);
        sub->setOpacity(1.f);
        sub->setClipChildren(true);
        const float subFullW = kMenuW + 1.f;
        const float subInnerX = submenuLeft ? 0.f : 1.f;
        const float restLocalX = submenuLeft ? (seamX - kMenuW) : 0.f;
        const float hiddenLocalX = submenuLeft ? seamX : -kMenuW;
        place(*sub, round(lerp(hiddenLocalX, restLocalX, slide.current)), round(subCurrY), subFullW, subCurrH);

        // Submenu 48px rail header without the leading bar.
        const float subHdrY = bottom() ? max(0.f, subCurrH - kSubmenuHeaderH) : 0.f;
        const float subBodyY = bottom() ? 0.f : 47.f;
        const float subBodyVisH = max(1.f, subCurrH - 47.f);
        subHeader = child<Node>(*sub);
        subHeader->setZIndex(2);
        place(*subHeader, 0.f, subHdrY, subFullW, kSubmenuHeaderH);
        place(*box(*subHeader, look.railInk), 0.f, 0.f, subFullW, kSubmenuHeaderH);
        line(*subHeader, r, subShownTitle, subInnerX + 16.f, 24.f, kMenuW - 32.f, 13.f, FontWeight::Bold);

        subBodyLayer = box(*sub, paper);
        subBodyLayer->setZIndex(1);
        place(*subBodyLayer, subInnerX, subBodyY, kMenuW, subBodyVisH);
        subBodyLayer->setClipChildren(true);
        column = 1;
        originX = targetX;
        originY = subCurrY + subBodyY;
        auto &nested = pane(*subBodyLayer, kMenuW, subBodyVisH, 0.f, subContentLen, 1);
        renderMenuBody(nested, r, subShownEntries, subDataStale && subShownEntries.empty(), true);
        column = 0;
    }
    void trayHeader(Renderer &r, const Tray::Item &item, float w) {
        auto *hl = child<Node>(*face);
        hl->setZIndex(2);
        headerBaseY = bottom() ? max(0.f, mainRect.h - 48.f) : 0.f;
        place(*hl, 0.f, headerBaseY, w, 48.f);
        headerLayer = hl;
        hasHeaderLayer = true;
        place(*box(*hl, look.railInk), 0.f, 0.f, w, 48.f);
        drawTrayIcon(*hl, r, item, 12.f, 16.f, 16.f, inkColor);
        const string pinKey = trayPinKey(item);
        const bool hasPin = !pinKey.empty();
        line(*hl, r, trayDisplayTitle(item), 36.f, 24.f, w - (hasPin ? 84.f : 48.f), 13.f, FontWeight::Bold);
        const float savedY = originY;
        originY = mainRect.y + headerBaseY;
        if (hasPin) {
            const bool isPinned = isTrayPinned(item);
            action(*hl, {w - 40.f, 8.f, 32.f, 32.f}, {Action::TrayPin, 0, Audio::Output, 0, pinKey}, 6.f);
            drawIconSpec(*hl, r, "lazer:pin.svg", w - 24.f, 24.f, 14.f, isPinned ? accent : withAlpha(secondary, 0.72f));
        }
        originY = savedY;
    }
    void trayPanel(Renderer &r) {
        auto item = host.item(owner.key);
        if (!item)
            return;
        auto &tray = *host.tray;
        if (heldTrayKey != owner.key) {
            heldTrayKey = owner.key;
            heldTrayHeight = 0.f;
            resetSubmenuState();
        }
        static const Entries empty;
        const bool loaded = tray.menuKey == owner.key && tray.menuLoadedKey == owner.key;
        const Entries &entries = loaded ? tray.menu : empty;
        float bodyLen = loaded ? measureMenuHeight(entries) : max(72.f, heldTrayHeight);
        if (loaded && bodyLen > 20.f)
            heldTrayHeight = bodyLen;
        const float maxMenuH = max(180.f, float(height()) * 0.7f);
        rootPanel(kMenuW, min(maxMenuH, 48.f + bodyLen));
        submenuLeft = (float(width()) - (mainRect.x + mainRect.w)) < (kMenuW + kSubmenuGap) &&
                      mainRect.x >= (kMenuW + kSubmenuGap);
        face->setZIndex(1);
        trayHeader(r, *item, kMenuW);
        auto &body = pane(*bodyLayer, kMenuW, bodyHeight(), 0.f, bodyLen, 0);
        renderMenuBody(body, r, entries, !loaded, true);
        if (!path.empty()) {
            const float triggerLocalY =
                bodyBaseY + menuRowOffsetY(entries, path.back()) - scroll[0].current;
            mountSubmenu(r, entries, triggerLocalY);
        }
    }
    void drawer(Renderer &r) {
        auto &tray = *host.tray;
        const auto items = drawerItems();
        if (drawerPage == "menu" && !host.item(drawerMenuKey)) {
            resetSubmenuState();
            drawerPage.clear();
            drawerOutgoingPage.clear();
            drawerMenuKey.clear();
            drawerSwapActive = false;
        }
        const Tray::Item *selected = drawerPage == "menu" || drawerOutgoingPage == "menu"
                                         ? host.item(drawerMenuKey)
                                         : nullptr;
        const bool loaded = selected && tray.menuKey == drawerMenuKey && tray.menuLoadedKey == drawerMenuKey;
        static const Entries empty;
        const Entries &entries = loaded ? tray.menu : empty;
        if (!drawerMenuKey.empty() && heldTrayKey != drawerMenuKey) {
            heldTrayKey = drawerMenuKey;
            heldTrayHeight = 0.f;
        }
        const float maxMenuH = max(180.f, float(height()) * 0.7f);
        const float listNatH = min(360.f, measureDrawerListHeight(items));
        const float rawMenuH = selected ? (loaded ? measureMenuHeight(entries, false) : max(56.f, heldTrayHeight)) : 32.f;
        if (selected && loaded && rawMenuH > 20.f)
            heldTrayHeight = rawMenuH;
        const float menuNatH = min(max(180.f, maxMenuH - 48.f - 46.f), rawMenuH);
        const float curPageH = drawerPage == "menu" ? menuNatH : listNatH;
        drawerTargetH = curPageH;
        const float hw = drawerHeaderWeight();
        const float subHdrH = 32.f * hw;
        const float subHdrGap = 6.f * hw;
        const float clipH = drawerSwapActive ? lerp(drawerFromH, drawerTargetH, drawerSlide.current) : drawerTargetH;
        const float totalBodyH = kMenuPad * 2.f + subHdrH + subHdrGap + clipH;

        rootPanel(kMenuW, 48.f + totalBodyH);
        submenuLeft = (float(width()) - (mainRect.x + mainRect.w)) < (kMenuW + kSubmenuGap) &&
                      mainRect.x >= (kMenuW + kSubmenuGap);
        face->setZIndex(1);
        header(r, "系统托盘", "apps", kMenuW, drawerPage == "menu");

        auto *body = bodyLayer;
        const float baseOx = originX, baseOy = originY;
        const bool regEnabled = !drawerSwapActive;

        // Collapsible subpage header (chevron-left + app icon + title + pin),
        // matching BarTrayDrawerContent.qml & BarContextPopupActions.qml.
        drawerHeaderNode = child<Node>(*body);
        place(*drawerHeaderNode, kMenuPad, kMenuPad, kMenuContentW, max(1.f, subHdrH));
        drawerHeaderNode->setVisible(subHdrH > 0.5f);
        drawerHeaderNode->setClipChildren(true);
        place(*box(*drawerHeaderNode, look.face, kMenuCardR), 0.f, 0.f, kMenuContentW, 32.f);
        if (regEnabled && drawerPage == "menu") {
            originX = baseOx + kMenuPad;
            originY = baseOy + kMenuPad;
            action(*drawerHeaderNode, {0.f, 0.f, 32.f, 32.f}, {Action::DrawerBack}, kMenuCardR);
        }
        drawIconSpec(*drawerHeaderNode, r, "lazer:chevron-left.svg", 16.f, 16.f, 14.f, inkColor);
        if (selected) {
            const string pinKey = trayPinKey(*selected);
            const bool hasPin = !pinKey.empty();
            drawTrayIcon(*drawerHeaderNode, r, *selected, 36.f, 8.f, 16.f, inkColor);
            line(*drawerHeaderNode, r, trayDisplayTitle(*selected), 58.f, 16.f,
                 kMenuContentW - 58.f - (hasPin ? 36.f : 8.f), 12.f, FontWeight::Bold);
            if (hasPin) {
                const bool isPinned = isTrayPinned(*selected);
                if (regEnabled && drawerPage == "menu") {
                    originX = baseOx + kMenuPad;
                    originY = baseOy + kMenuPad;
                    action(*drawerHeaderNode, {kMenuContentW - 32.f, 0.f, 32.f, 32.f},
                           {Action::TrayPin, 0, Audio::Output, 0, pinKey}, kMenuCardR);
                }
                drawIconSpec(*drawerHeaderNode, r, "lazer:pin.svg", kMenuContentW - 16.f, 16.f, 14.f,
                             isPinned ? accent : withAlpha(secondary, 0.72f));
            }
        }

        const float clipTop = kMenuPad + subHdrH + subHdrGap;
        drawerPageClip = child<Node>(*body);
        place(*drawerPageClip, kMenuPad, clipTop, kMenuContentW, max(1.f, clipH));
        drawerPageClip->setClipChildren(true);
        drawerListNode = drawerMenuNode = nullptr;

        if (drawerPage.empty() || (drawerSwapActive && drawerOutgoingPage.empty())) {
            const bool isIn = drawerPage.empty();
            const float contentLen = measureDrawerListHeight(items);
            auto *pg = child<Node>(*drawerPageClip);
            place(*pg, 0.f, 0.f, kMenuContentW, listNatH);
            drawerListNode = pg;
            originX = baseOx + kMenuPad;
            originY = baseOy + clipTop;
            auto &list = pane(*pg, kMenuContentW, listNatH, 0.f, contentLen, 0);
            if (items.empty()) {
                place(*box(list, look.face, kMenuCardR), 0.f, 0.f, kMenuContentW, 36.f);
                alignText(r, *label(list, "没有隐藏的托盘图标", 11.f, secondary), kMenuContentW * 0.5f, 18.f, true);
            } else {
                float y = 0.f;
                const float listOx = originX, listOy = originY;
                for (const auto *item : items) {
                    const string pinKey = trayPinKey(*item);
                    const bool hasPin = !pinKey.empty();
                    const bool hasMenu = item->hasMenu;
                    const float btnW = (hasPin ? 28.f : 0.f) + (hasMenu ? 28.f : 0.f) + (hasPin && hasMenu ? 2.f : 0.f);
                    const float rowMainW = kMenuContentW - (btnW > 0.f ? btnW + 6.f : 0.f);
                    auto *rn = child<Node>(list);
                    place(*rn, 0.f, y, kMenuContentW, 36.f);
                    rn->setTransformOrigin(kMenuContentW * 0.5f, 18.f);
                    place(*box(*rn, look.face, kMenuCardR), 0.f, 0.f, kMenuContentW, 36.f);
                    if (isIn && regEnabled) {
                        originX = listOx;
                        originY = listOy + y;
                        action(*rn, {0.f, 0.f, rowMainW, 36.f},
                               {Action::DrawerRow, 0, Audio::Output, 0, item->key}, kMenuCardR);
                        regions.back().pressNode = rn;
                    }
                    drawTrayIcon(*rn, r, *item, 10.f, 9.f, 18.f, secondary);
                    line(*rn, r, trayDisplayTitle(*item), 36.f, 18.f, max(1.f, rowMainW - 42.f), 12.f);
                    float bx = kMenuContentW - 4.f;
                    if (hasMenu) {
                        bx -= 28.f;
                        if (isIn && regEnabled) {
                            originX = listOx;
                            originY = listOy + y;
                            action(*rn, {bx, 4.f, 28.f, 28.f},
                                   {Action::DrawerOpenMenu, 0, Audio::Output, 0, item->key}, 6.f);
                        }
                        drawIconSpec(*rn, r, "lazer:chevron-right.svg", bx + 14.f, 18.f, 14.f, secondary);
                        bx -= 2.f;
                    }
                    if (hasPin) {
                        bx -= 28.f;
                        const bool isPinned = isTrayPinned(*item);
                        if (isIn && regEnabled) {
                            originX = listOx;
                            originY = listOy + y;
                            action(*rn, {bx, 4.f, 28.f, 28.f},
                                   {Action::TrayPin, 0, Audio::Output, 0, pinKey}, 6.f);
                        }
                        drawIconSpec(*rn, r, "lazer:pin.svg", bx + 14.f, 18.f, 14.f,
                                     isPinned ? accent : withAlpha(secondary, 0.72f));
                    }
                    y += 40.f;
                }
            }
        }

        if (drawerPage == "menu" || (drawerSwapActive && drawerOutgoingPage == "menu")) {
            const bool isIn = drawerPage == "menu";
            auto *pg = child<Node>(*drawerPageClip);
            place(*pg, 0.f, 0.f, kMenuContentW, menuNatH);
            drawerMenuNode = pg;
            originX = baseOx + kMenuPad;
            originY = baseOy + clipTop;
            auto &menuPane = pane(*pg, kMenuContentW, menuNatH, 0.f, rawMenuH, 0);
            renderMenuBody(menuPane, r, entries, selected && !loaded, isIn && regEnabled, 0.f, 0.f);
            if (isIn && regEnabled && !path.empty()) {
                const float triggerLocalY =
                    bodyBaseY + clipTop + menuRowOffsetY(entries, path.back(), 0.f) - scroll[0].current;
                mountSubmenu(r, entries, triggerLocalY);
            }
        }

        originX = baseOx;
        originY = baseOy;
        const float dist = max(kMenuContentW, 260.f);
        const float p = drawerSlide.current;
        if (drawerHeaderNode) {
            float hx = 0.f, hop = drawerPage.empty() ? 0.f : 1.f;
            if (drawerSwapActive) {
                if (drawerPage.empty() && !drawerOutgoingPage.empty()) {
                    hx = -drawerSlideSign * dist * p;
                    hop = 1.f - p;
                } else if (!drawerPage.empty() && drawerOutgoingPage.empty()) {
                    hx = drawerSlideSign * dist * (1.f - p);
                    hop = p;
                } else {
                    hop = 1.f;
                }
            }
            drawerHeaderNode->setPosition(kMenuPad + round(hx), kMenuPad);
            drawerHeaderNode->setOpacity(hop);
        }
        if (drawerListNode) {
            drawerListNode->setPosition(
                round(drawerPage.empty() ? (drawerSwapActive ? drawerSlideSign * dist * (1.f - p) : 0.f)
                                         : (-drawerSlideSign * dist * p)),
                0.f);
            drawerListNode->setOpacity(drawerPage.empty() ? (drawerSwapActive ? p : 1.f)
                                                          : (drawerSwapActive ? 1.f - p : 0.f));
        }
        if (drawerMenuNode) {
            drawerMenuNode->setPosition(
                round(drawerPage == "menu" ? (drawerSwapActive ? drawerSlideSign * dist * (1.f - p) : 0.f)
                                           : (-drawerSlideSign * dist * p)),
                0.f);
            drawerMenuNode->setOpacity(drawerPage == "menu" ? (drawerSwapActive ? p : 1.f)
                                                            : (drawerSwapActive ? 1.f - p : 0.f));
        }
    }
    void screenshotPanel(Renderer &r) {
        struct Entry {
            const char *id;
            const char *title;
            const char *hint;
            const char *glyph;
        };
        vector<Entry> items;
        items.push_back({"region", "区域截图", "智能识别 / 框选", "screenshot"});
        items.push_back({"fullscreen", "全屏截图", "当前显示器", "maximize"});
        items.push_back({"window", "窗口截图", "当前活动窗口", "app-window"});
        if (host.config.screenshot.ocrEnabled)
            items.push_back({"ocr", "文字识别 (OCR)", "框选并提取文字", "text-recognition"});
        items.push_back({"color", "屏幕取色", "像素放大镜", "color-picker"});
        items.push_back({"settings", "截图设置", "输出 / OCR 配置", "settings"});

        constexpr float w = 248.f;
        constexpr float rowH = 38.f;
        constexpr float gap = 4.f;
        const float bodyH = 16.f + float(items.size()) * rowH + float(items.size() - 1) * gap;
        rootPanel(w, 48.f + bodyH);
        header(r, "截图与识别", "screenshot", w);
        float y = 8.f;
        for (const auto &it : items) {
            action(*bodyLayer, {8.f, y, w - 16.f, rowH}, {Action::ScreenshotAction, 0, Audio::Output, 0, it.id}, 6.f);
            auto *g = child<Glyph>(*bodyLayer);
            g->setGlyph(it.glyph);
            g->setGlyphSize(16.f);
            g->setColor(string_view(it.id) == "region" ? look.accent : inkColor);
            g->setHitTestVisible(false);
            g->measure(r);
            g->setPosition(18.f, round(y + (rowH - g->height()) * 0.5f));
            line(*bodyLayer, r, it.title, 42.f, y + 13.f, 188.f, 12.5f, FontWeight::SemiBold);
            line(*bodyLayer, r, it.hint, 42.f, y + 27.f, 188.f, 10.5f, FontWeight::Normal, true);
            y += rowH + gap;
        }
    }
    void systemPanel(Renderer &r) {
        const auto &s = host.status;
        vector<pair<string, string>> rows;
        if (s.cpu >= 0)
            rows.emplace_back("处理器", percent(s.cpu));
        if (s.memory >= 0)
            rows.emplace_back("内存", percent(s.memory));
        if (s.battery >= 0)
            rows.emplace_back(s.charging ? "电池 · 充电中" : "电池", percent(s.battery));
        if (s.brightness >= 0)
            rows.emplace_back("屏幕亮度", percent(s.brightness));
        if (!s.network.empty())
            rows.emplace_back("网络链路", s.network == "wifi"       ? "Wi-Fi"
                                          : s.network == "ethernet" ? "以太网"
                                                                    : "未连接");
        rootPanel(260, 48 + 16 + max<size_t>(1, rows.size()) * 36);
        header(r, "系统状态", "device-desktop", mainRect.w);
        float y = 8;
        if (rows.empty())
            line(*bodyLayer, r, "正在读取系统状态", 16, y + 16, 228, 12, FontWeight::Normal, true);
        for (auto &[key, value] : rows) {
            place(*box(*bodyLayer, look.face, 6.f), 8, y, mainRect.w - 16, 32);
            line(*bodyLayer, r, key, 18, y + 16, 150, 12);
            line(*bodyLayer, r, value, mainRect.w - 76, y + 16, 60, 12, FontWeight::SemiBold);
            y += 36;
        }
    }
    void brightnessPanel(Renderer &r) {
        const auto &b = host.devices.brightness;
        const int pct = b.known && b.percent >= 0 ? b.percent : host.status.brightness;
        const bool avail = b.known ? b.available : pct >= 0;
        const float w = 260.f;
        const bool showReason = avail && !b.reason.empty();
        // Quick BarPopupSlider.qml: 8px inset + 52px split LazerSettingsRow (+ optional footer) + 8px bottom.
        const float cardH = avail ? (showReason ? 72.f : 52.f) : 44.f;
        rootPanel(w, 48.f + 16.f + cardH);
        header(r, "屏幕亮度", "sun", w);
        if (!avail) {
            place(*box(*bodyLayer, look.face, 6.f), 8.f, 8.f, w - 16.f, cardH);
            line(*bodyLayer, r, b.reason.empty() ? "未检测到背光设备" : b.reason, 18.f, 30.f, w - 36.f, 12.f,
                 FontWeight::Normal, true);
            return;
        }
        const int shown = clamp(pct, 1, 100);
        if (showReason) {
            place(*box(*bodyLayer, look.face, 6.f), 8.f, 8.f, w - 16.f, cardH);
            line(*bodyLayer, r, b.reason, 20.f, 68.f, w - 40.f, 11.f, FontWeight::Normal, true);
        }
        splitSliderRow(*bodyLayer, r, 8.f, 8.f, w - 16.f, "亮度", percent(shown), clamp(shown / 100.f, 0.f, 1.f),
                       {Action::BrightnessSet}, shown);
    }
    void batteryPanel(Renderer &r) {
        const auto &b = host.devices.battery;
        const auto sum = power_policy::summarizeBattery(b, host.status);
        const auto lid = power_policy::lidRowInfo(b);
        const bool avail = sum.avail;
        const bool ready = sum.ready;
        const int pct = sum.percent;
        const Color amber = look.warning;
        const Color pink = look.error;
        const Color stateColor = sum.tone == power_policy::BatterySummary::Tone::Charging ? amber
                                 : sum.tone == power_policy::BatterySummary::Tone::Warning ? pink
                                                                                           : accent;
        const bool profileEditable = !host.config.managed && host.standalone != nullptr;
        const bool energyEditable = !host.config.managed;
        const bool lidEditable = lid.available && (host.config.managed || host.standalone != nullptr);
        const float w = 260.f;
        const float innerW = w - 16.f;

        const auto &cfg = host.config;
        const string policy = power_policy::resolveEnergyMode(cfg.energyMode, cfg.reduceEffectsOnBattery);
        const int profileIdx = b.powerGovernorMode == power_policy::kPowerModeOptions[0].first   ? 0
                               : b.powerGovernorMode == power_policy::kPowerModeOptions[2].first ? 2
                                                                                                 : 1;
        const int energyIdx = policy == power_policy::kEnergyModeOptions[0].first   ? 0
                              : policy == power_policy::kEnergyModeOptions[2].first ? 2
                                                                                    : 1;
        if (!flyoutModeInit) {
            flyoutProfileSlide.jump(float(profileIdx));
            flyoutEnergyModeSlide.jump(float(energyIdx));
            flyoutEnergySlide.jump(flyoutEnergyOpen ? 1.f : 0.f);
            flyoutModeInit = true;
        }
        if (flyoutEnergySlide.current < 1.f)
            flyoutEnergyModeSlide.jump(float(energyIdx));
        flyoutProfileSlide.target(float(profileIdx));
        flyoutEnergyModeSlide.target(float(energyIdx));
        flyoutEnergySlide.target(flyoutEnergyOpen ? 1.f : 0.f);
        moving |= flyoutProfileSlide.current != flyoutProfileSlide.to ||
                  flyoutEnergyModeSlide.current != flyoutEnergyModeSlide.to ||
                  flyoutEnergySlide.current != flyoutEnergySlide.to;

        // Pre-measure exact layout heights so rootPanel, clip, and inputRegion match content.
        const float cardH =
            68.f + (sum.showRate ? 18.f : 0.f) + (sum.showTime ? 18.f : 0.f) + ((sum.showRate || sum.showTime) ? 12.f : 0.f);
        const float segH = ui_controls::segmentedModeHeight(true);
        const float profileCardH = 26.f + segH;
        const float discHdrH = ui_controls::actionRowHeight(true);
        const float checkH = ui_controls::energyChecklistHeight(true);
        const float fullEnergyBodyH = 6.f + segH + 6.f + checkH;
        const float openFrac = clamp(flyoutEnergySlide.current, 0.f, 1.f);
        const float energyDrawerH = round(fullEnergyBodyH * openFrac);
        const float errH = flyoutPowerError.empty() ? 0.f : 22.f;
        const float lidH = ui_controls::measureToggleCardHeight(r, innerW, lid.subtitle);
        const float totalBodyH =
            8.f + cardH + 8.f + profileCardH + 8.f + discHdrH + energyDrawerH + 8.f + errH + lidH + 8.f;
        const float maxWinH = max(180.f, float(height()) - 16.f);
        const bool scrollable = (48.f + totalBodyH) > maxWinH;
        rootPanel(w, min(48.f + totalBodyH, maxWinH));
        header(r, "电池", sum.charging ? "battery-charging" : "battery-3", w, false, "battery");
        Node &body = scrollable ? pane(*bodyLayer, w, bodyHeight(), 0.f, totalBodyH, 0) : *bodyLayer;

        float y = 8.f;
        place(*box(body, look.face, cardRadius), 8.f, y, innerW, cardH);
        if (!avail) {
            line(body, r, b.reason.empty() ? "无电池" : b.reason, 20.f, y + 24.f, innerW - 24.f, 12.f,
                 FontWeight::Normal, true);
        } else {
            auto pctLabel = label(body, ready && pct >= 0 ? to_string(pct) + "%" : "—", 24.f,
                                  (sum.charging || sum.plugged) ? amber : sum.warn ? pink : inkColor, FontWeight::Bold);
            pctLabel->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
            alignText(r, *pctLabel, 20.f, y + 24.f);
            auto *stLbl = label(body, sum.stateText, 11.f,
                                (sum.charging || sum.plugged) ? amber : sum.warn ? pink : secondary,
                                FontWeight::SemiBold);
            stLbl->measure(r);
            stLbl->setPosition(round(w - 20.f - stLbl->width()), round(y + 24.f - stLbl->height() / 2.f));
            place(*box(body, look.track, 3.f), 20.f, y + 48.f, innerW - 24.f, 6.f);
            float fillW = ready && pct >= 0 ? (innerW - 24.f) * clamp(pct / 100.f, 0.f, 1.f) : 0.f;
            if (fillW > 0)
                place(*box(body, stateColor, 3.f), 20.f, y + 48.f, fillW, 6.f);
            float ty = y + 66.f;
            if (sum.showRate || sum.showTime) {
                place(*box(body, withAlpha(secondary, .2f)), 20.f, ty - 4.f, innerW - 24.f, 1.f);
                if (sum.showRate) {
                    line(body, r, sum.charging ? "充电功率" : "放电功率", 20.f, ty + 8.f, 120.f, 10.f,
                         FontWeight::Normal, true);
                    auto *v = label(body, sum.rateText, 10.f, inkColor, FontWeight::Normal);
                    v->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                    v->measure(r);
                    v->setPosition(round(w - 20.f - v->width()), round(ty + 8.f - v->height() / 2.f));
                    ty += 18.f;
                }
                if (sum.showTime) {
                    line(body, r, sum.charging ? "预计充满" : "预计剩余", 20.f, ty + 8.f, 120.f, 10.f,
                         FontWeight::Normal, true);
                    auto *v = label(body, sum.timeText, 10.f, inkColor, FontWeight::Normal);
                    v->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                    v->measure(r);
                    v->setPosition(round(w - 20.f - v->width()), round(ty + 8.f - v->height() / 2.f));
                }
            }
        }
        y += cardH + 8.f;

        // Shared power mode selector (no duplicate right-side active profile label).
        line(body, r, "电源模式", 12.f, y + 11.f, innerW - 8.f, 12.f, FontWeight::Bold);
        y += 26.f;
        {
            auto seg = ui_controls::buildSegmentedMode(body, r, 8.f, y, innerW, power_policy::kPowerModeOptions,
                                                       flyoutProfileSlide.current, look, profileEditable, true);
            if (profileEditable) {
                for (int i = 0; i < 3; ++i) {
                    const auto &it = seg.items[size_t(i)];
                    action(body, {it.x, it.y, it.w, it.h},
                           {Action::PowerProfileSet, i, Audio::Output, 0, power_policy::kPowerModeOptions[size_t(i)].first},
                           it.radius, it.hoverColor);
                }
            }
            y += seg.height + 8.f;
        }

        // Shared UI energy-saving disclosure ("界面节能"), strictly separate from appearance.reducedMotionMode.
        {
            actionRow(body, r, 8.f, y, innerW, "界面节能", "power.svg", {Action::EnergyFold}, false, true, openFrac);
            y += discHdrH;
            if (energyDrawerH > 0.5f) {
                auto *clip = child<Node>(body);
                place(*clip, 8.f, y, innerW, energyDrawerH);
                clip->setClipChildren(true);
                const float savedOx = originX, savedOy = originY;
                originX = savedOx + 8.f;
                originY = savedOy + y;
                const size_t first = regions.size();
                float dy = 6.f;
                auto seg = ui_controls::buildSegmentedMode(*clip, r, 0.f, dy, innerW, power_policy::kEnergyModeOptions,
                                                           flyoutEnergyModeSlide.current, look, energyEditable, true);
                if (energyEditable) {
                    for (int i = 0; i < 3; ++i) {
                        const auto &it = seg.items[size_t(i)];
                        action(*clip, {it.x, it.y, it.w, it.h},
                               {Action::EnergyModeSet, i, Audio::Output, 0,
                                power_policy::kEnergyModeOptions[size_t(i)].first},
                               it.radius, it.hoverColor);
                    }
                }
                dy += seg.height + 6.f;
                const std::array<bool, 3> vals{cfg.energyMotion, cfg.energyGlow, cfg.energySpectrum};
                auto chk =
                    ui_controls::buildEnergyChecklistCard(*clip, r, 0.f, dy, innerW, vals, look, energyEditable, true);
                if (energyEditable) {
                    for (int i = 0; i < 3; ++i) {
                        const auto [ry, rh] = chk.rowSpans[size_t(i)];
                        action(*clip, {0.f, ry, innerW, rh},
                               {Action::EnergyOptionToggle, i, Audio::Output, 0,
                                power_policy::kEnergySubOptions[size_t(i)].first},
                               chk.radius);
                    }
                }
                // Only exposed drawer rows may intercept clicks; collapse hides hits immediately.
                const float edge = originY + energyDrawerH;
                for (size_t i = first; i < regions.size(); ++i) {
                    auto &rect = regions[i].rect;
                    rect.h = flyoutEnergySlide.to > 0.f ? clamp(edge - rect.y, 0.f, rect.h) : 0.f;
                }
                originX = savedOx;
                originY = savedOy;
                y += energyDrawerH;
            }
            y += 8.f;
        }

        if (!flyoutPowerError.empty()) {
            auto *el = label(body, flyoutPowerError, 11.f, look.error, FontWeight::Normal);
            el->setMaxWidth(innerW - 8.f);
            alignText(r, *el, 12.f, y + 8.f);
            y += errH;
        }

        toggleRow(body, r, 8.f, y, innerW, lid.title, lid.active, {Action::LidToggle}, lidEditable, lid.subtitle);
    }
    void networkPanel(Renderer &r) {
        const auto &n = host.devices.network;
        const bool wired = n.known ? n.ethernetConnected : host.status.network == "ethernet";
        const bool hasWired = n.known ? (n.ethernetAvailable || n.ethernetConnected) : wired;
        const bool wifiOn = n.known ? n.wifiEnabled : host.status.network == "wifi";
        const bool wifiUp = n.known ? n.wifiConnected : host.status.network == "wifi";
        const bool showLink = wired || wifiUp || !n.ip.empty();
        if (!hasWired)
            netTab = 0;
        const float w = 260.f;
        const float innerW = w - 16.f;
        const float linkH = showLink ? 52.f : 0.f;
        const float tabH = hasWired ? 30.f : 0.f;
        const float pinnedTop = 8.f + (showLink ? linkH + 8.f : 0.f) + (hasWired ? tabH + 8.f : 0.f);
        float pageLen = 0.f;
        if (netTab == 1 && hasWired) {
            pageLen = 68.f + 8.f;
        } else {
            const size_t listCount = wifiOn ? n.networks.size() : 0;
            const float promptH = !wifiPromptSsid.empty() ? 56.f : 0.f;
            const float listH = wifiOn ? (listCount ? float(listCount) * 42.f - 6.f : 28.f) : 0.f;
            const float scanH = wifiOn ? 40.f : 0.f;
            pageLen = 44.f + promptH + (wifiOn ? 8.f + listH + 8.f + scanH : 0.f) + 8.f;
        }
        rootPanel(w, min(48.f + pinnedTop + pageLen, 480.f));
        header(r, "网络", wired ? "ethernet" : (wifiOn ? "wifi" : "wifi-off"), w, false, "network");
        float topY = 8.f;
        if (showLink) {
            place(*box(*bodyLayer, look.face, 6.f), 8.f, topY, innerW, linkH);
            string linkTitle = wired          ? (n.ethernetName.empty() ? "有线已连接" : n.ethernetName)
                               : n.connecting ? ("正在连接 " + n.connectingTo)
                                              : (n.activeSsid.empty() ? "Wi-Fi 已连接" : n.activeSsid);
            string linkSub = !n.ip.empty() ? n.ip
                             : wired       ? "以太网链路就绪"
                                           : ("信号 " + to_string(n.signal) + "%");
            if (!n.reason.empty() && !n.connecting)
                linkSub = n.reason;
            line(*bodyLayer, r, linkTitle, 18.f, topY + 17.f, innerW - 20.f, 11.f, FontWeight::Bold);
            auto *subLbl = label(*bodyLayer, linkSub, 10.f, secondary, FontWeight::Normal);
            subLbl->setFontFamily("monospace");
            subLbl->setMaxWidth(innerW - 20.f);
            alignText(r, *subLbl, 18.f, topY + 36.f);
            topY += linkH + 8.f;
        }
        if (hasWired) {
            const vector<TabSpec> netTabs = {
                {"Wi-Fi", wifiOn ? int(n.networks.size()) : 0},
                {"有线", 1},
            };
            segmentedTabs(*bodyLayer, r, 8.f, topY, innerW, netTabs, netTab, Action::NetTab);
        }
        auto &body = pane(*bodyLayer, w, bodyHeight(), pinnedTop, pageLen, 0);
        float y = 0.f;
        if (netTab == 1 && hasWired) {
            place(*box(body, look.face, 6.f), 8.f, y, innerW, 64.f);
            line(body, r, n.ethernetName.empty() ? "以太网" : n.ethernetName, 18.f, y + 20.f, innerW - 56.f, 12.f,
                 FontWeight::Bold);
            line(body, r, wired ? (n.ip.empty() ? "已连接" : n.ip) : "未插入网线", 18.f, y + 42.f, innerW - 24.f, 10.f,
                 FontWeight::Normal, true);
            glyph(body, r, "ethernet", w - 24.f, y + 20.f, 15.f, wired ? accent : secondary);
            return;
        }
        toggleRow(body, r, 8.f, y, innerW, "Wi-Fi", wifiOn, {Action::WifiToggle}, n.wifiAvailable || !n.known);
        y += 52.f;
        if (!wifiPromptSsid.empty()) {
            // Shared password well + compact submit/cancel controls (empty submit disabled).
            place(*box(body, look.face, cardRadius), 8.f, y, innerW, 48.f);
            glyph(body, r, "lock", 22.f, y + 24.f, 14.f, accent);
            ui_controls::buildPasswordWell(body, r, 34.f, y + 7.f, innerW - 104.f, 34.f, wifiPassword,
                                           "输入 " + wifiPromptSsid + " 密码…", true, false, look);
            const bool canSubmit = !wifiPassword.empty();
            auto *subBtn = child<Node>(body);
            place(*subBtn, w - 72.f, y + 8.f, 28.f, 32.f);
            subBtn->setOpacity(canSubmit ? 1.f : kDisabledButtonOpacity);
            if (canSubmit)
                action(body, {w - 72.f, y + 8.f, 28.f, 32.f}, {Action::WifiPasswordSubmit}, 4.f);
            svg(*subBtn, r, "check.svg", 14.f, canSubmit ? accent : secondary)->setPosition(7.f, 9.f);
            action(body, {w - 40.f, y + 8.f, 28.f, 32.f}, {Action::WifiPasswordCancel}, 4.f);
            glyph(body, r, "x", w - 26.f, y + 24.f, 14.f, secondary);
            y += 56.f;
        }
        if (wifiOn) {
            if (n.networks.empty()) {
                alignText(r, *label(body, n.scanning ? "正在扫描…" : "暂无可用无线网络", 11.f, secondary), w / 2.f,
                          y + 14.f, true);
                y += 28.f;
            } else {
                for (const auto &net : n.networks) {
                    const string meta = (n.connecting && n.connectingTo == net.ssid)
                                            ? "连接中…"
                                            : (to_string(net.signal) + "%" + (net.secured && !net.saved ? " · 加密" : ""));
                    selectableRow(body, r, 8.f, y, innerW, net.ssid, meta, net.connected,
                                  {net.connected ? Action::WifiDisconnect : Action::WifiConnect,
                                   (net.secured && !net.saved) ? 1 : 0, Audio::Output, 0, net.ssid});
                    y += 42.f;
                }
                y -= 6.f;
            }
            y += 8.f;
            actionRow(body, r, 8.f, y, innerW, n.scanning ? "正在扫描…" : "扫描网络", "search.svg",
                      {Action::WifiScan}, n.scanning, true);
        }
    }
    void bluetoothPanel(Renderer &r) {
        const auto &bt = host.devices.bluetooth;
        const bool avail = bt.known ? bt.available : host.bluetoothState > 0;
        const bool on = bt.known ? bt.enabled : host.bluetoothState == 2;
        const float w = 260.f;
        const float innerW = w - 16.f;
        vector<const DeviceState::BtDevice *> pairedDevs, nearbyDevs;
        if (avail && on) {
            for (const auto &dev : bt.devices) {
                if (dev.connected || dev.paired)
                    pairedDevs.push_back(&dev);
                else
                    nearbyDevs.push_back(&dev);
            }
        }
        const auto &activeList = btTab == 1 ? nearbyDevs : pairedDevs;
        const float pinnedTop = 8.f + 44.f + (avail && on ? 8.f + 30.f + 8.f : 0.f);
        const float listH = (avail && on) ? (activeList.empty() ? 28.f : float(activeList.size()) * 44.f - 8.f) : 0.f;
        const float pageLen = !avail ? 30.f : (on ? listH + 8.f + 40.f + 8.f : 8.f);
        rootPanel(w, min(48.f + pinnedTop + pageLen, 440.f));
        header(r, "蓝牙", "bluetooth", w, false, "bluetooth");
        toggleRow(*bodyLayer, r, 8.f, 8.f, innerW, "蓝牙", avail && on, {Action::BtToggle}, avail);
        if (avail && on) {
            const vector<TabSpec> btTabs = {
                {"已配对", int(pairedDevs.size())},
                {"附近设备", int(nearbyDevs.size())},
            };
            segmentedTabs(*bodyLayer, r, 8.f, 60.f, innerW, btTabs, btTab, Action::BtTab);
        }
        auto &body = pane(*bodyLayer, w, bodyHeight(), pinnedTop, pageLen, 0);
        float y = 0.f;
        if (!avail) {
            auto *errLbl = label(body, bt.reason.empty() ? "无蓝牙适配器" : bt.reason, 11.f, secondary);
            errLbl->setMaxWidth(innerW - 16.f);
            alignText(r, *errLbl, w / 2.f, y + 14.f, true);
            return;
        }
        if (!on)
            return;
        if (activeList.empty()) {
            alignText(r, *label(body, bt.scanning ? "正在扫描…" : (btTab == 1 ? "暂无附近设备" : "暂无已配对设备"),
                                11.f, secondary),
                      w / 2.f, y + 14.f, true);
            y += 28.f;
        } else {
            for (const auto *dev : activeList) {
                string meta = dev->busy ? "处理中" : dev->battery >= 0 ? percent(dev->battery) : dev->paired ? "已配对" : "";
                selectableRow(body, r, 8.f, y, innerW, dev->name.empty() ? dev->address : dev->name, meta,
                              dev->connected, {Action::BtDevice, 0, Audio::Output, 0, dev->address});
                y += 44.f;
            }
            y -= 8.f;
        }
        y += 8.f;
        actionRow(body, r, 8.f, y, innerW, bt.scanning ? "正在扫描…" : "扫描附近设备", "search.svg",
                  {Action::BtScan}, bt.scanning, true);
    }
    void clearCtxHandles() {
        ctxHeaderNode = ctxPageClip = nullptr;
        ctxPageNodes.clear();
        ctxPageHeights.clear();
        ctxSettingsLive.clear();
        ctxOutFlashes.clear();
    }
    void resetCtxMenuState() {
        ctxPage.clear();
        ctxOutgoingPage.clear();
        ctxSlide.jump(1.f);
        ctxSlideSign = 1.f;
        ctxFromH = ctxTargetH = 0.f;
        ctxSwapActive = false;
        ctxChoiceOpen.clear();
        clearCtxHandles();
    }
    void beginCtxPageSwap(const string &next, float sign) {
        if (next == ctxPage && ctxOutgoingPage.empty())
            return;
        auto itCur = ctxPageHeights.find(ctxPage);
        ctxFromH = itCur != ctxPageHeights.end() ? itCur->second : ctxTargetH;
        ctxSlideSign = sign < 0.f ? -1.f : 1.f;
        if (reduce) {
            ctxSwapActive = false;
            ctxOutgoingPage.clear();
            ctxPage = next;
            ctxSlide.jump(1.f);
            refresh();
            return;
        }
        ctxSwapActive = true;
        ctxSlide.jump(0.f);
        ctxSlide.target(1.f);
        ctxOutgoingPage = ctxPage;
        ctxPage = next;
        refresh();
    }
    float ctxHeaderWeight() const {
        if (!ctxSwapActive)
            return ctxPage.empty() ? 0.f : 1.f;
        if (ctxOutgoingPage.empty())
            return ctxPage.empty() ? 0.f : ctxSlide.current;
        if (ctxPage.empty())
            return 1.f - ctxSlide.current;
        return 1.f;
    }
    void ctxHeaderIcon(Renderer &r, string title, string_view iconSpec, float w) {
        auto *hl = child<Node>(*face);
        hl->setZIndex(2);
        headerBaseY = bottom() ? max(0.f, mainRect.h - 48.f) : 0.f;
        place(*hl, 0.f, headerBaseY, w, 48.f);
        headerLayer = hl;
        hasHeaderLayer = true;
        place(*box(*hl, look.railInk), 0.f, 0.f, w, 48.f);
        drawIconSpec(*hl, r, iconSpec, 20.f, 24.f, 16.f, inkColor);
        line(*hl, r, title, 36.f, 24.f, w - 88.f, 13.f, FontWeight::Bold);
        const float savedOriginY = originY;
        originY = mainRect.y + headerBaseY;
        action(*hl, {w - 40.f, 8.f, 32.f, 32.f}, {Action::Dismiss}, 0.f);
        glyph(*hl, r, "x", w - 24.f, 24.f, 14.f, secondary);
        originY = savedOriginY;
    }
    static string ctxPageTitle(string_view page) {
        if (page == "move") return "移动小组件";
        if (page == "add-widget") return "添加小组件";
        if (page == "widget-settings") return "小组件设置";
        return {};
    }
    void syncContextSettingsInPlace() {
        if (owner.type != Control::Context || ctxPage != "widget-settings" || ctxSettingsLive.empty()) {
            refresh();
            return;
        }
        auto &r = renderTarget().renderer();
        for (auto &live : ctxSettingsLive) {
            const auto v = readWidgetSettingValue(owner.key, owner.instanceKey, live.spec.settingKey);
            if (live.spec.kind == WidgetControlSpec::Kind::Toggle) {
                const bool nextVal = v.is_boolean() ? v.get<bool>() : live.spec.defaultBool;
                live.toggleVal = nextVal;
                live.isDefault = (nextVal == live.spec.defaultBool);
                if (live.toggleSw.track) {
                    ui_controls::syncSwitch(live.toggleSw, live.toggleX, live.toggleY, nextVal, look);
                    for (auto &reg : regions)
                        if (reg.action.type == Action::CtxSettingToggle && reg.action.key == live.spec.settingKey)
                            reg.toggleChecked = nextVal;
                }
            } else if (live.spec.kind == WidgetControlSpec::Kind::Slider) {
                const int nextVal = clamp(v.is_number() ? int(lround(v.get<double>())) : live.spec.defaultInt,
                                          live.spec.from, live.spec.to);
                const bool changed = nextVal != live.sliderVal;
                live.sliderVal = nextVal;
                live.isDefault = (nextVal == live.spec.defaultInt);
                constexpr float rangePad = 8.f;
                const float usable = max(0.f, live.sliderTrackW - 2.f * rangePad);
                const float frac = live.spec.to > live.spec.from
                                       ? float(nextVal - live.spec.from) / float(live.spec.to - live.spec.from)
                                       : 0.f;
                const float fillW = rangePad + clamp(frac, 0.f, 1.f) * usable;
                if (live.sliderFill)
                    live.sliderFill->setSize(fillW, 30.f);
                if (live.sliderThumb)
                    live.sliderThumb->setPosition(clamp(fillW - 5.f, 0.f, max(0.f, live.sliderTrackW - 10.f)), 0.f);
                if (live.sliderLbl) {
                    live.sliderLbl->setText(to_string(nextVal) + string(live.spec.suffix));
                    live.sliderLbl->measure(r);
                }
                if (changed && !reduce && live.sliderTrack) {
                    live.sliderTick.value = nextVal;
                    live.sliderTick.start = micros();
                }
            } else if (live.spec.kind == WidgetControlSpec::Kind::Swatch) {
                const string nextStr = v.is_string() ? v.get<string>() : string(live.spec.defaultStr);
                int idx = 0;
                for (size_t i = 0; i < live.spec.options.size(); ++i)
                    if (live.spec.options[i].value == nextStr)
                        idx = int(i);
                const bool changed = idx != live.swatchIdx;
                live.swatchVal = nextStr;
                live.swatchIdx = idx;
                live.isDefault = (nextStr == live.spec.defaultStr);
                const float targetX = float(idx) * (22.f + 6.f);
                if (reduce)
                    live.swatchT.jump(targetX);
                else
                    live.swatchT.target(targetX);
                if (changed && !reduce) {
                    live.swatchFlashStart = micros();
                    live.swatchFlashIdx = idx;
                }
            } else if (live.spec.kind == WidgetControlSpec::Kind::Choice) {
                const string nextStr = v.is_string() ? v.get<string>() : string(live.spec.defaultStr);
                live.choiceVal = nextStr;
                live.isDefault = (nextStr == live.spec.defaultStr);
                if (live.choiceLbl) {
                    string display = nextStr;
                    for (const auto &opt : live.spec.options)
                        if (opt.value == nextStr)
                            display = string(opt.label);
                    live.choiceLbl->setText(display);
                    live.choiceLbl->measure(r);
                }
            }
            live.revertT.target((!live.isDefault) ? 1.f : 0.f);
            if (live.revertNode)
                live.revertNode->setVisible(!live.isDefault || live.revertT.current > 0.01f);
        }
        requestUpdate();
    }
    void contextPanel(Renderer &r) {
        const string targetKey = owner.instanceKey.empty() ? owner.key : owner.instanceKey;
        if (targetKey != ctxTargetKey) {
            ctxTargetKey = targetKey;
            resetCtxMenuState();
        }
        const bool hasWidget = !owner.instanceKey.empty() && !owner.key.empty();
        const bool hasSettings = hasWidget && hasWidgetSettings(owner.key);
        const bool inlineSettings = hasWidget && hasInlineWidgetControls(owner.key);
        const bool layoutMode = host.isLayoutMode ? host.isLayoutMode() : false;
        const auto *def = hasWidget ? widgetDefinition(owner.key) : nullptr;
        const auto &catalog = catalogWidgets();
        constexpr float w = 260.f;
        constexpr float pad = 8.f;
        constexpr float contentW = w - 2.f * pad; // 244
        constexpr float rowH = 32.f;
        constexpr float blockGap = 6.f;
        constexpr float cardR = 6.f;

        struct MenuRow {
            string id, text, icon, trailing;
            int block = 0;
            bool enabled = true;
            bool danger = false;
            Action act{Action::Dismiss};
        };
        vector<MenuRow> rootRows;
        rootRows.push_back({"layout", "布局模式", "lazer:layout.svg", layoutMode ? "开" : "关", 0, true, false,
                            {Action::ContextAction, owner.section, Audio::Output, uint32_t(max(0, owner.index)),
                             "layout-mode"}});
        if (hasWidget) {
            rootRows.push_back({"move", "移动小组件", "lazer:widget-move.svg", "chevron", 0, true, false,
                                {Action::CtxPage, 1, Audio::Output, 0, "move"}});
            Action settingsAct = inlineSettings
                                     ? Action{Action::CtxPage, 1, Audio::Output, 0, "widget-settings"}
                                     : Action{Action::ContextAction, owner.section, Audio::Output,
                                              uint32_t(max(0, owner.index)), "open-settings"};
            rootRows.push_back({"settings", "小组件设置", "lazer:settings.svg", "chevron", 1, hasSettings, false,
                                std::move(settingsAct)});
        }
        rootRows.push_back({"add", "添加小组件", "lazer:widget-add.svg", "chevron", 1, true, false,
                            {Action::CtxPage, 1, Audio::Output, 0, "add-widget"}});
        if (hasWidget) {
            rootRows.push_back({"remove", "移除小组件", "lazer:widget-remove.svg", "", 1, true, true,
                                {Action::ContextAction, owner.section, Audio::Output, uint32_t(max(0, owner.index)),
                                 "remove"}});
        }
        rootRows.push_back({"shell", "桌面设置", "lazer:desktop.svg", "", 2, true, false,
                            {Action::ContextAction, owner.section, Audio::Output, uint32_t(max(0, owner.index)),
                             "shell-settings"}});
        rootRows.push_back({"wallpaper", "壁纸切换", "lazer:wallpaper.svg", "", 2, true, false,
                            {Action::ContextAction, owner.section, Audio::Output, uint32_t(max(0, owner.index)),
                             "wallpaper-switcher"}});
        rootRows.push_back({"system", "系统管理", "lazer:control-center.svg", "", 2, true, false,
                            {Action::ContextAction, owner.section, Audio::Output, uint32_t(max(0, owner.index)),
                             "system-control"}});

        int secIdx = owner.section, slotIdx = owner.index;
        if (hasWidget && !host.config.managed) {
            int foundIdx = -1;
            const int foundSec = ctxSectionIndexFromKey(host.config, owner.instanceKey, foundIdx);
            if (foundSec >= 0) {
                secIdx = foundSec;
                slotIdx = foundIdx;
            }
        }
        const bool canLeft = hasWidget && slotIdx > 0;
        const bool canRight = hasWidget && secIdx >= 0 && secIdx < 3 &&
                              size_t(slotIdx + 1) < host.config.sections[size_t(secIdx)].size();
        vector<MenuRow> moveRows = {
            {"left", "左移", "lazer:chevron-left.svg", "", 0, canLeft, false,
             {Action::ContextAction, secIdx, Audio::Output, uint32_t(max(0, slotIdx)), "move-left"}},
            {"right", "右移", "lazer:chevron-right.svg", "", 0, canRight, false,
             {Action::ContextAction, secIdx, Audio::Output, uint32_t(max(0, slotIdx)), "move-right"}},
            {"section", "移到分区", "lazer:sidebar-return.svg", "", 0, hasWidget, false,
             {Action::ContextAction, secIdx, Audio::Output, uint32_t(max(0, slotIdx)), "move-section"}},
        };

        auto measureBlocksH = [&](const vector<MenuRow> &rows) {
            float total = 0.f;
            int prev = -1;
            for (const auto &row : rows) {
                if (prev >= 0 && row.block != prev)
                    total += blockGap;
                total += rowH;
                prev = row.block;
            }
            return total;
        };
        const float rootH = measureBlocksH(rootRows);
        const float moveH = measureBlocksH(moveRows);
        const int catRows = int((catalog.size() + 1) / 2);
        const float addH = 4.f + float(catRows) * 34.f + float(max(0, catRows - 1)) * 2.f;

        float settingsH = 32.f;
        if (def && !def->controls.empty()) {
            settingsH = 0.f;
            for (size_t i = 0; i < def->controls.size(); ++i) {
                const auto &c = def->controls[i];
                if (i > 0)
                    settingsH += 8.f;
                if (c.kind == WidgetControlSpec::Kind::Toggle)
                    settingsH += 44.f;
                else if (c.kind == WidgetControlSpec::Kind::Slider)
                    settingsH += 52.f;
                else if (c.kind == WidgetControlSpec::Kind::Swatch)
                    settingsH += 68.f;
                else if (c.kind == WidgetControlSpec::Kind::Choice) {
                    const bool open = ctxChoiceOpen[string(c.settingKey)];
                    settingsH += 52.f + (open ? 5.f + min(200.f, float(c.options.size()) * 30.f + 18.f) + 9.f : 0.f);
                }
            }
        }
        clearCtxHandles();
        ctxPageHeights[""] = rootH;
        ctxPageHeights["move"] = moveH;
        ctxPageHeights["add-widget"] = addH;
        ctxPageHeights["widget-settings"] = settingsH;

        ctxTargetH = ctxPageHeights[ctxPage];
        const float hw = ctxHeaderWeight();
        const float headerH = 32.f * hw;
        const float headerGap = 6.f * hw;
        const float clipH = ctxSwapActive ? lerp(ctxFromH, ctxTargetH, ctxSlide.current) : ctxTargetH;
        const float totalBodyH = pad * 2.f + headerH + headerGap + clipH;

        rootPanel(w, 48.f + totalBodyH);
        const string titleText = hasWidget ? string(widgetDisplayTitle(owner.key)) : "顶部栏";
        const string_view titleIcon = hasWidget ? widgetIconSpec(owner.key) : "lazer:settings.svg";
        ctxHeaderIcon(r, titleText, titleIcon, w);

        auto *body = bodyLayer;
        // Local origin inside bodyLayer (pad=8).
        const float baseOx = originX, baseOy = originY;
        const bool regEnabled = !ctxSwapActive;

        // Subpage header (back arrow + title). Slides with the page clock.
        ctxHeaderNode = child<Node>(*body);
        place(*ctxHeaderNode, pad, pad, contentW, max(1.f, headerH));
        ctxHeaderNode->setVisible(headerH > 0.5f);
        ctxHeaderNode->setClipChildren(true);
        place(*box(*ctxHeaderNode, look.face, cardR), 0.f, 0.f, contentW, 32.f);
        if (regEnabled && !ctxPage.empty()) {
            originX = baseOx + pad;
            originY = baseOy + pad;
            action(*ctxHeaderNode, {0.f, 0.f, 32.f, 32.f}, {Action::CtxPage, -1, Audio::Output, 0, ""}, cardR);
        } else if (ctxSwapActive && !reduce && flash && flash->type == Action::CtxPage && flash->id < 0 &&
                   elapsed(flashStart) < clickFlashDuration) {
            OutFlash of;
            of.pulse.mount(*ctxHeaderNode, look, cardR);
            of.w = 32.f;
            of.h = 32.f;
            ctxOutFlashes.push_back(of);
        }
        drawIconSpec(*ctxHeaderNode, r, "lazer:chevron-left.svg", 16.f, 16.f, 16.f, inkColor);
        const string subTitle = ctxPageTitle(!ctxPage.empty() ? ctxPage : ctxOutgoingPage);
        line(*ctxHeaderNode, r, subTitle, 36.f, 16.f, contentW - 46.f, 13.f, FontWeight::Bold);

        // Clip viewport for stacked pages only during slide transitions so rest-state outer glows stay unclipped.
        const float clipTop = pad + headerH + headerGap;
        ctxPageClip = child<Node>(*body);
        place(*ctxPageClip, pad, clipTop, contentW, max(1.f, clipH));
        ctxPageClip->setClipChildren(ctxSwapActive);

        auto buildMenuPage = [&](const string &pageName, const vector<MenuRow> &rows, float pageH) {
            const bool isIn = (ctxPage == pageName);
            const bool isOut = ctxSwapActive && (ctxOutgoingPage == pageName);
            if (!isIn && !isOut)
                return;
            auto *pg = child<Node>(*ctxPageClip);
            place(*pg, 0.f, 0.f, contentW, pageH);
            ctxPageNodes[pageName] = pg;
            float y = 0.f;
            size_t start = 0;
            while (start < rows.size()) {
                size_t end = start + 1;
                while (end < rows.size() && rows[end].block == rows[start].block)
                    ++end;
                const float bh = float(end - start) * rowH;
                place(*box(*pg, look.face, cardR), 0.f, y, contentW, bh);
                for (size_t i = start; i < end; ++i) {
                    const auto &row = rows[i];
                    const float ry = y + float(i - start) * rowH;
                    auto *rn = child<Node>(*pg);
                    place(*rn, 0.f, ry, contentW, rowH);
                    rn->setOpacity(row.enabled ? 1.f : 0.42f);
                    if (isIn && regEnabled && row.enabled) {
                        originX = baseOx + pad;
                        originY = baseOy + clipTop + ry;
                        action(*rn, {0.f, 0.f, contentW, rowH}, row.act, cardR);
                    } else if (isOut && !reduce && flash == row.act && elapsed(flashStart) < clickFlashDuration) {
                        OutFlash of;
                        of.pulse.mount(*rn, look, cardR);
                        of.w = contentW;
                        of.h = rowH;
                        ctxOutFlashes.push_back(of);
                    }
                    const Color iconCol = row.danger ? look.error : secondary;
                    drawIconSpec(*rn, r, row.icon, 18.f, rowH * 0.5f, 16.f, iconCol);
                    const float trailReserve = row.trailing.empty() ? 10.f : 34.f;
                    line(*rn, r, row.text, 36.f, rowH * 0.5f, contentW - 36.f - trailReserve, 13.f,
                         FontWeight::Normal, !row.enabled);
                    if (row.trailing == "chevron") {
                        drawIconSpec(*rn, r, "lazer:chevron-right.svg", contentW - 15.f, rowH * 0.5f, 14.f, secondary);
                    } else if (!row.trailing.empty()) {
                        auto *tl = label(*rn, row.trailing, 11.f, secondary, FontWeight::Normal);
                        tl->measure(r);
                        tl->setPosition(round(contentW - 8.f - tl->width()), round(rowH * 0.5f - tl->height() * 0.5f));
                    }
                }
                y += bh + blockGap;
                start = end;
            }
        };

        buildMenuPage("", rootRows, rootH);
        buildMenuPage("move", moveRows, moveH);

        // Add-widget 2-column compact catalog grid.
        if (ctxPage == "add-widget" || (ctxSwapActive && ctxOutgoingPage == "add-widget")) {
            const bool isIn = (ctxPage == "add-widget");
            auto *pg = child<Node>(*ctxPageClip);
            place(*pg, 0.f, 0.f, contentW, addH);
            ctxPageNodes["add-widget"] = pg;
            place(*box(*pg, look.face, cardR), 0.f, 0.f, contentW, addH);
            const float cellW = floor((contentW - 4.f - 2.f) / 2.f);
            for (size_t i = 0; i < catalog.size(); ++i) {
                const auto &cw = catalog[i];
                const int col = int(i % 2), row = int(i / 2);
                const float cx = 2.f + float(col) * (cellW + 2.f);
                const float cy = 2.f + float(row) * 36.f;
                auto *cell = child<Node>(*pg);
                place(*cell, cx, cy, cellW, 34.f);
                if (isIn && regEnabled) {
                    originX = baseOx + pad + cx;
                    originY = baseOy + clipTop + cy;
                    action(*cell, {0.f, 0.f, cellW, 34.f},
                           {Action::CtxAddWidget, max(0, owner.section), Audio::Output, 0, string(cw.id)}, 5.f);
                }
                drawIconSpec(*cell, r, cw.icon, 15.f, 17.f, 14.f, secondary);
                line(*cell, r, cw.label, 30.f, 17.f, cellW - 36.f, 12.f, FontWeight::Normal);
            }
        }

        // Inline widget-settings page (LazerSettingsRow geometry + crescent revert button).
        if (ctxPage == "widget-settings" || (ctxSwapActive && ctxOutgoingPage == "widget-settings")) {
            const bool isIn = (ctxPage == "widget-settings");
            auto *pg = child<Node>(*ctxPageClip);
            place(*pg, 0.f, 0.f, contentW, settingsH);
            ctxPageNodes["widget-settings"] = pg;
            if (!def || def->controls.empty()) {
                alignText(r, *label(*pg, "这个小组件没有可调选项", 11.f, secondary), contentW * 0.5f, 16.f, true);
            } else {
                float y = 0.f;
                constexpr float revertW = 28.f;
                constexpr float revertVisW = revertW + cardR; // 34
                constexpr float bodyW = contentW - revertW;   // 216
                constexpr float innerPad = 12.f;
                constexpr float innerW = bodyW - innerPad * 2.f; // 192
                for (size_t i = 0; i < def->controls.size(); ++i) {
                    if (i > 0)
                        y += 8.f;
                    const auto &spec = def->controls[i];
                    const auto liveVal = readWidgetSettingValue(owner.key, owner.instanceKey, spec.settingKey);
                    float mainH = 44.f;
                    float totalH = 44.f;
                    if (spec.kind == WidgetControlSpec::Kind::Slider) {
                        mainH = totalH = 52.f;
                    } else if (spec.kind == WidgetControlSpec::Kind::Swatch) {
                        mainH = totalH = 68.f;
                    } else if (spec.kind == WidgetControlSpec::Kind::Choice) {
                        mainH = 52.f;
                        const bool open = ctxChoiceOpen[string(spec.settingKey)];
                        totalH = mainH + (open ? 5.f + min(200.f, float(spec.options.size()) * 30.f + 18.f) + 9.f : 0.f);
                    }
                    CtxSettingLive live;
                    live.spec = spec;
                    live.y = y;
                    live.bodyH = mainH;
                    live.rowW = contentW;
                    // Crescent revert button (z=0 beneath cardSurface at z=1).
                    auto *rowRoot = child<Node>(*pg);
                    place(*rowRoot, 0.f, y, contentW, totalH);
                    auto *revNode = child<Node>(*rowRoot);
                    revNode->setZIndex(0);
                    revNode->setClipChildren(false);
                    auto *revBg = box(*revNode, ctxResetSurface(look, false), 0.f);
                    revBg->setRadii({0.f, cardR, cardR, 0.f});
                    place(*revBg, 0.f, 0.f, revertVisW, mainH);
                    auto *revIcon = svg(*revNode, r, "undo.svg", 14.f, secondary);
                    revIcon->setPosition(round(cardR + 7.f), round((mainH - 14.f) * 0.5f));
                    live.revertNode = revNode;
                    live.revertBg = revBg;
                    live.revertIcon = revIcon;

                    // Card surface (z=1).
                    auto *cardNode = child<Node>(*rowRoot);
                    cardNode->setZIndex(1);
                    place(*cardNode, 0.f, 0.f, bodyW, mainH);
                    auto *cardBg = box(*cardNode, look.face, cardR);
                    place(*cardBg, 0.f, 0.f, bodyW, mainH);
                    live.cardBg = cardBg;

                    if (spec.kind == WidgetControlSpec::Kind::Toggle) {
                        const bool val = liveVal.is_boolean() ? liveVal.get<bool>() : spec.defaultBool;
                        live.toggleVal = val;
                        live.isDefault = (val == spec.defaultBool);
                        const float swX = bodyW - innerPad - ui_controls::kSwitchTrackW;
                        const float swY = 12.f;
                        auto sw = ui_controls::mountSwitch(*cardNode, swX, swY, val, look);
                        line(*cardNode, r, spec.label, innerPad, 22.f, bodyW - innerPad * 2.f - 54.f, 13.f);
                        live.toggleSw = sw;
                        live.toggleX = swX;
                        live.toggleY = swY;
                        if (isIn && regEnabled) {
                            originX = baseOx + pad;
                            originY = baseOy + clipTop + y;
                            action(*cardNode, {0.f, 0.f, bodyW, mainH},
                                   {Action::CtxSettingToggle, 0, Audio::Output, 0, string(spec.settingKey)}, cardR);
                            regions.back().toggleSw = sw;
                            regions.back().toggleX = swX;
                            regions.back().toggleY = swY;
                            regions.back().toggleChecked = val;
                        }
                    } else if (spec.kind == WidgetControlSpec::Kind::Slider) {
                        const int val = clamp(liveVal.is_number() ? int(lround(liveVal.get<double>())) : spec.defaultInt,
                                              spec.from, spec.to);
                        live.sliderVal = val;
                        live.isDefault = (val == spec.defaultInt);
                        const float trackW = min(240.f, floor(innerW * 0.55f));
                        const float labelMaxW = max(1.f, innerW - trackW - 8.f);
                        auto *lbl = label(*cardNode, spec.label, 11.f, look.inactive, FontWeight::Normal);
                        lbl->setMaxWidth(labelMaxW);
                        alignText(r, *lbl, innerPad, 17.f);
                        auto *valLbl = label(*cardNode, to_string(val) + string(spec.suffix), 14.f, inkColor,
                                             FontWeight::SemiBold);
                        valLbl->setMaxWidth(labelMaxW);
                        alignText(r, *valLbl, innerPad, 35.f);
                        const float tx = bodyW - innerPad - trackW;
                        const float ty = 11.f;
                        auto *track = child<Node>(*cardNode);
                        place(*track, tx, ty, trackW, 30.f);
                        track->setTransformOrigin(trackW * 0.5f, 15.f);
                        place(*box(*track, look.track, 4.f), 0.f, 0.f, trackW, 30.f);
                        constexpr float rangePad = 8.f;
                        const float usable = max(0.f, trackW - 2.f * rangePad);
                        const float frac = spec.to > spec.from
                                               ? float(val - spec.from) / float(spec.to - spec.from)
                                               : 0.f;
                        const float fillW = rangePad + clamp(frac, 0.f, 1.f) * usable;
                        auto *fill = box(*track, accent, 4.f);
                        place(*fill, 0.f, 0.f, fillW, 30.f);
                        auto *thumb = box(*track, look.sliderThumb, 5.f);
                        place(*thumb, clamp(fillW - 5.f, 0.f, max(0.f, trackW - 10.f)), 0.f, 10.f, 30.f);
                        live.sliderTrack = track;
                        live.sliderFill = fill;
                        live.sliderThumb = thumb;
                        live.sliderLbl = valLbl;
                        live.sliderTrackW = trackW;
                        live.sliderTick = {track, fill, val};
                        if (isIn && regEnabled) {
                            originX = baseOx + pad;
                            originY = baseOy + clipTop + y;
                            action(*cardNode, {tx, ty, trackW, 30.f},
                                   {Action::CtxSettingSlider, spec.from, Audio::Output, uint32_t(spec.to),
                                    string(spec.settingKey)},
                                   4.f);
                        }
                    } else if (spec.kind == WidgetControlSpec::Kind::Swatch) {
                        const string cur = liveVal.is_string() ? liveVal.get<string>() : string(spec.defaultStr);
                        int curIdx = 0;
                        for (size_t oi = 0; oi < spec.options.size(); ++oi)
                            if (spec.options[oi].value == cur)
                                curIdx = int(oi);
                        live.swatchVal = cur;
                        live.swatchIdx = curIdx;
                        live.isDefault = (cur == spec.defaultStr);
                        line(*cardNode, r, spec.label, innerPad, 18.f, innerW, 11.f, FontWeight::Normal, true);
                        const float stripY = 32.f;
                        constexpr float chipSz = 22.f, chipGap = 6.f;
                        for (size_t oi = 0; oi < spec.options.size(); ++oi) {
                            const float cx = innerPad + float(oi) * (chipSz + chipGap);
                            const auto src = dividerSwatchSource(spec.options[oi].value);
                            const bool hollow = (src == "builtin");
                            auto *chip = box(*cardNode, hollow ? transparent : ctxSwatchFill(src, look, secondary), 4.f);
                            chip->setBorder(hollow ? secondary : withAlpha(inkColor, 0.22f), hollow ? 1.5f : 1.f);
                            place(*chip, cx, stripY, chipSz, chipSz);
                            auto *ring = box(*cardNode, transparent, 5.f);
                            ring->setBorder(inkColor, 1.5f);
                            ring->setOpacity(0.f);
                            place(*ring, cx - 2.f, stripY - 2.f, chipSz + 4.f, chipSz + 4.f);
                            live.swatchRings.push_back(ring);
                            if (isIn && regEnabled) {
                                originX = baseOx + pad;
                                originY = baseOy + clipTop + y;
                                action(*cardNode, {cx, stripY, chipSz, chipSz},
                                       {Action::CtxSettingSwatch, int(oi), Audio::Output, 0, string(spec.settingKey)},
                                       4.f);
                            }
                        }
                        auto *ind = box(*cardNode, accent, 1.5f);
                        const float ix = innerPad + float(curIdx) * (chipSz + chipGap);
                        place(*ind, ix, stripY + chipSz + 2.f, chipSz, 3.f);
                        live.swatchIndicator = ind;
                        live.swatchT.jump(float(curIdx) * (chipSz + chipGap));
                    } else if (spec.kind == WidgetControlSpec::Kind::Choice) {
                        const string cur = liveVal.is_string() ? liveVal.get<string>() : string(spec.defaultStr);
                        live.choiceVal = cur;
                        live.isDefault = (cur == spec.defaultStr);
                        const bool open = ctxChoiceOpen[string(spec.settingKey)];
                        string curLabel = cur;
                        for (const auto &opt : spec.options)
                            if (opt.value == cur)
                                curLabel = string(opt.label);
                        if (open)
                            cardBg->setBorder(accent, 2.f);
                        auto *fl = label(*cardNode, spec.label, 11.f, look.inactive, FontWeight::Normal);
                        fl->setMaxWidth(bodyW - innerPad * 2.f - 22.f);
                        alignText(r, *fl, innerPad, 16.f);
                        auto *vl = label(*cardNode, curLabel, 13.f, inkColor, FontWeight::SemiBold);
                        vl->setMaxWidth(bodyW - innerPad * 2.f - 22.f);
                        alignText(r, *vl, innerPad, 35.f);
                        live.choiceLbl = vl;
                        drawIconSpec(*cardNode, r, open ? "lazer:chevron-up.svg" : "lazer:chevron-down.svg",
                                     bodyW - innerPad - 8.f, 26.f, 16.f, look.inactive);
                        if (isIn && regEnabled) {
                            originX = baseOx + pad;
                            originY = baseOy + clipTop + y;
                            action(*cardNode, {0.f, 0.f, bodyW, mainH},
                                   {Action::CtxSettingChoiceHead, 0, Audio::Output, 0, string(spec.settingKey)}, cardR);
                        }
                        if (open) {
                            const float listH = min(200.f, float(spec.options.size()) * 30.f + 18.f);
                            auto *drop = box(*rowRoot, look.railInk, cardR);
                            drop->setBorder(accent, 2.f);
                            drop->setZIndex(2);
                            place(*drop, 0.f, mainH + 5.f, bodyW, listH);
                            for (size_t oi = 0; oi < spec.options.size(); ++oi) {
                                const auto &opt = spec.options[oi];
                                const float oy = 9.f + float(oi) * 30.f;
                                const bool sel = (opt.value == cur);
                                if (sel)
                                    place(*box(*drop, accent, 5.f), 9.f, oy, bodyW - 18.f, 30.f);
                                if (isIn && regEnabled) {
                                    originX = baseOx + pad;
                                    originY = baseOy + clipTop + y + mainH + 5.f;
                                    action(*drop, {9.f, oy, bodyW - 18.f, 30.f},
                                           {Action::CtxSettingChoiceOpt, int(oi), Audio::Output, 0,
                                            string(spec.settingKey)},
                                           5.f);
                                }
                                line(*drop, r, opt.label, 24.f, oy + 15.f, bodyW - 48.f, 13.f,
                                     sel ? FontWeight::SemiBold : FontWeight::Normal);
                            }
                        }
                    }

                    // Initialize revert strip position & register independent reset hit zone.
                    const float revVisX = contentW - revertVisW;
                    const float revHidX = revVisX - revertVisW;
                    live.revertT.jump(live.isDefault ? 0.f : 1.f);
                    place(*revNode, lerp(revHidX, revVisX, live.revertT.current), 0.f, revertVisW, mainH);
                    revNode->setVisible(!live.isDefault);
                    if (isIn && regEnabled) {
                        originX = baseOx + pad;
                        originY = baseOy + clipTop + y;
                        action(*revNode, {bodyW - lerp(revHidX, revVisX, live.revertT.current), 0.f, revertW, mainH},
                               {Action::CtxSettingReset, 0, Audio::Output, 0, string(spec.settingKey)}, cardR);
                        // Actually place the hit rect in pg coordinates directly.
                        regions.back().rect = {baseOx + pad + bodyW, baseOy + clipTop + y, revertW, mainH};
                    }
                    ctxSettingsLive.push_back(std::move(live));
                    y += totalH;
                }
            }
        }
        originX = baseOx;
        originY = baseOy;
        // Position pages & header immediately on frame 0 so there is zero snap.
        const float dist = max(contentW, 260.f);
        const float p = ctxSlide.current;
        if (ctxHeaderNode) {
            float hx = 0.f, hop = ctxPage.empty() ? 0.f : 1.f;
            if (ctxSwapActive) {
                if (ctxPage.empty() && !ctxOutgoingPage.empty()) {
                    hx = -ctxSlideSign * dist * p;
                    hop = 1.f - p;
                } else if (!ctxPage.empty() && ctxOutgoingPage.empty()) {
                    hx = ctxSlideSign * dist * (1.f - p);
                    hop = p;
                } else {
                    hop = 1.f;
                }
            }
            ctxHeaderNode->setPosition(pad + round(hx), pad);
            ctxHeaderNode->setOpacity(hop);
        }
        for (const auto &[pname, pnode] : ctxPageNodes) {
            if (!pnode)
                continue;
            if (pname == ctxPage) {
                pnode->setPosition(round(ctxSwapActive ? ctxSlideSign * dist * (1.f - p) : 0.f), 0.f);
                pnode->setOpacity(ctxSwapActive ? p : 1.f);
            } else if (pname == ctxOutgoingPage) {
                pnode->setPosition(round(-ctxSlideSign * dist * p), 0.f);
                pnode->setOpacity(1.f - p);
            }
        }
    }
    void syncHintHeaderText(Renderer &r, float w, const string &newTitle, const string &newSummary, bool allowFade) {
        if (!headerLayer)
            return;
        const float maxW = max(1.f, w - 48.f);
        const bool hasSummary = !newSummary.empty();
        const float titleY = hasSummary ? 17.f : 24.f;
        const bool shouldFade = allowFade && !reduce && !hintTitleText.empty() && !newTitle.empty() &&
                                newTitle != hintTitleText && hintTitleLbl;
        if (shouldFade) {
            if (!hintOutTitleLbl) {
                hintOutTitleLbl = label(*headerLayer, hintTitleText, 13.f, inkColor, FontWeight::Bold);
                hintOutTitleLbl->setMaxWidth(maxW);
            } else {
                hintOutTitleLbl->setText(hintTitleText);
                hintOutTitleLbl->setMaxWidth(maxW);
                hintOutTitleLbl->setColor(inkColor);
            }
            alignText(r, *hintOutTitleLbl, 36.f, titleY);
            hintOutTitleLbl->setVisible(true);
            hintOutTitleLbl->setOpacity(1.f);
            hintTitleFade.jump(0.f);
            hintTitleFade.target(1.f);
        } else if (hintOutTitleLbl) {
            hintOutTitleLbl->setVisible(false);
            hintTitleFade.jump(1.f);
        }
        if (!hintTitleLbl)
            hintTitleLbl = label(*headerLayer, newTitle, 13.f, inkColor, FontWeight::Bold);
        else
            hintTitleLbl->setText(newTitle);
        hintTitleLbl->setColor(inkColor);
        hintTitleLbl->setMaxWidth(maxW);
        alignText(r, *hintTitleLbl, 36.f, titleY);
        hintTitleLbl->setOpacity(shouldFade ? 0.f : 1.f);

        if (!hintSummaryLbl)
            hintSummaryLbl = label(*headerLayer, newSummary, 10.f, withAlpha(secondary, 0.92f), FontWeight::Normal);
        else
            hintSummaryLbl->setText(newSummary);
        hintSummaryLbl->setColor(withAlpha(secondary, 0.92f));
        hintSummaryLbl->setMaxWidth(maxW);
        hintSummaryLbl->setVisible(hasSummary);
        if (hasSummary)
            alignText(r, *hintSummaryLbl, 36.f, 34.f);

        hintTitleText = newTitle;
        hintSummaryText = newSummary;
    }
    void hintPanel(Renderer &r) {
        if (!hintView) {
            hintView = make_unique<WindowHintView>(host.index, host.config.height, [this](uint64_t id) {
                if (host.onFocusWindow)
                    host.onFocusWindow(id);
            });
            hintView->setHint(host.hint, nullptr, look, reduce);
        } else {
            hintView->setBarHeight(host.config.height);
            hintView->setHint(host.hint, nullptr, look, reduce);
        }
        const float w = hintView->desiredFaceWidth(max(320.f, float(width()) - 16.f));
        const float h = 48.f + hintView->desiredBodyHeight();
        rootPanel(w, h, true);

        // Quick BarPopupIdentity.qml: 48px settingsRail layer, 16x16 keyboard.svg tinted
        // barIcon (inkColor), title (13px Bold) + sequence summary (10px), bindToken flash.
        auto *hl = child<Node>(*face);
        hl->setZIndex(2);
        headerBaseY = bottom() ? max(0.f, mainRect.h - 48.f) : 0.f;
        place(*hl, 0.f, headerBaseY, w, 48.f);
        headerLayer = hl;
        hasHeaderLayer = true;
        place(*box(*hl, look.railInk), 0.f, 0.f, w, 48.f);
        hintRailPulse = {};
        hintRailPulse.mount(*hl, look, 0.f);
        if (host.hint.bindToken > 0 && host.hint.bindToken != hintLastBindToken) {
            hintLastBindToken = host.hint.bindToken;
            hintRailPulse.restart(reduce);
        }
        svg(*hl, r, "keyboard.svg", 16.f, inkColor)->setPosition(12.f, 16.f);
        hintTitleLbl = hintOutTitleLbl = hintSummaryLbl = nullptr;
        const string titleText = host.hint.title.empty() ? "概览" : host.hint.title;
        syncHintHeaderText(r, w, titleText, host.hint.summary, false);

        hintView->mount(*bodyLayer, r, look, w, reduce);
    }
    void notificationCenter(Renderer &r) {
        auto &server = *host.notices;
        if (!pinned || openedAsHover || !host.config.managed) {
            // Quick BarPopupActions.qml notificationsContent: compact DND toggle + Clear action.
            const float w = 260.f;
            const float innerW = w - 16.f;
            rootPanel(w, 48.f + 8.f + 44.f + 8.f + 40.f + 8.f);
            header(r, "通知", "bell", w, false, "notifications");
            toggleRow(*bodyLayer, r, 8.f, 8.f, innerW, "勿扰模式", server.dnd, {Action::Dnd});
            actionButton(*bodyLayer, r, 8.f, 60.f, innerW, "清除通知", "check.svg", {Action::Mark});
            return;
        }
        float total = 12;
        for (auto &n : server.history)
            total += cardHeight(n) + gapBetweenCards;
        rootPanel(424, min(680.f, max(236.f, 94 + total)));
        float w = mainRect.w;
        header(r, "通知中心", "bell", w, false, "notifications");
        auto chip = [&](float x, float length, Action::Type cmd, string_view name, bool active = false) {
            place(*box(*bodyLayer, active ? selectedFill : look.face, 6.f), x, 8.f, length, 32.f);
            action(*bodyLayer, {x, 8.f, length, 32.f}, {cmd}, 6.f);
            alignText(r, *label(*bodyLayer, name, 12.f, active ? accent : inkColor, FontWeight::Bold),
                      x + length / 2.f, 24.f, true);
        };
        float step = (w - 16.f) / 3.f;
        chip(8.f, step - 4.f, Action::Dnd, server.dnd ? "勿扰已开启" : "勿扰模式", server.dnd);
        chip(8.f + step, step - 4.f, Action::Mark, "全部已读");
        chip(8.f + step * 2.f, step - 4.f, Action::Clear, "清空通知");
        auto &area = pane(*bodyLayer, w, bodyHeight(), 46.f, total, 0);
        if (server.history.empty()) {
            glyph(area, r, "bell", w / 2, 40, 28, secondary);
            alignText(r, *label(area, server.connected ? "暂无通知" : "通知服务不可用", 14, secondary), w / 2, 80,
                      true);
        }
        float y = 4;
        for (bool pinned : {true, false})
            for (auto &n : server.history) {
                if (n.sticky != pinned)
                    continue;
                float h = cardHeight(n);
                // Only construct visible cards. Scrolling a 120-entry history
                // must not upload every notification image on every frame.
                if (y + h >= scroll[0].current && y < scroll[0].current + bodyHeight() - 46.f) {
                    auto cardNode = child<Node>(area);
                    place(*cardNode, 8, y, w - 16, h);
                    renderCard(*cardNode, r, host.index, n, w - 16, look, [&](CardHit a) {
                        action(area, {8 + a.x, y + a.y, a.w, a.h},
                               {Action::Notice, int(a.kind), Audio::Output, n.id, a.key});
                    });
                    if (n.unread)
                        place(*box(area, accent, 4), 40, y + 6, 8, 8);
                }
                y += h + gapBetweenCards;
            }
    }
    static constexpr float gapBetweenCards = 6;
    void music(Renderer &r) {
        auto p = host.player();
        const auto view = host.mediaView();
        const bool has = view.has;
        const bool playing = view.playing;
        const string &title = view.title;
        const string &artist = view.artist;
        const string &art = view.art;
        const string &identity = view.identity;
        const bool hasLyric = view.hasLyric;
        const size_t rows = p && host.media->players.size() > 1 ? host.media->players.size() : 0;
        const bool spectrumBand =
            has && host.spectrum && host.config.showAudioSpectrum && !host.suppressSpectrum;
        const float sourcesH = rows ? float(rows) * 28.f + 4.f : 0.f;
        const float cardInnerH = has ? (180.f + sourcesH) : 72.f;
        const float length = 16.f + cardInnerH;
        const float w = hasLyric ? 480.f : 420.f;
        const float inW = w - 32.f;
        rootPanel(w, min(558.f, 48.f + length));
        header(r, "媒体", "music", w);
        auto &area = pane(*bodyLayer, w, bodyHeight(), 0.f, length, 0);
        // Quick BarPopupActions.qml mediaCard: single 6px card inside 8px section margin.
        place(*box(area, look.face, 6.f), 8.f, 8.f, w - 16.f, cardInnerH);
        if (!has) {
            alignText(r, *label(area, "暂无播放器", 13.f, secondary), w / 2.f, 8.f + cardInnerH / 2.f, true);
            return;
        }
        place(*box(area, look.track, 4.f), 16.f, 16.f, 100.f, 100.f);
        glyph(area, r, "music", 66.f, 66.f, 32.f, secondary);
        if (!art.empty()) {
            auto image = child<Image>(area);
            place(*image, 16.f, 16.f, 100.f, 100.f);
            image->setFit(ImageFit::Cover);
            image->setRadius(4.f);
            image->setSourceFile(r, art);
        }
        const float rightX = 128.f;
        const float rightW = w - 16.f - rightX;
        const string shownTitle = title.empty() ? identity : title;
        if (hasLyric) {
            // Place original + translated lyrics beside the title/artist block so the
            // spectrum stays full-width underneath without adding a bottom lyric strip.
            auto measureOne = [&](const string &s, float sz, FontWeight fw) {
                if (s.empty())
                    return 0.f;
                auto *probe = label(area, s, sz, inkColor, fw);
                probe->setMaxLines(1);
                probe->measure(r);
                const float pw = probe->width();
                area.removeChild(probe);
                return pw;
            };
            const float natInfoW = max(measureOne(shownTitle, 13.f, FontWeight::Bold),
                                       measureOne(artist, 11.f, FontWeight::Normal));
            const float infoW = clamp(natInfoW, 116.f, 160.f);
            line(area, r, shownTitle, rightX, 26.f, infoW, 13.f, FontWeight::Bold);
            if (!artist.empty())
                line(area, r, artist, rightX, 44.f, infoW, 11.f, FontWeight::Normal, true);
            const float lyricBarX = round(rightX + infoW + 10.f);
            const float lyricX = lyricBarX + 9.f;
            const float lyricW = max(1.f, w - 16.f - lyricX);
            place(*box(area, accent, 1.5f), lyricBarX, 18.f, 3.f, 35.f);
            if (!view.lyric.empty() && !view.nextLyric.empty()) {
                line(area, r, view.lyric, lyricX, 26.f, lyricW, 12.f, FontWeight::SemiBold);
                line(area, r, view.nextLyric, lyricX, 44.f, lyricW, 11.f, FontWeight::Normal, true);
            } else if (!view.lyric.empty()) {
                line(area, r, view.lyric, lyricX, 35.f, lyricW, 12.f, FontWeight::SemiBold);
            } else if (!view.nextLyric.empty()) {
                line(area, r, view.nextLyric, lyricX, 35.f, lyricW, 11.f, FontWeight::Normal, true);
            }
        } else {
            line(area, r, shownTitle, rightX, 26.f, rightW, 13.f, FontWeight::Bold);
            if (!artist.empty())
                line(area, r, artist, rightX, 44.f, rightW, 11.f, FontWeight::Normal, true);
        }
        if (spectrumBand) {
            mediaSpectrum.mount(area);
            if (auto *band = mediaSpectrum.rootNode())
                place(*band, rightX, 76.f, max(1.f, rightW), 40.f);
        }
        float curY = 124.f;
        const float progress = p && p->length > 0 ? unit(float(p->position) / float(p->length)) : 0.f;
        place(*box(area, look.track, 2.f), 16.f, curY + 8.f, inW, 4.f);
        place(*box(area, accent, 2.f), 16.f, curY + 8.f, inW * progress, 4.f);
        const float thumbX = clamp(16.f + inW * progress - 2.f, 16.f, 16.f + inW - 4.f);
        place(*box(area, look.sliderThumb, 2.f), thumbX, curY + 4.f, 4.f, 12.f);
        if (p && p->canSeek && p->length > 0)
            action(area, {16.f, curY - 2.f, inW, 24.f}, {Action::Seek, 0, Audio::Output, 0, p->key}, 4.f);
        curY += 24.f;
        // Transport controls flanked by elapsed / total track timestamps.
        line(area, r, formatMediaUs(p ? p->position : 0), 16.f, curY + 16.f, 80.f, 10.f, FontWeight::Normal, true);
        auto *durLbl = label(area, p && p->length > 0 ? formatMediaUs(p->length) : "0:00", 10.f, secondary,
                             FontWeight::Normal);
        durLbl->measure(r);
        durLbl->setPosition(round(w - 16.f - durLbl->width()), round(curY + 16.f - durLbl->height() / 2.f));
        for (int k = -1; k <= 1; ++k) {
            const float bx = (w - 114.f) * 0.5f + float(k + 1) * 40.f;
            const float btnY = curY + 2.f;
            const bool enabled = p && (k < 0 ? p->canPrev : k > 0 ? p->canNext : playing ? p->canPause : p->canPlay);
            auto *btn = child<Node>(area);
            place(*btn, bx, btnY, 34.f, 28.f);
            btn->setTransformOrigin(17.f, 14.f);
            if (k == 0)
                place(*box(*btn, playing ? selectedFill : look.track, 14.f), 0.f, 0.f, 34.f, 28.f);
            if (enabled) {
                const float savedX = originX, savedY = originY;
                originX += bx;
                originY += btnY;
                action(*btn, {0.f, 0.f, 34.f, 28.f}, {Action::Transport, k}, 14.f);
                originX = savedX;
                originY = savedY;
                regions.back().pressNode = btn;
            }
            const Color iconInk = !enabled ? secondary : (k == 0 && playing ? accent : inkColor);
            svg(*btn, r,
                k < 0     ? "previous.svg"
                : k > 0   ? "next.svg"
                : playing ? "pause.svg"
                          : "play.svg",
                16.f, iconInk)
                ->setPosition(9.f, 6.f);
        }
        curY += 38.f;
        if (rows > 0 && p) {
            const string &pinnedKey = host.media->pinned;
            for (const auto &item : host.media->players) {
                const bool active = item.key == p->key;
                const bool isPinned = !pinnedKey.empty() && pinnedKey == item.key;
                if (active)
                    place(*box(area, selectedFill, 6.f), 16.f, curY, inW, 26.f);
                action(area, {16.f, curY, inW - 28.f, 26.f}, {Action::Track, 0, Audio::Output, 0, item.key}, 6.f);
                auto *idLbl = label(area, item.identity, 11.f, inkColor, FontWeight::Bold);
                idLbl->setMaxWidth(126.f);
                alignText(r, *idLbl, 26.f, curY + 13.f);
                const string summary = !item.title.empty() ? item.title
                                       : !item.artist.empty() ? item.artist
                                       : item.playing         ? "播放中"
                                       : item.paused          ? "已暂停"
                                                              : "已停止";
                const float sumX = round(26.f + idLbl->width() + 10.f);
                const float sumW = w - 48.f - sumX;
                if (!summary.empty() && sumW > 12.f)
                    line(area, r, summary, sumX, curY + 13.f, sumW, 10.f, FontWeight::Normal, true);
                auto *pinBtn = child<Node>(area);
                place(*pinBtn, w - 42.f, curY + 1.f, 24.f, 24.f);
                pinBtn->setTransformOrigin(12.f, 12.f);
                if (isPinned)
                    place(*box(*pinBtn, selectedFill, 4.f), 0.f, 0.f, 24.f, 24.f);
                {
                    const float savedX = originX, savedY = originY;
                    originX += w - 42.f;
                    originY += curY + 1.f;
                    action(*pinBtn, {0.f, 0.f, 24.f, 24.f},
                           {Action::MediaPin, isPinned ? 1 : 0, Audio::Output, 0, item.key}, 4.f);
                    originX = savedX;
                    originY = savedY;
                    regions.back().pressNode = pinBtn;
                }
                svg(*pinBtn, r, "pin.svg", 14.f, isPinned ? accent : secondary)->setPosition(5.f, 5.f);
                curY += 28.f;
            }
            curY += 2.f;
        }
    }
    bool calEasterActive(long long nowUs = -1) const {
        if (calEasterTier == clock_easter::Tier::None || calEasterUntil <= 0)
            return false;
        if (nowUs < 0)
            nowUs = micros();
        return nowUs < calEasterUntil;
    }

    void triggerCalendarRollover(clock_easter::Tier tier) {
        if (tier == clock_easter::Tier::None)
            return;
        const long long nowUs = micros();
        const auto spec = clock_easter::specFor(tier);
        calEasterTier = tier;
        calEasterStart = nowUs;
        calEasterUntil = nowUs + static_cast<long long>(spec.celebrationMs) * 1000LL;
        calEasterSeenSeq = host.clockRollover.seq;

        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        const int h = g_date_time_get_hour(now);
        const int mi = g_date_time_get_minute(now);
        const int s = g_date_time_get_second(now);
        const int cvals[6] = {h / 10, h % 10, mi / 10, mi % 10, s / 10, s % 10};
        for (int i = 0; i < 6; ++i) {
            popClockDigits[i].startSpin(cvals[i], spec.clockLaps[i],
                                        nowUs + static_cast<long long>(i * spec.clockStaggerMs) * 1000LL,
                                        spec.clockDurMs[i], reduce);
        }
        popClockInit = true;

        g_autoptr(GDateTime) month = g_date_time_add_months(now, monthOffset);
        const int yr = g_date_time_get_year(month);
        const int mo = g_date_time_get_month(month);
        const int hvals[6] = {(yr / 1000) % 10, (yr / 100) % 10, (yr / 10) % 10, yr % 10, mo / 10, mo % 10};
        for (int i = 0; i < 6; ++i) {
            if (spec.calHeaderLaps[i] > 0) {
                calHeaderDigits[i].startSpin(hvals[i], spec.calHeaderLaps[i],
                                             nowUs + static_cast<long long>(i * spec.calHeaderStaggerMs) * 1000LL,
                                             spec.calHeaderDurMs[i], reduce);
            } else {
                calHeaderDigits[i].snapTo(hvals[i]);
            }
        }
        if (owner.type == Control::Calendar) {
            dirty = true;
            requestUpdate();
        }
    }

    void syncPopClock(bool snap = false) {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        const int h = g_date_time_get_hour(now);
        const int mi = g_date_time_get_minute(now);
        const int s = g_date_time_get_second(now);
        const int vals[6] = {h / 10, h % 10, mi / 10, mi % 10, s / 10, s % 10};
        const long long tnow = micros();
        for (int i = 0; i < 6; ++i) {
            auto &d = popClockDigits[i];
            if (snap || !popClockInit || reduce) {
                d.snapTo(vals[i]);
            } else if (d.active && d.easter) {
                if (d.target != vals[i]) {
                    int delta = vals[i] - d.target;
                    if (delta < 0)
                        delta += 10;
                    d.target = vals[i];
                    d.to += float(delta);
                }
            } else if (d.target != vals[i]) {
                d.startNormal(vals[i], tnow, 180, reduce);
            }
            d.applyPositions();
        }
        popClockInit = true;
    }
    void calendar(Renderer &r) {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        lastClockSec = g_date_time_to_unix(now);
        clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
        auto dateKeyOf = [](int y, int mo, int d) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, mo, d);
            return string(buf);
        };
        const string todayKey = dateKeyOf(g_date_time_get_year(now), g_date_time_get_month(now),
                                          g_date_time_get_day_of_month(now));
        popClockDateKey = todayKey;
        if (selectedDate.empty())
            selectedDate = todayKey;

        // Catch up if a rollover happened within the last 60s before opening the calendar.
        const long long nowUs = micros();
        if (host.clockRollover.seq != calEasterSeenSeq && host.clockRollover.withinCatchup(nowUs)) {
            triggerCalendarRollover(host.clockRollover.tier);
        }
        const bool celebrating = calEasterActive(nowUs);
        const bool yearCeleb = celebrating && calEasterTier == clock_easter::Tier::Year;

        g_autoptr(GDateTime) month = g_date_time_add_months(now, monthOffset);
        int year = g_date_time_get_year(month), m = g_date_time_get_month(month);
        auto cells = lunar::buildMonthGrid(year, m, todayKey, true);

        const auto &cal = host.calendar;
        // Quick ClockPopupContent.qml: two-card hover menu (rolling HH:MM:SS + 6x7 lunar/holiday month grid).
        const float w = 260.f;
        const float innerW = w - 16.f;
        const float clockCardH = 66.f;
        const float cardPad = 9.f;
        const float gridW = innerW - cardPad * 2.f;
        const float cellGap = 2.f;
        const float cellW = floor((gridW - cellGap * 6.f) / 7.f);
        const float cellH = 38.f;
        const float gridCardH = 62.f + 6.f * cellH + 5.f * cellGap + cardPad;
        const float bodyLen = 8.f + clockCardH + 10.f + gridCardH + 8.f;
        rootPanel(w, 48.f + bodyLen);
        header(r, "时钟", "calendar", w, false, "calendar");
        auto &body = pane(*bodyLayer, w, bodyHeight(), 0.f, bodyLen, 0);
        const Color cardBg = look.face;
        float y = 8.f;

        // Card 1: Rolling HH:MM:SS + UTC offset + date/weekday
        place(*box(body, cardBg, 6.f), 8.f, y, innerW, clockCardH);
        const float dSize = 22.f, dH = 28.f;
        auto *probe = label(body, "8", dSize, inkColor, FontWeight::Bold);
        probe->setFontFamily("monospace");
        probe->measure(r);
        const float dW = max(10.f, ceil(probe->width()));
        const float dLblH = probe->height();
        body.removeChild(probe);
        float dx = 18.f;
        for (int i = 0; i < 6; ++i) {
            if (i == 2 || i == 4) {
                auto *col = label(body, ":", dSize, inkColor, FontWeight::Bold);
                col->setFontFamily("monospace");
                alignText(r, *col, dx + 3.f, y + 22.f, true);
                dx += 8.f;
            }
            auto *win = child<Node>(body);
            place(*win, dx, y + 8.f, dW, dH);
            win->setClipChildren(true);
            auto &pd = popClockDigits[i];
            pd.clearNodes();
            pd.cellW = dW;
            pd.cellH = dH;
            pd.labelH = dLblH;
            for (int n = 0; n < 10; ++n) {
                auto *dl = label(*win, to_string(n), dSize, inkColor, FontWeight::Bold);
                dl->setFontFamily("monospace");
                dl->measure(r);
                pd.labels[n] = dl;
                pd.labelW[n] = dl->width();
            }
            dx += dW;
        }
        syncPopClock(!popClockInit);
        const gint64 offMin = g_date_time_get_utc_offset(now) / (60LL * G_USEC_PER_SEC);
        char utcBuf[24];
        if (offMin % 60 == 0)
            snprintf(utcBuf, sizeof(utcBuf), "UTC%+lld", (long long)(offMin / 60));
        else
            snprintf(utcBuf, sizeof(utcBuf), "UTC%+.1f", double(offMin) / 60.0);
        auto *utcLbl = label(body, utcBuf, 11.f, accent, FontWeight::Bold);
        utcLbl->setFontFamily("monospace");
        utcLbl->measure(r);
        utcLbl->setPosition(round(w - 18.f - utcLbl->width()), round(y + 22.f - utcLbl->height() / 2.f));
        static constexpr const char *wkNames[] = {"星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日"};
        int dow = clamp(g_date_time_get_day_of_week(now) - 1, 0, 6);
        calDateLbl = line(body, r, todayKey + " " + wkNames[dow], 18.f, y + 48.f, innerW - (yearCeleb ? 90.f : 20.f),
                          11.f, FontWeight::Normal, true);
        if (yearCeleb) {
            const Color badgeCol = clock_easter::goldAccent(host.light);
            calYearBadge = box(body, withAlpha(badgeCol, host.light ? 0.16f : 0.22f), 4.f);
            calYearBadge->setBorder(badgeCol, 1.f);
            calYearBadgeLbl = label(body, "新年快乐", 9.5f, badgeCol, FontWeight::Bold);
            calYearBadgeLbl->measure(r);
            const float bw = calYearBadgeLbl->width() + 10.f;
            const float bx = round(w - 18.f - bw);
            const float by = round(y + 40.f);
            place(*calYearBadge, bx, by, bw, 17.f);
            calYearBadgeLbl->setPosition(round(bx + 5.f), round(by + (17.f - calYearBadgeLbl->height()) / 2.f));
        }
        y += clockCardH + 10.f;

        // Card 2: Month grid (ClockPopupContent.qml) with lunar/holiday sublabels and bordered today cell
        place(*box(body, cardBg, 6.f), 8.f, y, innerW, gridCardH);
        const float gx0 = 8.f + cardPad + floor((gridW - (cellW * 7.f + cellGap * 6.f)) / 2.f);
        action(body, {14.f, y + 8.f, 26.f, 26.f}, {Action::Prev}, 6.f);
        action(body, {w - 40.f, y + 8.f, 26.f, 26.f}, {Action::Next}, 6.f);
        action(body, {w - 84.f, y + 9.f, 40.f, 24.f}, {Action::Today}, 6.f);
        glyph(body, r, "chevron-left", 27.f, y + 21.f, 13.f, secondary);
        glyph(body, r, "chevron-right", w - 27.f, y + 21.f, 13.f, secondary);
        alignText(r, *label(body, "今天", 11.f, accent, FontWeight::Bold), w - 64.f, y + 21.f, true);
        // Rolling YYYY年MM月 header digits (snapped normally; rapid multi-lap flip on Month/Year rollover).
        {
            const float hSize = 12.f, hCellH = 18.f;
            auto *hp = label(body, "8", hSize, inkColor, FontWeight::Bold);
            hp->setFontFamily("monospace");
            hp->measure(r);
            const float hCellW = max(7.f, ceil(hp->width()));
            const float hLblH = hp->height();
            body.removeChild(hp);
            auto *yrUnit = label(body, "年", hSize, inkColor, FontWeight::Bold);
            yrUnit->measure(r);
            auto *moUnit = label(body, "月", hSize, inkColor, FontWeight::Bold);
            moUnit->measure(r);
            const bool twoMonthDigits = m >= 10 || calHeaderDigits[4].active;
            const float totalW = 4.f * hCellW + yrUnit->width() + (twoMonthDigits ? 2.f : 1.f) * hCellW + moUnit->width();
            float hx = round(w / 2.f - 10.f - totalW / 2.f);
            const float hy = round(y + 21.f - hCellH / 2.f);
            const int hvals[6] = {(year / 1000) % 10, (year / 100) % 10, (year / 10) % 10, year % 10, m / 10, m % 10};
            auto buildHdrDigit = [&](int idx) {
                auto *win = child<Node>(body);
                place(*win, hx, hy, hCellW, hCellH);
                win->setClipChildren(true);
                auto &hd = calHeaderDigits[idx];
                hd.clearNodes();
                hd.cellW = hCellW;
                hd.cellH = hCellH;
                hd.labelH = hLblH;
                for (int n = 0; n < 10; ++n) {
                    auto *dl = label(*win, to_string(n), hSize, inkColor, FontWeight::Bold);
                    dl->setFontFamily("monospace");
                    dl->measure(r);
                    hd.labels[n] = dl;
                    hd.labelW[n] = dl->width();
                }
                if (!hd.active)
                    hd.snapTo(hvals[idx]);
                else
                    hd.applyPositions();
                hx += hCellW;
            };
            for (int i = 0; i < 4; ++i)
                buildHdrDigit(i);
            yrUnit->setPosition(round(hx), round(y + 21.f - yrUnit->height() / 2.f));
            hx += yrUnit->width();
            if (twoMonthDigits)
                buildHdrDigit(4);
            else {
                calHeaderDigits[4].clearNodes();
                calHeaderDigits[4].snapTo(hvals[4]);
            }
            buildHdrDigit(5);
            moUnit->setPosition(round(hx), round(y + 21.f - moUnit->height() / 2.f));
        }
        int wki = 0;
        for (auto day : {"一", "二", "三", "四", "五", "六", "日"}) {
            const float wx = gx0 + float(wki) * (cellW + cellGap) + cellW / 2.f;
            alignText(r, *label(body, day, 10.f, wki >= 5 ? accent : secondary, FontWeight::SemiBold), wx, y + 48.f,
                      true);
            ++wki;
        }
        const float gridY0 = y + 62.f;
        calCellAnims.clear();
        calCellAnims.reserve(42);
        for (int idx = 0; idx < 42 && idx < int(cells.size()); ++idx) {
            const auto &cell = cells[idx];
            const int col = idx % 7, row = idx / 7;
            const float x0 = gx0 + float(col) * (cellW + cellGap);
            const float y0 = gridY0 + float(row) * (cellH + cellGap);
            const bool isSel = cell.dateKey == selectedDate;
            const bool hasEv = ranges::any_of(cal.events, [&](const auto &e) { return e.date == cell.dateKey; });
            auto *wrap = child<Node>(body);
            place(*wrap, x0, y0, cellW, cellH);
            Box *cellBg = nullptr;
            if (cell.isToday) {
                cellBg = box(*wrap, selectedFill, 4.f);
                cellBg->setBorder(accent, 1.f);
                place(*cellBg, 0.f, 0.f, cellW, cellH);
            } else if (isSel) {
                cellBg = box(*wrap, withAlpha(accent, .18f), 4.f);
                place(*cellBg, 0.f, 0.f, cellW, cellH);
            } else if (celebrating) {
                cellBg = box(*wrap, withAlpha(accent, 0.f), 4.f);
                place(*cellBg, 0.f, 0.f, cellW, cellH);
            }
            action(body, {x0, y0, cellW, cellH}, {Action::SelectDay, 0, Audio::Output, 0, cell.dateKey}, 4.f);

            const float alpha = cell.inMonth ? 1.f : 0.38f;
            auto *dayL = label(*wrap, to_string(cell.day), 11.f, withAlpha(inkColor, alpha),
                               cell.isToday ? FontWeight::Bold : FontWeight::Normal);
            alignText(r, *dayL, cellW / 2.f, 13.f, true);

            const string subTxt = !cell.holidayName.empty() ? cell.holidayName : cell.lunarShort;
            const Color subBase = cell.isStatutory ? accent : (!cell.holidayName.empty() ? look.warning : secondary);
            auto *subL = label(*wrap, subTxt, 8.f, withAlpha(subBase, alpha),
                               cell.isStatutory ? FontWeight::Bold : FontWeight::Normal);
            subL->setMaxWidth(max(1.f, cellW - 4.f));
            alignText(r, *subL, cellW / 2.f, 27.f, true);

            if (hasEv)
                place(*box(*wrap, look.success, 2.f), cellW - 7.f, 3.f, 4.f, 4.f);

            calCellAnims.push_back({wrap, cellBg, dayL, x0, y0, row, col, cell.isToday, cell.inMonth});
        }
    }

    const Region *hit() const {
        for (auto &r : regions) {
            if (r.column && !subInteractable())
                continue;
            const bool headerAct = r.action.type == Action::Dismiss || r.action.type == Action::OpenSidebar ||
                                   r.action.type == Action::TrayPin;
            if (r.action.type == Action::Notice && py < mainRect.y + bodyBaseY + 46.f)
                continue;
            if (r.column == 0 && hasHeaderLayer && !headerAct) {
                if (bottom() && py >= mainRect.y + mainRect.h - 48.f)
                    continue;
                if (!bottom() && py < mainRect.y + 48.f)
                    continue;
            }
            if (r.column == 0 && owner.type == Control::Drawer && drawerPage == "menu" &&
                r.action.type != Action::DrawerBack && r.action.type != Action::TrayPin && !headerAct) {
                const float minPy = mainRect.y + bodyBaseY + kMenuPad + 32.f + 6.f;
                if (py < minPy)
                    continue;
            }
            if (r.column == 1) {
                if (bottom() && py >= subRect.y + subRect.h - kSubmenuHeaderH)
                    continue;
                if (!bottom() && py < subRect.y + kSubmenuHeaderH)
                    continue;
            }
            if (r.action.type == Action::CtxSettingReset) {
                bool activeReset = false;
                for (const auto &live : ctxSettingsLive)
                    if (live.spec.settingKey == r.action.key && !live.isDefault)
                        activeReset = true;
                if (!activeReset)
                    continue;
            }
            if ((r.column ? subRect : mainRect).contains(px, py) && r.rect.contains(px, py))
                return &r;
        }
        return nullptr;
    }
    void updateHover() {
        auto h = hit();
        highlight = h ? optional(h->action) : nullopt;
        highlightIdx = h ? int(h - regions.data()) : -1;
        if (leafDismissPending) {
            hoveredParent = -2;
            submenuDue = 0;
            return;
        }
        // Retain the parent while traversing its submenu. Only a deliberate
        // dwell on another primary row changes the open branch.
        if (isTrayMenuSurface() && h && !h->column) {
            int next = h->action.type == Action::Submenu ? h->action.id : -1;
            if (collapsing && next >= 0 && !path.empty() && path.back() == next) {
                hoveredParent = next;
                branch(next, 0);
                return;
            }
            if (next != hoveredParent || (collapsing && next >= 0)) {
                hoveredParent = next;
                submenuDue = micros() + 120000;
            }
        } else {
            hoveredParent = -2;
            submenuDue = 0;
        }
    }
    void branch(int id, int level) {
        const string key = activeTrayKey();
        if (key.empty() || !host.tray)
            return;
        if (id < 0 && !path.empty()) {
            // Already retracting: never restart per row (BarTrayMenuContent.qml).
            if (collapsing)
                return;
            collapsing = true;
            slide.target(0);
            submenuDue = 0;
            requestUpdate();
            return;
        }
        if (leafDismissPending)
            return;
        const bool wasCollapsing = collapsing;
        if (wasCollapsing && id >= 0 && !path.empty() && path.back() == id) {
            // Re-entered the retracting submenu: reverse in place from current slide.
            collapsing = false;
            slide.target(1);
            submenuDue = 0;
            trace("menu_branch", "id=%d depth=%zu resume=1", id, path.size());
            requestUpdate();
            return;
        }
        collapsing = false;
        const bool hadBranch = !path.empty();
        if (level == 0 && !path.empty())
            path.pop_back();
        if (id >= 0) {
            path.push_back(id);
            host.tray->openMenu(key, id);
            // Redirecting/interrupting mid-flight keeps slide.current in place.
            if (!hadBranch)
                slide.jump(0);
            slide.target(1);
        }
        scroll[1].jump(0);
        hoveredParent = id;
        submenuDue = 0;
        trace("menu_branch", "id=%d depth=%zu", id, path.size());
        refresh();
    }
    void rebuild(Renderer &r) {
        dirty = false;
        trayImages.clear();
        auto previous = std::move(regions);
        regions.clear();
        if (subClip) {
            root.removeChild(subClip);
            subClip = sub = subHeader = subBodyLayer = subPaneClip = nullptr;
            subScrollThumb = nullptr;
        } else if (sub) {
            root.removeChild(sub);
            sub = subHeader = subBodyLayer = subPaneClip = nullptr;
            subScrollThumb = nullptr;
        }
        // Detach outgoing tab page before tearing down the body so both pages
        // slide across the full panel width with synchronized height morphing
        // (Quick BarPopupActions.qml volumeContent / btPageHost / networkPageHost).
        unique_ptr<Node> preservedTab;
        if (!captureOutgoing && bodyClip) {
            if (captureOutgoingTab && bodyContents) {
                tabFromH = (tabSwapping && face) ? face->height() : mainRect.h;
                outTabBaseY = bodyContents->y();
                preservedTab = bodyClip->removeChild(bodyContents);
                tabSwapping = true;
            } else if (tabSwapping && outTabContents) {
                preservedTab = bodyClip->removeChild(outTabContents);
            }
        }
        captureOutgoingTab = false;
        outTabContents = nullptr;
        if (captureOutgoing && face && (headerLayer || bodyLayer)) {
            // Preserve the departing panel's header and body inside `face` so
            // both faces can slide across the shared seam (BarPopupMotion.js).
            clearOutgoing();
            outHeader = headerLayer;
            outBody = bodyLayer;
            fromBodyY = bodyBaseY;
            fromBodyH = outBody ? outBody->height() : 0.f;
            fromFaceW = mainRect.w > 0.f ? mainRect.w : fromW;
            fromHasHeader = hasHeaderLayer;
            if (outHeader) {
                outHeader->setHitTestVisible(false);
                outHeader->setZIndex(2);
            }
            if (outBody) {
                outBody->setHitTestVisible(false);
                outBody->setZIndex(0);
            }
            headerLayer = bodyLayer = bodyClip = bodyContents = nullptr;
            tabSwapping = false;
        } else if (handoff && face && (outHeader || outBody)) {
            // Live refresh of the arriving panel while an exchange is in flight:
            // keep `face` and the departing layers intact, only rebuild incoming.
            if (hintView)
                hintView->detach();
            clearCtxHandles();
            if (headerLayer)
                face->removeChild(headerLayer);
            if (bodyLayer)
                face->removeChild(bodyLayer);
            headerLayer = bodyLayer = bodyClip = bodyContents = nullptr;
        } else {
            if (hintView)
                hintView->detach();
            clearCtxHandles();
            if (face)
                root.removeChild(face);
            face = headerLayer = bodyLayer = bodyClip = bodyContents = outHeader = outBody = nullptr;
        }
        captureOutgoing = false;
        tabMark = nullptr;
        spinNode = nullptr;
        hintTitleLbl = hintOutTitleLbl = hintSummaryLbl = nullptr;
        hintRailPulse = {};
        for (auto &d : popClockDigits)
            d.clearNodes();
        for (auto &d : calHeaderDigits)
            d.clearNodes();
        calCellAnims.clear();
        calDateLbl = nullptr;
        calYearBadge = nullptr;
        calYearBadgeLbl = nullptr;
        mainRect = subRect = subEnvRect = bridgeRect = {};
        drawerHeaderNode = drawerPageClip = drawerListNode = drawerMenuNode = nullptr;
        root.setSize(width(), height());
        look = host.hostLook.value_or(fallbackLook(host.light, host.config.flashGlow && !host.suppressEffects));
        if (!host.config.flashGlow || host.suppressEffects)
            look.halo = look.tickHalo = transparent;
        accent = look.accent;
        selectedFill = look.selectedFill;
        // Use look.section directly now that light section stays tinted (~88 L* vibrant)
        // instead of near-white; blending toward railInk would double-darken popups.
        paper = look.section;
        inkColor = look.ink;
        secondary = look.muted;
        reduce = look.reduce;
        mediaSpectrum.reset();
        switch (owner.type) {
        case Control::Center:
            notificationCenter(r);
            break;
        case Control::Music:
            music(r);
            break;
        case Control::Item:
            trayPanel(r);
            break;
        case Control::Volume:
            audioPanel(r);
            break;
        case Control::Drawer:
            drawer(r);
            break;
        case Control::Calendar:
            calendar(r);
            break;
        case Control::System:
            systemPanel(r);
            break;
        case Control::Brightness:
            brightnessPanel(r);
            break;
        case Control::Battery:
            batteryPanel(r);
            break;
        case Control::Network:
            networkPanel(r);
            break;
        case Control::Bluetooth:
            bluetoothPanel(r);
            break;
        case Control::Screenshot:
            screenshotPanel(r);
            break;
        case Control::Context:
            contextPanel(r);
            break;
        case Control::Hint:
            hintPanel(r);
            break;
        default:
            break;
        }
        if (!face) {
            finished = true;
            return;
        }
        if (preservedTab && bodyClip && tabSwapping) {
            preservedTab->setHitTestVisible(false);
            outTabContents = bodyClip->addChild(std::move(preservedTab));
            outTabContents->setPosition(0.f, outTabBaseY);
        } else if (tabSwapping) {
            tabSwapping = false;
        }
        for (auto &old : previous) {
            if (!old.level.current && !old.level.to && !old.slider.track)
                continue;
            auto it = ranges::find(regions, old.action, &Region::action);
            if (it != regions.end()) {
                it->level = old.level;
                if (it->slider.track)
                    it->slider.follow(old.slider, reduce);
            }
        }
        if (!keyboardMode) {
            auto h = hit();
            highlight = h ? optional(h->action) : nullopt;
            highlightIdx = h ? int(h - regions.data()) : -1;
        }
        if (!pinned && !closing) {
            vector<InputRect> next{mainRect.input()};
            if (sub) {
                next.push_back(subEnvRect.input());
                if (bridgeRect.w > 0.f && bridgeRect.h > 0.f)
                    next.push_back(bridgeRect.input());
            }
            if (next != input) {
                input = next;
                setInputRegion(input);
            }
        }
    }
    void prepare() {
        UiPhaseScope scope(UiPhase::Layout);
        reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
        // Quick BarPopupHost.qml: settingsSlide base scaled by remaining distance (min fast),
        // OutQuint in, InQuad out from full open, OutCubic out when abandoning a partial open.
        const float revDur = max(fast, settingsSlide * fabsf(reveal.to - reveal.from));
        moving = closing ? reveal.advance(revDur, reduce, partialRetract ? Ease::OutCubic : Ease::InQuad)
                         : reveal.advance(revDur, reduce, Ease::OutQuint);
        for (auto &s : scroll) {
            if (s.to != s.current)
                dirty = true;
            moving |= s.advance(scrollMs, reduce);
        }
        // Quick BarTrayMenuContent.qml: settingsSidebarFade (500ms), OutCubic in, InOutQuad out.
        const float subDur = max(fast, 500.f * fabsf(slide.to - slide.from));
        moving |= collapsing ? slide.advance(subDur, reduce, Ease::InOutQuad)
                             : slide.advance(subDur, reduce, Ease::OutCubic);
        if (subGeomAnimating) {
            const bool more = subGeomT.advance(medium, reduce, Ease::OutCubic);
            subCurrY = lerp(subFromY, subTargetY, subGeomT.current);
            subCurrH = lerp(subFromH, subTargetH, subGeomT.current);
            moving |= more;
            if (!more) {
                subGeomAnimating = false;
                subCurrY = subTargetY;
                subCurrH = subTargetH;
                dirty = true;
            }
        }
        if (collapsing && slide.current == 0) {
            const bool dismissAfter = leafDismissPending;
            resetSubmenuState();
            if (dismissAfter) {
                host.dismissPopups();
                return;
            }
            dirty = true;
        }
        if (dirty)
            rebuild(renderTarget().renderer());
        if (!face)
            return;
        for (auto &[img, tint] : trayImages) {
            if (img && img->loadState() == ImageLoadState::Failed && img->sourcePath() != iconRoot() + "/apps.svg") {
                img->setForegroundTint(fixedColorSpec(tint));
                img->setSourceFile(renderTarget().renderer(), iconRoot() + "/apps.svg");
            }
        }
        if (tabMark)
            moving |= tabTrail.paint(*tabMark, tabBarY, tabMarkW, 3.f, false, look.light);
        if (tabSwapping) {
            moving |= tabSlide.advance(slowMs, reduce, Ease::OutCubic);
            const float p = tabSlide.current;
            const float slideDist = max(mainRect.w, 260.f);
            if (bodyContents) {
                const float inX = reduce ? 0.f : tabSlideSign * slideDist * (1.f - p);
                bodyContents->setPosition(round(inX), -scroll[0].current);
                bodyContents->setOpacity(p);
            }
            if (outTabContents) {
                const float outX = reduce ? 0.f : -tabSlideSign * slideDist * p;
                outTabContents->setPosition(round(outX), outTabBaseY);
                outTabContents->setOpacity(1.f - p);
            }
            if (p >= 1.f) {
                if (bodyClip && outTabContents)
                    bodyClip->removeChild(outTabContents);
                outTabContents = nullptr;
                tabSwapping = false;
                if (bodyContents) {
                    bodyContents->setPosition(0.f, -scroll[0].current);
                    bodyContents->setOpacity(1.f);
                }
            }
        }
        if (spinNode && !reduce) {
            const float angle = fmodf(elapsed(spinStart) * 0.001f, 1.f) * 6.2831853f;
            spinNode->setRotation(angle);
            moving = true;
        }
        if (owner.type == Control::Calendar) {
            const long long nowUs = micros();
            const bool celebrating = calEasterActive(nowUs);
            const float celebMs = celebrating ? float(nowUs - calEasterStart) / 1000.f : 0.f;
            const auto spec = celebrating ? clock_easter::specFor(calEasterTier) : clock_easter::Spec{};
            const Color celebCol =
                celebrating ? clock_easter::celebrationColor(calEasterTier, accent, host.light, celebMs) : accent;
            for (auto &d : popClockDigits) {
                moving |= d.advance(nowUs, reduce);
                if (celebrating) {
                    const bool spinning = d.active && d.easter;
                    d.setColor(spinning ? celebCol : blendColor(inkColor, celebCol, calEasterTier == clock_easter::Tier::Year ? 0.55f : 0.25f),
                               secondary, spinning);
                } else {
                    d.setColor(inkColor, inkColor, true);
                }
            }
            for (auto &hd : calHeaderDigits) {
                moving |= hd.advance(nowUs, reduce);
                if (celebrating) {
                    const bool spinning = hd.active && hd.easter;
                    hd.setColor(spinning ? celebCol : blendColor(inkColor, celebCol, calEasterTier == clock_easter::Tier::Year ? 0.6f : 0.25f),
                                secondary, spinning);
                } else {
                    hd.setColor(inkColor, inkColor, true);
                }
            }
            if (celebrating) {
                moving = true;
                if (calDateLbl)
                    calDateLbl->setColor(blendColor(secondary, celebCol, calEasterTier == clock_easter::Tier::Year ? 0.9f : 0.65f));
                if (calYearBadge && calYearBadgeLbl) {
                    calYearBadge->setBorder(celebCol, 1.f);
                    calYearBadge->setFill(withAlpha(celebCol, host.light ? 0.16f : 0.22f));
                    calYearBadgeLbl->setColor(celebCol);
                }
                if (!reduce) {
                    for (const auto &c : calCellAnims) {
                        if (!c.wrap)
                            continue;
                        float delayMs = 0.f;
                        if (calEasterTier == clock_easter::Tier::Year)
                            delayMs = float(c.row + c.col) * float(spec.calCellStaggerMs);
                        else if (calEasterTier == clock_easter::Tier::Month)
                            delayMs = float(c.row) * 70.f + float(c.col) * 14.f;
                        else
                            delayMs = c.isToday ? 0.f : float(c.row * 7 + c.col) * 8.f;
                        const float localMs = celebMs - delayMs;
                        float lift = 0.f;
                        float glow = 0.f;
                        if (localMs > 0.f && localMs < 520.f) {
                            const float p = unit(localMs / 520.f);
                            const float pulse = sinf(p * 3.14159265f);
                            const float amp = (calEasterTier == clock_easter::Tier::Day && !c.isToday)
                                                  ? 0.f
                                                  : spec.calCellLiftPx * (c.isToday ? 1.35f : 1.f);
                            lift = -amp * pulse;
                            glow = pulse * (c.isToday ? 1.f : (calEasterTier == clock_easter::Tier::Year ? 0.55f : 0.3f));
                        }
                        c.wrap->setPosition(c.baseX, round(c.baseY + lift));
                        if (c.bg && !c.isToday && calEasterTier != clock_easter::Tier::Day) {
                            c.bg->setFill(withAlpha(celebCol, glow * (host.light ? 0.28f : 0.24f)));
                        } else if (c.bg && c.isToday) {
                            const float tail = 1.f - unit(celebMs / float(max(1, spec.celebrationMs)));
                            c.bg->setBorder(blendColor(accent, celebCol, tail), 1.f + tail * 0.8f);
                        }
                        if (c.dayLbl && (glow > 0.02f || c.isToday)) {
                            const float alpha = c.inMonth ? 1.f : 0.38f;
                            c.dayLbl->setColor(withAlpha(blendColor(inkColor, celebCol, glow), alpha));
                        }
                    }
                }
            } else if (calEasterTier != clock_easter::Tier::None) {
                calEasterTier = clock_easter::Tier::None;
                dirty = true;
            }
        }
        if (owner.type == Control::Drawer && drawerHeaderNode && drawerPageClip && drawerSwapActive) {
            moving |= drawerSlide.advance(slowMs, reduce, Ease::OutCubic);
            const float p = drawerSlide.current;
            const float hw = drawerHeaderWeight();
            const float subHdrH = 32.f * hw;
            const float subHdrGap = 6.f * hw;
            const float clipH = lerp(drawerFromH, drawerTargetH, p);
            const float totalBodyH = kMenuPad * 2.f + subHdrH + subHdrGap + clipH;
            const float frameH = min(float(height()), 48.f + totalBodyH);
            mainRect.h = frameH;
            mainRect.y = bottom() ? height() - frameH : 0.f;
            const float dist = max(kMenuContentW, 260.f);
            drawerHeaderNode->setVisible(subHdrH > 0.5f);
            drawerHeaderNode->setSize(kMenuContentW, max(1.f, subHdrH));
            float hx = 0.f, hop = 1.f;
            if (drawerPage.empty() && !drawerOutgoingPage.empty()) {
                hx = -drawerSlideSign * dist * p;
                hop = 1.f - p;
            } else if (!drawerPage.empty() && drawerOutgoingPage.empty()) {
                hx = drawerSlideSign * dist * (1.f - p);
                hop = p;
            }
            drawerHeaderNode->setPosition(kMenuPad + round(hx), kMenuPad);
            drawerHeaderNode->setOpacity(hop);
            drawerPageClip->setPosition(kMenuPad, kMenuPad + subHdrH + subHdrGap);
            drawerPageClip->setSize(kMenuContentW, max(1.f, clipH));
            if (drawerListNode) {
                drawerListNode->setPosition(
                    round(drawerPage.empty() ? drawerSlideSign * dist * (1.f - p) : -drawerSlideSign * dist * p), 0.f);
                drawerListNode->setOpacity(drawerPage.empty() ? p : 1.f - p);
            }
            if (drawerMenuNode) {
                drawerMenuNode->setPosition(
                    round(drawerPage == "menu" ? drawerSlideSign * dist * (1.f - p) : -drawerSlideSign * dist * p), 0.f);
                drawerMenuNode->setOpacity(drawerPage == "menu" ? p : 1.f - p);
            }
            if (p >= 1.f) {
                drawerOutgoingPage.clear();
                drawerSwapActive = false;
                if (drawerPage.empty())
                    drawerMenuKey.clear();
                refresh();
            }
        }
        if (owner.type == Control::Battery) {
            bool batMoving = false;
            batMoving |= flyoutEnergySlide.advance(slowMs, reduce, Ease::OutCubic);
            batMoving |= flyoutProfileSlide.advance(barFillSettle, reduce);
            batMoving |= flyoutEnergyModeSlide.advance(barFillSettle, reduce);
            if (batMoving) {
                moving = true;
                dirty = true;
            }
        }
        if (owner.type == Control::Context && ctxHeaderNode && ctxPageClip) {
            if (ctxSwapActive) {
                moving |= ctxSlide.advance(slowMs, reduce, Ease::OutCubic);
                const float p = ctxSlide.current;
                const float hw = ctxHeaderWeight();
                const float headerH = 32.f * hw;
                const float headerGap = 6.f * hw;
                const float clipH = lerp(ctxFromH, ctxTargetH, p);
                const float totalBodyH = 16.f + headerH + headerGap + clipH;
                const float frameH = min(float(height()), 48.f + totalBodyH);
                mainRect.h = frameH;
                mainRect.y = bottom() ? height() - frameH : 0.f;
                const float dist = max(244.f, 260.f);
                ctxHeaderNode->setVisible(headerH > 0.5f);
                ctxHeaderNode->setSize(244.f, max(1.f, headerH));
                float hx = 0.f, hop = 1.f;
                if (ctxPage.empty() && !ctxOutgoingPage.empty()) {
                    hx = -ctxSlideSign * dist * p;
                    hop = 1.f - p;
                } else if (!ctxPage.empty() && ctxOutgoingPage.empty()) {
                    hx = ctxSlideSign * dist * (1.f - p);
                    hop = p;
                }
                ctxHeaderNode->setPosition(8.f + round(hx), 8.f);
                ctxHeaderNode->setOpacity(hop);
                ctxPageClip->setPosition(8.f, 8.f + headerH + headerGap);
                ctxPageClip->setSize(244.f, max(1.f, clipH));
                for (const auto &[pname, pnode] : ctxPageNodes) {
                    if (!pnode)
                        continue;
                    if (pname == ctxPage) {
                        pnode->setPosition(round(ctxSlideSign * dist * (1.f - p)), 0.f);
                        pnode->setOpacity(p);
                    } else if (pname == ctxOutgoingPage) {
                        pnode->setPosition(round(-ctxSlideSign * dist * p), 0.f);
                        pnode->setOpacity(1.f - p);
                    }
                }
                if (p >= 1.f) {
                    ctxOutgoingPage.clear();
                    ctxSwapActive = false;
                    refresh();
                }
            }
            for (auto &of : ctxOutFlashes) {
                if (!reduce && flashStart && elapsed(flashStart) < clickFlashDuration) {
                    of.pulse.start = flashStart;
                    moving |= of.pulse.draw(0.f, 0.f, of.w, of.h);
                } else if (of.pulse.start) {
                    of.pulse.cancel();
                }
            }
            for (auto &live : ctxSettingsLive) {
                moving |= live.revertT.advance(fast, reduce, Ease::OutQuint);
                if (live.revertNode) {
                    constexpr float revertVisW = 34.f;
                    const float visX = live.rowW - revertVisW;
                    const float hidX = visX - revertVisW;
                    live.revertNode->setPosition(round(lerp(hidX, visX, live.revertT.current)), 0.f);
                    live.revertNode->setVisible(!live.isDefault || live.revertT.current > 0.01f);
                }
                if (live.revertBg && live.revertIcon) {
                    const bool rh = highlight && highlight->type == Action::CtxSettingReset &&
                                    highlight->key == live.spec.settingKey;
                    live.revertBg->setFill(ctxResetSurface(look, rh));
                    live.revertIcon->setForegroundTint(fixedColorSpec(rh ? accent : secondary));
                }
                if (live.sliderTrack)
                    moving |= live.sliderTick.draw(live.sliderPulse, look, reduce || closing);
                if (live.swatchIndicator) {
                    moving |= live.swatchT.advance(fast, reduce, Ease::OutQuint);
                    live.swatchIndicator->setPosition(12.f + live.swatchT.current, 32.f + 22.f + 2.f);
                    for (size_t oi = 0; oi < live.swatchRings.size(); ++oi) {
                        const bool sh = highlight && highlight->type == Action::CtxSettingSwatch &&
                                        highlight->key == live.spec.settingKey && highlight->id == int(oi) &&
                                        live.swatchIdx != int(oi);
                        live.swatchRings[oi]->setOpacity(sh ? 0.35f : 0.f);
                    }
                }
                if (live.cardBg)
                    live.cardBg->setFill(look.face);
            }
        }
        if (owner.type == Control::Hint && hintView && hintView->mounted()) {
            moving |= hintView->prepare(renderTarget().renderer(), look, reduce);
            if (hintOutTitleLbl && hintOutTitleLbl->visible()) {
                moving |= hintTitleFade.advance(windowListReveal, reduce, Ease::OutQuad);
                const float p = hintTitleFade.current;
                if (hintTitleLbl)
                    hintTitleLbl->setOpacity(p);
                hintOutTitleLbl->setOpacity(1.f - p);
                if (p >= 1.f) {
                    hintOutTitleLbl->setVisible(false);
                    if (hintTitleLbl)
                        hintTitleLbl->setOpacity(1.f);
                }
            }
            moving |= hintRailPulse.draw(0.f, 0.f, mainRect.w, 48.f);
            const float wantH = min(float(height()), 48.f + hintView->desiredBodyHeight());
            if (fabsf(wantH - mainRect.h) > 0.5f) {
                mainRect.h = wantH;
                mainRect.y = bottom() ? height() - mainRect.h : 0.f;
                if (!pinned && !closing) {
                    vector<InputRect> next{mainRect.input()};
                    if (next != input) {
                        input = next;
                        setInputRegion(input);
                    }
                }
            }
        }
        if (owner.type == Control::Music && host.spectrum) {
            auto &sp = *host.spectrum;
            const bool has = host.mediaView().has;
            const bool enabled = !host.suppressSpectrum && host.config.showAudioSpectrum && has;
            if (sp.beatSerial() != mediaSpectrumBeat) {
                mediaSpectrumBeat = sp.beatSerial();
                if (enabled)
                    mediaSpectrum.triggerWave(micros(), clamp(float(sp.waveDurationMs()), 240.f, 1200.f));
            }
            if (mediaSpectrum.mounted()) {
                const bool glowEnabled =
                    !host.suppressEffects && (host.hostLook ? host.hostLook->halo.a > 0.f : host.config.flashGlow);
                SpectrumParams params;
                params.visible = enabled;
                params.barColor = look.light ? withAlpha(look.accent, .58f) : look.accent;
                params.waveColor = look.tick;
                params.waveStrength = look.light ? 1.f : .55f;
                params.glowColor = spectrumGlowFor(look.accent, paper, look.light, glowEnabled);
                params.edgeAlpha = look.light ? 1.f : .7f;
                const bool needs = mediaSpectrum.update(sp, params);
                moving |= needs || (enabled && (!sp.idle() || sp.pulse() > .001f));
            }
        }
        const Region *hoveredPtr = keyboardMode ? nullptr : hit();
        for (size_t ri = 0; ri < regions.size(); ++ri) {
            auto &h = regions[ri];
            bool parent = !collapsing && !h.column && h.action.type == Action::Submenu && !path.empty() &&
                          path.back() == h.action.id;
            const bool isHover =
                keyboardMode ? (int(ri) == highlightIdx && highlight == h.action) : (hoveredPtr == &h);
            h.level.target(isHover || parent ? 1 : 0);
            moving |= h.level.advance(fast, reduce);
            h.hover->setOpacity(h.level.current);
            if (h.pressNode) {
                h.pressT.target(!reduce && pressed == h.action ? .985f : 1.f);
                moving |= h.pressT.advance(fast, reduce);
                h.pressNode->setScale(h.pressT.current);
            }
            if (h.toggleSw.track && !h.toggleChecked) {
                ui_controls::syncSwitch(h.toggleSw, h.toggleX, h.toggleY, false, look, h.level.current);
            }
            if (h.slider.track) {
                moving |= h.slider.draw(h.pulse, look, reduce || closing);
                continue;
            }
            // Device snapshots can rebuild the scene during the fade. Keep
            // identity and the click clock, not pointers into the old scene.
            // Keep an already-triggered flash alive while closing so dismissing menu
            // rows (layout-mode, settings, remove, tray leaves) visibly confirm clicks.
            if (!reduce && flash == h.action && elapsed(flashStart) < clickFlashDuration) {
                if (!h.pulse.wash)
                    h.pulse.mount(*h.overlay, look, h.radius);
                h.pulse.start = flashStart;
                moving |= h.pulse.draw(h.hover->x(), h.hover->y(), h.rect.w, h.rect.h);
            } else if (h.pulse.start) {
                h.pulse.cancel();
            }
        }
        // Quick TwoLayerPopup.qml + BarPopupHost.qml:
        // Keep the clip frame anchored to the bar edge; translate headerLayer by
        // its own height (49px) and bodyLayer by the full popup height (mainRect.h+1)
        // on the same reveal clock, with zero layer opacity fade and zero delay.
        const float revP = reveal.current;
        const float sign = bottom() ? 1.f : -1.f;
        face->setOpacity(revP > 0.001f ? 1.f : 0.f);
        float frameH = mainRect.h;
        float inX = 0.f, outX = 0.f;
        if (handoff) {
            if (handoffShortened) {
                const float t =
                    reduce || handoffShortDur <= 0.f ? 1.f : unit(elapsed(handoffShortStart) / handoffShortDur);
                handoffT.current = lerp(handoffStartP, 1.f, evalShortCurve(t, handoffShortRatio));
                moving |= t < 1.f;
            } else {
                moving |= handoffT.advance(handoffDur, reduce, Ease::OutCubic);
            }
            const float p = handoffT.current;
            const float cx = lerp(fromX, mainRect.x, p);
            const float cw = lerp(fromW, mainRect.w, p);
            const float ch = lerp(fromH, mainRect.h, p);
            frameH = ch;
            const float cy = bottom() ? height() - ch : mainRect.y;
            place(*face, round(cx), round(cy), round(cw), round(ch));
            // Quick BarPopupMotion.exchangeGeometry: one seam shared by both faces
            // so the outgoing panel pushes out as the incoming panel slides in.
            const float outW = fromFaceW > 0.f ? fromFaceW : fromW;
            const float seamPx = round(handoffDir > 0.f ? (1.f - p) * fromW : p * mainRect.w);
            inX = handoffDir > 0.f ? seamPx : seamPx - mainRect.w;
            outX = handoffDir > 0.f ? seamPx - outW : seamPx;
            if (outBody) {
                const float needH = max(fromBodyH, ch - (fromHasHeader ? 47.f : 0.f));
                outBody->setSize(outW, max(1.f, needH));
            }
            if (bodyLayer) {
                const float needInH = max(bodyHeight(), ch - (hasHeaderLayer ? 47.f : 0.f));
                bodyLayer->setSize(mainRect.w, max(1.f, needInH));
            }
            if (p >= 1.f) {
                handoff = false;
                handoffShortened = false;
                handoffStartP = 0.f;
                clearOutgoing();
                if (bodyLayer)
                    bodyLayer->setSize(mainRect.w, bodyHeight());
                inX = 0.f;
                if (hasPending) {
                    Control next = std::move(pendingOwner);
                    const float nextX = pendingAnchor;
                    const bool nextPin = pendingPin;
                    clearPendingHandoff();
                    if (!closing && !finished) {
                        show(std::move(next), nextX, nextPin);
                        moving = true;
                    }
                }
            }
        } else if (tabSwapping && tabFromH > 0.f) {
            const float ch = lerp(tabFromH, mainRect.h, tabSlide.current);
            frameH = ch;
            const float cy = bottom() ? height() - ch : mainRect.y;
            place(*face, mainRect.x, round(cy), mainRect.w, round(ch));
            const float bh = max(1.f, ch - (hasHeaderLayer ? 47.f : 0.f));
            if (bodyLayer)
                bodyLayer->setSize(mainRect.w, bh);
            if (bodyClip)
                bodyClip->setSize(mainRect.w, max(1.f, bh - bodyClipTop));
        } else {
            place(*face, mainRect.x, mainRect.y, mainRect.w, mainRect.h);
            if (bodyLayer)
                bodyLayer->setSize(mainRect.w, bodyHeight());
            if (bodyClip)
                bodyClip->setSize(mainRect.w, max(1.f, bodyHeight() - bodyClipTop));
        }
        const float headerDy = reduce ? 0.f : sign * 49.f * (1.f - revP);
        const float bodyDy = reduce ? 0.f : sign * (frameH + 1.f) * (1.f - revP);
        const float liveHeaderY = bottom() ? max(0.f, frameH - 48.f) : 0.f;
        if (headerLayer)
            headerLayer->setPosition(round(inX), round(liveHeaderY + headerDy));
        if (outHeader)
            outHeader->setPosition(round(outX), round(liveHeaderY + headerDy));
        if (bodyLayer)
            bodyLayer->setPosition(round(inX), round(bodyBaseY + bodyDy));
        if (outBody)
            outBody->setPosition(round(outX), round(fromBodyY + bodyDy));
        if (sub) {
            const float p = slide.current;
            const float extent = bottom() ? height() - subCurrY : subCurrY + subCurrH;
            const float subDy = reduce ? 0.f : sign * max(mainRect.h, extent) * (1.f - revP);
            const float seamX = round(mainRect.x);
            const float restLocalX = submenuLeft ? (seamX - kMenuW) : 0.f;
            const float hiddenLocalX = submenuLeft ? seamX : -kMenuW;
            const float subBodyVisH = max(1.f, subCurrH - 47.f);
            sub->setOpacity(1.f);
            sub->setSize(kMenuW + 1.f, subCurrH);
            sub->setPosition(round(lerp(hiddenLocalX, restLocalX, p)), round(subCurrY + subDy));
            if (subHeader)
                subHeader->setPosition(0.f, bottom() ? max(0.f, subCurrH - kSubmenuHeaderH) : 0.f);
            if (subBodyLayer)
                subBodyLayer->setSize(kMenuW, subBodyVisH);
            if (subPaneClip)
                subPaneClip->setSize(kMenuW, subBodyVisH);
            if (subScrollThumb) {
                const bool scrollable = subContentLen > subBodyVisH + 0.5f;
                subScrollThumb->setVisible(scrollable);
                if (scrollable) {
                    const bool scrolling = fabsf(scroll[1].to - scroll[1].current) > 0.5f;
                    const float curMax = max(0.f, subContentLen - subBodyVisH);
                    layoutScrollbarThumb(*subScrollThumb, kMenuW, subBodyVisH, subContentLen, scroll[1].current,
                                         curMax, look, scrolling);
                    subScrollThumb->setOpacity(1.f);
                }
            }
            subRect.y = subCurrY;
            subRect.h = subCurrH;
        }
        if (closing && !moving)
            finished = true;
        requestRedraw();
    }
    void onFrameCallbackDone() override {
        if (moving)
            requestUpdate();
    }
    void setPin(bool value) {
        pinned = value;
        input.clear();
        zwlr_layer_surface_v1_set_keyboard_interactivity(role,
                                                         value ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                                                               : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        if (value)
            wl_surface_set_input_region(m_surface, nullptr);
        else
            setInputRegion({});
        wl_surface_commit(m_surface);
    }
    void adjust(const Region &h) {
        auto &a = h.action;
        constexpr float rangePad = 8.f;
        const float sliderFrac = unit((px - (h.rect.x + rangePad)) / max(1.f, h.rect.w - 2.f * rangePad));
        if (a.type == Action::BrightnessSet) {
            int pct = clamp<int>(lround(sliderFrac * 100.f), 1, 100);
            host.setBrightnessPercent(pct);
            return;
        }
        if (a.type == Action::Seek) {
            if (auto p = host.player(); p && p->key == a.key && p->length > 0)
                host.media->seek(llround(unit((px - h.rect.x) / h.rect.w) * p->length));
            return;
        }
        if (a.type == Action::CtxSettingSlider) {
            for (const auto &live : ctxSettingsLive) {
                if (live.spec.settingKey != a.key || live.spec.kind != WidgetControlSpec::Kind::Slider)
                    continue;
                const int lo = live.spec.from, hi = live.spec.to, st = max(1, live.spec.step);
                int val = lo + int(lround(sliderFrac * float(hi - lo) / float(st))) * st;
                val = clamp(val, lo, hi);
                if (val != live.sliderVal)
                    commitCtxSetting(owner.key, owner.instanceKey, a.key, val);
                break;
            }
            return;
        }
        if (auto d = device(*host.audio, a.kind, a.device); d && d->volumeWritable)
            host.audio->setVolume(a.kind, a.device, lround(sliderFrac * 150.f));
    }
    void commitCtxSetting(string_view widgetId, string_view instanceKey, string_view settingKey,
                          const nlohmann::ordered_json &value) {
        if (widgetId.empty() || instanceKey.empty() || settingKey.empty())
            return;
        const string wid(widgetId), ik(instanceKey), sk(settingKey);
        if (host.config.managed) {
            if (host.configLease && host.configLease->ready()) {
                host.configLease->request(
                    ConfigLease::Domain::Settings,
                    [wid, ik, sk, value] {
                        const auto written = ConfigStore::update("settings", [&](nlohmann::ordered_json &doc) {
                            applyWidgetInstanceSetting(doc, wid, ik, sk, value);
                        });
                        if (written.ok)
                            trace("config_write", "domain=settings ok=1 widget=%s key=%s", ik.c_str(), sk.c_str());
                        return written.ok;
                    },
                    [] {});
            }
            return;
        }
        const auto written = ConfigStore::update("settings", [&](nlohmann::ordered_json &doc) {
            applyWidgetInstanceSetting(doc, wid, ik, sk, value);
        });
        if (written.ok) {
            trace("config_write", "domain=settings ok=1 widget=%s key=%s via=standalone", ik.c_str(), sk.c_str());
            if (host.onStandaloneConfigChanged)
                host.onStandaloneConfigChanged();
        } else {
            trace("config_write_failed", "domain=settings error=%s widget=%s key=%s", written.error.c_str(),
                  ik.c_str(), sk.c_str());
        }
    }
    void commitCtxAddWidget(string_view widgetId, int section) {
        const string wid(widgetId);
        if (host.config.managed)
            return;
        string createdKey;
        const auto written = ConfigStore::update("layout", [&](nlohmann::ordered_json &doc) {
            createdKey = applyAddWidget(doc, wid, section);
        });
        if (!written.ok) {
            trace("config_write_failed", "domain=layout error=%s action=add-widget id=%s", written.error.c_str(),
                  wid.c_str());
            return;
        }
        if (!createdKey.empty() && isInstanceScopedWidget(wid)) {
            ConfigStore::update("settings", [&](nlohmann::ordered_json &doc) {
                seedWidgetInstanceDefaults(doc, wid, createdKey);
            });
        }
        trace("config_write", "domain=layout ok=1 action=add-widget key=%s section=%d via=standalone",
              createdKey.c_str(), section);
        if (host.onStandaloneConfigChanged)
            host.onStandaloneConfigChanged();
    }
    void commitCtxRemoveWidget(string_view instanceKey) {
        const string ik(instanceKey);
        const auto written = ConfigStore::update("layout", [&](nlohmann::ordered_json &doc) {
            applyRemoveWidget(doc, ik);
        });
        if (!written.ok) {
            trace("config_write_failed", "domain=layout error=%s action=remove key=%s", written.error.c_str(),
                  ik.c_str());
            return;
        }
        ConfigStore::update("settings", [&](nlohmann::ordered_json &doc) {
            removeWidgetInstanceSettings(doc, ik);
        });
        trace("config_write", "domain=layout ok=1 action=remove key=%s via=standalone", ik.c_str());
        if (host.onStandaloneConfigChanged)
            host.onStandaloneConfigChanged();
    }
    void invoke(Action a, int level) {
        flash = a;
        flashStart = micros();
        requestUpdate();
        switch (a.type) {
        case Action::Notice:
            clickNotice(*host.notices, a.device, CardHit::Kind(a.id), a.key, true);
            break;
        case Action::Clear:
            host.notices->clear();
            break;
        case Action::Dnd:
            host.notices->setDnd(!host.notices->dnd);
            break;
        case Action::Mark:
            host.notices->markRead();
            break;
        case Action::Track:
            host.media->select(a.key);
            break;
        case Action::Transport:
            if (a.id < 0)
                host.media->previous();
            else if (a.id > 0)
                host.media->next();
            else
                host.media->playPause();
            break;
        case Action::Seek:
            break;
        case Action::MediaPin: {
            const bool unpin = a.id != 0 || (!host.media->pinned.empty() && host.media->pinned == a.key);
            host.media->pin(unpin ? "" : a.key);
            break;
        }
        case Action::Dismiss:
            host.dismissPopups();
            break;
        case Action::Submenu:
            branch(a.id, level);
            break;
        case Action::Menu: {
            const string key = activeTrayKey();
            if (key.empty() || !host.tray)
                break;
            const Tray::Entry *entry = findTrayEntry(host.tray->menu, a.id);
            host.tray->click(key, a.id);
            if (level > 0 && !path.empty() && !reduce) {
                // Quick BarTrayMenuContent leafDismissPending: retract submenu first, then close host.
                leafDismissPending = true;
                branch(-1, 0);
            } else if (level == 0 && entry && entry->isToggle()) {
                // Root toggle keeps the menu open so multiple flags can be flipped.
                break;
            } else {
                host.dismissPopups();
            }
            break;
        }
        case Action::TrayIcon:
            host.click({Control::Item, a.key}, anchor, BTN_LEFT);
            break;
        case Action::TrayMenu:
            trace("tray_menu", "key=%s", a.key.c_str());
            host.click({Control::Item, a.key}, anchor, BTN_RIGHT);
            break;
        case Action::TrayPin:
            toggleTrayPinned(a.key);
            break;
        case Action::DrawerRow:
            if (auto *it = host.item(a.key)) {
                if (it->menuOnly && it->hasMenu) {
                    invoke({Action::DrawerOpenMenu, 0, Audio::Output, 0, a.key}, 0);
                } else if (host.tray) {
                    host.tray->activate(a.key, false);
                    host.dismissPopups();
                }
            }
            break;
        case Action::DrawerOpenMenu:
            if (auto *it = host.item(a.key); it && it->hasMenu) {
                drawerMenuKey = a.key;
                heldTrayKey.clear();
                heldTrayHeight = 0.f;
                resetSubmenuState();
                scroll[0].jump(0.f);
                if (host.tray)
                    host.tray->openMenu(a.key, 0);
                setPin(true);
                beginDrawerPageSwap("menu", 1.f, drawerTargetH);
            }
            break;
        case Action::DrawerBack:
            resetSubmenuState();
            scroll[0].jump(0.f);
            if (host.tray)
                host.tray->openMenu("");
            setPin(!openedAsHover);
            beginDrawerPageSwap("", -1.f, drawerTargetH);
            break;
        case Action::Device:
            host.audio->setDefault(a.kind, a.device);
            break;
        case Action::Mute:
            if (auto d = device(*host.audio, a.kind, a.device))
                host.audio->setMuted(a.kind, a.device, !d->muted);
            break;
        case Action::Prev:
        case Action::Next:
        case Action::Today:
            monthOffset =
                a.type == Action::Today ? 0 : clamp(monthOffset + (a.type == Action::Prev ? -1 : 1), -1200, 1200);
            if (a.type == Action::Today)
                selectedDate.clear();
            refresh();
            break;
        case Action::SelectDay:
            if (!a.key.empty()) {
                selectedDate = a.key;
                refresh();
            }
            break;
        case Action::ToggleEvent:
            if (host.config.managed && !a.key.empty())
                sendHost("calendar-toggle:" + encodeToken(a.key));
            break;
        case Action::WeatherRefresh:
            if (host.config.managed)
                sendHost("weather-refresh");
            break;
        case Action::Volume:
        case Action::BrightnessSet:
            break;
        case Action::ScreenshotAction: {
            wl_output *out = targetOutput();
            const string act = a.key;
            host.dismissPopups(true);
            if (act == "settings") {
                host.openLeftSidebar("settings", -1, out);
            } else if (host.onScreenshotAction) {
                host.onScreenshotAction(act, out);
            }
            break;
        }
        case Action::LidToggle:
            if (host.config.managed)
                sendHost("lid-toggle");
            else if (host.standalone)
                host.standalone->toggleLid();
            break;
        case Action::EnergyFold:
            flyoutEnergyOpen = !flyoutEnergyOpen;
            flyoutEnergySlide.target(flyoutEnergyOpen ? 1.f : 0.f);
            refresh();
            break;
        case Action::EnergyModeSet:
        case Action::EnergyOptionToggle:
            if (!host.config.managed && !a.key.empty()) {
                flyoutPowerError.clear();
                bool changed = false;
                auto written = ConfigStore::update("settings", [&](nlohmann::ordered_json &doc) {
                    changed = a.type == Action::EnergyModeSet
                                  ? power_policy::applyEnergyModeUpdate(doc, a.key)
                                  : power_policy::applyEnergyOptionToggle(doc, a.key);
                });
                if (!written.ok || !changed) {
                    flyoutPowerError = "未能保存节能设置";
                } else if (host.onStandaloneConfigChanged) {
                    host.onStandaloneConfigChanged();
                }
                refresh();
            }
            break;
        case Action::PowerProfileSet:
            if (!host.config.managed && host.standalone && !a.key.empty())
                host.standalone->setPowerProfile(a.key);
            break;
        case Action::WifiToggle:
            if (host.config.managed)
                sendHost("wifi-toggle");
            else if (host.standalone)
                host.standalone->toggleWifi();
            break;
        case Action::WifiScan:
            if (host.config.managed)
                sendHost("wifi-scan");
            else if (host.standalone)
                host.standalone->scanWifi();
            break;
        case Action::WifiConnect:
            if (a.id == 1 && !a.key.empty() && !host.config.managed) {
                wifiPromptSsid = a.key;
                wifiPassword.clear();
                setPin(true);
                refresh();
                break;
            }
            if (host.config.managed && !a.key.empty())
                sendHost("wifi-connect:" + encodeToken(a.key));
            else if (host.standalone && !a.key.empty())
                host.standalone->connectWifi(a.key);
            break;
        case Action::WifiPasswordSubmit:
            if (!wifiPromptSsid.empty() && !wifiPassword.empty()) {
                if (host.standalone)
                    host.standalone->connectWifi(wifiPromptSsid, wifiPassword);
                wifiPromptSsid.clear();
                wifiPassword.clear();
                refresh();
            }
            break;
        case Action::WifiPasswordCancel:
            wifiPromptSsid.clear();
            wifiPassword.clear();
            refresh();
            break;
        case Action::WifiDisconnect:
            if (host.config.managed && !a.key.empty())
                sendHost("wifi-disconnect:" + encodeToken(a.key));
            else if (host.standalone && !a.key.empty())
                host.standalone->disconnectWifi(a.key);
            break;
        case Action::BtToggle:
            if (host.config.managed)
                sendHost("bt-toggle");
            else if (host.standalone)
                host.standalone->toggleBluetooth();
            break;
        case Action::BtScan:
            if (host.config.managed)
                sendHost("bt-scan");
            else if (host.standalone)
                host.standalone->scanBluetooth();
            break;
        case Action::BtDevice:
            if (host.config.managed && !a.key.empty())
                sendHost("bt-device:" + encodeToken(a.key));
            else if (host.standalone && !a.key.empty())
                host.standalone->toggleBluetoothDevice(a.key);
            break;
        case Action::OpenSidebar:
            if (!a.key.empty()) {
                if (host.config.managed) {
                    host.dismiss();
                    sendHost("sidebar:" + a.key);
                } else {
                    host.openSidebar(a.key, output);
                }
            }
            break;
        case Action::AudioTab:
            if (audioTab != clamp(a.id, 0, 2)) {
                const int next = clamp(a.id, 0, 2);
                tabSlideSign = next >= audioTab ? 1.f : -1.f;
                audioTab = next;
                captureOutgoingTab = !reduce;
                tabSlide.jump(reduce ? 1.f : 0.f);
                tabSlide.target(1.f);
                scroll[0].jump(0);
                refresh();
            }
            break;
        case Action::BtTab:
            if (btTab != clamp(a.id, 0, 1)) {
                const int next = clamp(a.id, 0, 1);
                tabSlideSign = next >= btTab ? 1.f : -1.f;
                btTab = next;
                captureOutgoingTab = !reduce;
                tabSlide.jump(reduce ? 1.f : 0.f);
                tabSlide.target(1.f);
                scroll[0].jump(0);
                if (btTab == 1 && !host.devices.bluetooth.scanning && host.standalone)
                    host.standalone->scanBluetooth();
                refresh();
            }
            break;
        case Action::NetTab:
            if (netTab != clamp(a.id, 0, 1)) {
                const int next = clamp(a.id, 0, 1);
                tabSlideSign = next >= netTab ? 1.f : -1.f;
                netTab = next;
                captureOutgoingTab = !reduce;
                tabSlide.jump(reduce ? 1.f : 0.f);
                tabSlide.target(1.f);
                scroll[0].jump(0);
                refresh();
            }
            break;
        case Action::StreamRoute:
            if (host.audio && a.device && a.id > 0)
                host.audio->moveStream(a.device, uint32_t(a.id));
            break;
        case Action::CtxPage:
            beginCtxPageSwap(a.key, float(a.id < 0 ? -1 : 1));
            break;
        case Action::CtxAddWidget:
            commitCtxAddWidget(a.key, a.id);
            break;
        case Action::CtxSettingToggle: {
            const auto cur = readWidgetSettingValue(owner.key, owner.instanceKey, a.key);
            const bool next = !(cur.is_boolean() && cur.get<bool>());
            commitCtxSetting(owner.key, owner.instanceKey, a.key, next);
            break;
        }
        case Action::CtxSettingSlider:
            break;
        case Action::CtxSettingSwatch: {
            if (const auto *def = widgetDefinition(owner.key)) {
                for (const auto &spec : def->controls) {
                    if (spec.settingKey == a.key && a.id >= 0 && size_t(a.id) < spec.options.size()) {
                        commitCtxSetting(owner.key, owner.instanceKey, a.key, string(spec.options[size_t(a.id)].value));
                        break;
                    }
                }
            }
            break;
        }
        case Action::CtxSettingChoiceHead:
            ctxChoiceOpen[a.key] = !ctxChoiceOpen[a.key];
            refresh();
            break;
        case Action::CtxSettingChoiceOpt: {
            if (const auto *def = widgetDefinition(owner.key)) {
                for (const auto &spec : def->controls) {
                    if (spec.settingKey == a.key && a.id >= 0 && size_t(a.id) < spec.options.size()) {
                        ctxChoiceOpen[a.key] = false;
                        commitCtxSetting(owner.key, owner.instanceKey, a.key, string(spec.options[size_t(a.id)].value));
                        refresh();
                        break;
                    }
                }
            }
            break;
        }
        case Action::CtxSettingReset: {
            const auto defs = widgetDefaults(owner.key);
            if (auto it = defs.find(a.key); it != defs.end())
                commitCtxSetting(owner.key, owner.instanceKey, a.key, *it);
            break;
        }
        case Action::ContextAction:
            if (host.config.managed && !a.key.empty()) {
                host.dismiss();
                const string line = "bar-context:" + a.key + ":" + to_string(a.id) + ":" + to_string(a.device);
                const bool move = a.key == "move-left" || a.key == "move-right" || a.key == "move-section";
                if (move && host.configLease && host.configLease->ready() &&
                    layoutActionPossible(a.id, int(a.device), a.key, owner.instanceKey)) {
                    const int section = a.id, index = int(a.device);
                    const string action = a.key, ik = owner.instanceKey;
                    if (host.configLease->request(
                            ConfigLease::Domain::Layout,
                            [section, index, action, ik] {
                                const auto written = ConfigStore::update("layout", [&](nlohmann::ordered_json &doc) {
                                    applyLayoutAction(doc, section, index, action, ik);
                                });
                                if (written.ok)
                                    trace("config_write", "domain=layout ok=1 created=%d backup=%d action=%s",
                                          written.created ? 1 : 0, written.backup.empty() ? 0 : 1, action.c_str());
                                else
                                    trace("config_write_failed", "domain=layout error=%s", written.error.c_str());
                                return written.ok;
                            },
                            [line] { sendHost(line); }))
                        break;
                }
                sendHost(line);
            } else if (!host.config.managed && !a.key.empty()) {
                if (a.key == "layout-mode") {
                    const bool cur = host.isLayoutMode ? host.isLayoutMode() : false;
                    if (host.onSetLayoutMode)
                        host.onSetLayoutMode(!cur);
                    host.dismissPopups();
                    break;
                }
                if (a.key == "shell-settings" || a.key == "open-settings") {
                    hide();
                    host.openLeftSidebar("settings", -1, output);
                    break;
                }
                if (a.key == "wallpaper-switcher") {
                    hide();
                    host.openLeftSidebar("wallpaper", -1, output);
                    break;
                }
                if (a.key == "system-control") {
                    hide();
                    host.openLeftSidebar("system", -1, output);
                    break;
                }
                if (a.key == "remove") {
                    const string ik = owner.instanceKey;
                    host.dismissPopups();
                    if (!ik.empty())
                        commitCtxRemoveWidget(ik);
                    break;
                }
                const bool move = a.key == "move-left" || a.key == "move-right" || a.key == "move-section";
                if (move && layoutActionPossible(a.id, int(a.device), a.key, owner.instanceKey)) {
                    const int section = a.id, index = int(a.device);
                    const string action = a.key, ik = owner.instanceKey;
                    const auto written = ConfigStore::update("layout", [&](nlohmann::ordered_json &doc) {
                        applyLayoutAction(doc, section, index, action, ik);
                    });
                    if (written.ok) {
                        trace("config_write", "domain=layout ok=1 created=%d backup=%d action=%s key=%s via=standalone",
                              written.created ? 1 : 0, written.backup.empty() ? 0 : 1, action.c_str(), ik.c_str());
                        if (host.onStandaloneConfigChanged)
                            host.onStandaloneConfigChanged();
                        refresh();
                    } else {
                        trace("config_write_failed", "domain=layout error=%s action=%s via=standalone",
                              written.error.c_str(), action.c_str());
                    }
                }
            }
            break;
        case Action::FocusWindow:
            if (host.onFocusWindow && !a.key.empty()) {
                try {
                    host.onFocusWindow(stoull(a.key));
                } catch (...) {
                }
            }
            break;
        }
    }
    void step(Action a, int direction) {
        if (a.type == Action::BrightnessSet) {
            const auto &b = host.devices.brightness;
            int cur = b.known && b.percent >= 0 ? b.percent : host.status.brightness;
            if (cur >= 0)
                host.setBrightnessPercent(clamp(cur + direction * b.step, 1, 100));
            return;
        }
        if (a.type == Action::CtxSettingSlider) {
            for (const auto &live : ctxSettingsLive) {
                if (live.spec.settingKey != a.key || live.spec.kind != WidgetControlSpec::Kind::Slider)
                    continue;
                const int lo = live.spec.from, hi = live.spec.to, st = max(1, live.spec.step);
                const int val = clamp(live.sliderVal + direction * st, lo, hi);
                if (val != live.sliderVal)
                    commitCtxSetting(owner.key, owner.instanceKey, a.key, val);
                break;
            }
            return;
        }
        if (auto d = device(*host.audio, a.kind, a.device); d && d->volumeWritable)
            host.audio->setVolume(a.kind, a.device, clamp(d->volume + direction * host.config.volumeStep, 0, 150));
    }

  public:
    Control owner;
    bool pinned = false, openedAsHover = false, partialRetract = false, closing = false, finished = false;
    wl_output *targetOutput() const { return output; }
    float anchorX() const { return anchor - host.config.margin; }
    Flyout(Controls &c, WaylandConnection &w, RenderContext &context, wl_output *target = nullptr)
        : Surface(w), host(c), output(target) {
        setRenderContext(&context);
        setSceneRoot(&root);
        setHoldFirstFrameForPendingContent(false);
        setPrepareFrameCallback([this](bool, bool) { prepare(); });
        setConfigureCallback([this](uint32_t w, uint32_t h) {
            trace("popup_configure", "width=%u height=%u scale=%.3f", w, h, effectiveBufferScale());
            refresh();
        });
        setScaleChangedCallback([this](float) { refresh(); });
    }
    ~Flyout() override {
        if ((owner.type == Control::Item || (owner.type == Control::Drawer && !drawerMenuKey.empty())) && host.tray)
            host.tray->openMenu("");
        setSceneRoot(nullptr);
        m_connection.unregisterSurface(m_surface);
        if (role)
            zwlr_layer_surface_v1_destroy(role);
    }
    bool initialize() override {
        if (!createWlSurface())
            return false;
        // Keep popup/window-hint below the bar and launcher (LAYER_OVERLAY), matching
        // Quick BarPopupHost.qml (WlrLayer.Top). Per-output on Niri.
        role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                     ZWLR_LAYER_SHELL_V1_LAYER_TOP, "afloat-native-controls");
        if (!role)
            return false;
        static const zwlr_layer_surface_v1_listener listener{
            [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
                zwlr_layer_surface_v1_ack_configure(s, serial);
                static_cast<Flyout *>(p)->onConfigure(w, h);
            },
            [](void *p, zwlr_layer_surface_v1 *) { static_cast<Flyout *>(p)->finished = true; }};
        zwlr_layer_surface_v1_add_listener(role, &listener, this);
        zwlr_layer_surface_v1_set_size(role, 0, 0);
        zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                   ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                                   ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_exclusive_zone(role, -1);
        int edge = host.config.height + host.config.margin;
        zwlr_layer_surface_v1_set_margin(role, bottom() ? 0 : edge, 0, bottom() ? edge : 0, 0);
        setRunning(true);
        return true;
    }
    static float evalShortCurve(float t, float ratio) {
        t = unit(t);
        const float mt = 1.f - t;
        return 3.f * mt * mt * t * ratio + 3.f * mt * t * t + t * t * t;
    }
    void clearPendingHandoff() {
        hasPending = false;
        pendingOwner = {};
    }
    void restoreHandoffClock() {
        if (!handoffShortened)
            return;
        const float p = unit(handoffT.current);
        handoffShortened = false;
        handoffStartP = 0.f;
        handoffDur = max(1.f, handoffBaseDur * cbrtf(max(0.f, 1.f - p)));
        handoffT.from = p;
        handoffT.to = 1.f;
        handoffT.start = micros();
    }
    void cancelPending() {
        if (!hasPending)
            return;
        clearPendingHandoff();
        restoreHandoffClock();
        requestUpdate();
    }
    bool isPendingHint() const { return hasPending && pendingOwner.type == Control::Hint; }
    void show(Control c, float x, bool pin) {
        if (owner == c && closing && !finished) {
            // Interrupted close on the same popup (e.g. re-hovering tray menu):
            // reverse in place from reveal.current (and preserve submenu state).
            if (hasPending) {
                clearPendingHandoff();
                restoreHandoffClock();
            }
            closing = false;
            partialRetract = false;
            reveal.target(1);
            anchor = x + host.config.margin;
            openedAsHover = !pin;
            setPin(pin);
            trace("popup_resume", "type=%d reveal=%.3f anchor=%.0f", int(owner.type), reveal.current, anchor);
            requestUpdate();
            return;
        }
        if (owner == c && !closing && !finished && hasPending) {
            clearPendingHandoff();
            restoreHandoffClock();
            trace("popup_handoff_cancel", "type=%d", int(owner.type));
        }
        const bool reviveClosing = closing && !finished && reveal.current > 0.001f;
        if (owner != c && handoff && !finished && !reduce && (!closing || reviveClosing)) {
            const float p = unit(handoffT.current);
            const float rem = max(0.f, 1.f - p);
            if (rem > 0.001f) {
                // Quick BarPopupHost.qml: while an exchange is already in flight,
                // keep both faces intact, shorten the active leg ONCE with
                // continuous velocity, and queue the latest target to glide next.
                if (hasPending && pendingOwner == c) {
                    pendingAnchor = x;
                    pendingPin = pin;
                } else {
                    pendingOwner = std::move(c);
                    pendingAnchor = x;
                    pendingPin = pin;
                    hasPending = true;
                }
                if (reviveClosing) {
                    closing = false;
                    partialRetract = false;
                    reveal.target(1);
                }
                if (!handoffShortened) {
                    const float outgoing = handoffBaseDur * cbrtf(rem);
                    const float dur = max(1.f, min(outgoing, fast * rem));
                    handoffShortened = true;
                    handoffStartP = p;
                    handoffShortDur = dur;
                    handoffShortRatio = outgoing > 0.f ? min(1.f, dur / outgoing) : 1.f;
                    handoffShortStart = micros();
                }
                trace("popup_handoff_queue", "type=%d p=%.3f dur=%.0f revive=%d", int(pendingOwner.type), p,
                      handoffShortDur, reviveClosing ? 1 : 0);
                requestUpdate();
                return;
            }
            handoff = false;
            handoffShortened = false;
            handoffStartP = 0.f;
            clearPendingHandoff();
            clearOutgoing();
        }
        if (owner != c || closing) {
            path.clear();
            regions.clear();
            flash.reset();
            collapsing = false;
            slide.jump(0);
            for (auto &s : scroll)
                s.jump(0);
            pressed.reset();
            drag.reset();
            highlight.reset();
            keyboardMode = false;
            monthOffset = 0;
            selectedDate.clear();
            clockDue = 0;
            audioTab = 0;
            btTab = 0;
            netTab = 0;
            tabTrail = {};
            tabSlide.jump(1.f);
            captureOutgoingTab = false;
            tabSwapping = false;
            outTabContents = nullptr;
            wifiPromptSsid.clear();
            wifiPassword.clear();
            leafDismissPending = false;
            popClockInit = false;
            hoveredParent = -1;
            submenuDue = 0;
            mediaSpectrum.clearWave();
            mediaSpectrumBeat = 0;
            hintView.reset();
            hintTitleLbl = hintOutTitleLbl = hintSummaryLbl = nullptr;
            hintTitleText.clear();
            hintSummaryText.clear();
            hintTitleFade.jump(1.f);
            hintRailPulse = {};
            hintLastBindToken = c.type == Control::Hint && host.hint.bindToken == 0 ? 0 : hintLastBindToken;
            resetSubmenuState();
            resetDrawerState();
            heldTrayKey.clear();
            heldTrayHeight = 0.f;
            ctxTargetKey.clear();
            resetCtxMenuState();
            if (host.tray && (owner.type == Control::Item || owner.type == Control::Drawer || c.type == Control::Item))
                host.tray->openMenu(c.type == Control::Item ? c.key : "");
            // A far hover hop outlives the 100ms leave grace, so the old panel
            // is already retracting when the new target lands. While it is
            // still visible, exchange into the new panel (QML isExiting
            // replacement) instead of jump(0)-recreating it at the new anchor.
            const bool seamSwitch = face && owner.type != Control::None && owner != c && !reduce
                                    && (!closing || reviveClosing);
            if (seamSwitch) {
                fromX = handoff ? face->x() : mainRect.x;
                fromW = handoff ? face->width() : mainRect.w;
                fromH = handoff ? face->height() : mainRect.h;
                const float nextAnchor = x + host.config.margin;
                const float fromCenter = fromX + fromW * 0.5f;
                handoffDir = nextAnchor >= fromCenter ? 1.f : -1.f;
                // Far hops must glide, not streak: stretch the seam clock with
                // anchor travel, capped so the arriving panel stays responsive.
                handoffBaseDur = clamp(page + fabsf(nextAnchor - fromCenter) * 0.25f, page, 2.f * page);
                handoffDur = handoffBaseDur;
                handoffShortened = false;
                handoffStartP = 0.f;
                clearPendingHandoff();
                handoff = true;
                captureOutgoing = true;
                handoffT.jump(0);
                handoffT.target(1);
                if (reviveClosing) {
                    partialRetract = false;
                    reveal.target(1);
                    trace("popup_handoff_revive", "type=%d reveal=%.3f from_x=%.0f to_anchor=%.0f dur=%.0f",
                          int(c.type), reveal.current, fromX, nextAnchor, handoffDur);
                } else {
                    trace("popup_handoff", "from=%d to=%d from_x=%.0f to_anchor=%.0f dur=%.0f", int(owner.type),
                          int(c.type), fromX, nextAnchor, handoffDur);
                }
            } else {
                handoff = false;
                handoffShortened = false;
                handoffStartP = 0.f;
                clearPendingHandoff();
                captureOutgoing = false;
                clearOutgoing();
                partialRetract = false;
                reveal.jump(0);
                reveal.target(1);
            }
            owner = std::move(c);
            flash.reset();
            flashStart = 0;
        }
        anchor = x + host.config.margin;
        closing = finished = false;
        openedAsHover = !pin;
        setPin(pin);
        trace("popup_open", "type=%d pinned=%d anchor=%.0f", int(owner.type), pin, anchor);
        refresh();
    }
    void hide() {
        if (closing)
            return;
        if (hasPending) {
            clearPendingHandoff();
            restoreHandoffClock();
        }
        closing = true;
        submenuDue = 0;
        drag.reset();
        pressed.reset();
        setPin(false);
        // Quick BarPopupHost.qml retractPartialReveal: abandoning a mid-open reveal
        // uses OutCubic from the current progress instead of InQuad's dead head.
        partialRetract = reveal.current > 0.001f && reveal.current < 0.999f;
        reveal.target(0);
        trace("popup_closing", "reveal=%.3f partial=%d", reveal.current, partialRetract ? 1 : 0);
        requestUpdate();
    }
    void refresh() {
        dirty = true;
        requestUpdate();
    }
    void notifyClockRollover(clock_easter::Tier tier) {
        if (!closing && owner.type == Control::Calendar)
            triggerCalendarRollover(tier);
    }
    bool keepsContextOpen() const {
        return !closing && owner.type == Control::Context && (ctxPage == "add-widget" || ctxPage == "move");
    }
    void refreshOrSyncContext() {
        if (owner.type == Control::Context && !dirty && ctxPage == "widget-settings")
            syncContextSettingsInPlace();
        else
            refresh();
    }
    void updateHintInPlace(const WindowHintState &next) {
        if (owner.type != Control::Hint || !hintView || !hintView->mounted() || dirty) {
            refresh();
            return;
        }
        auto &r = renderTarget().renderer();
        hintView->setBarHeight(host.config.height);
        hintView->setHint(next, &r, look, reduce);
        if (next.bindToken > 0 && next.bindToken != hintLastBindToken) {
            hintLastBindToken = next.bindToken;
            hintRailPulse.restart(reduce);
        }
        const string titleText = next.title.empty() ? "概览" : next.title;
        syncHintHeaderText(r, mainRect.w, titleText, next.summary, true);
        requestUpdate();
    }
    long long due() const {
        long long next = submenuDue;
        if (!closing && owner.type == Control::Calendar && clockDue && (!next || clockDue < next))
            next = clockDue;
        return next;
    }
    void tick() {
        if (submenuDue && micros() >= submenuDue) {
            submenuDue = 0;
            if (collapsing || hoveredParent != (path.empty() ? -1 : path.back()))
                branch(hoveredParent, 0);
        }
        if (!closing && owner.type == Control::Calendar && clockDue && micros() >= clockDue) {
            gint64 sec = g_get_real_time() / G_USEC_PER_SEC;
            clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
            if (sec != lastClockSec) {
                lastClockSec = sec;
                g_autoptr(GDateTime) now = g_date_time_new_now_local();
                char buf[16];
                snprintf(buf, sizeof(buf), "%04d-%02d-%02d", g_date_time_get_year(now), g_date_time_get_month(now),
                         g_date_time_get_day_of_month(now));
                if (popClockDateKey != buf) {
                    const auto tier = clock_easter::detectRolloverKey(popClockDateKey, buf);
                    if (tier != clock_easter::Tier::None && micros() - host.clockRollover.startedUs > 2000000LL)
                        host.triggerClockRollover(tier);
                    else
                        refresh();
                } else {
                    syncPopClock(false);
                    requestUpdate();
                }
            }
        }
    }
    void keyboard(const KeyboardEvent &e) {
        if (!e.pressed || !pinned || closing)
            return;
        if (!wifiPromptSsid.empty() && owner.type == Control::Network) {
            if (e.sym == XKB_KEY_Escape) {
                wifiPromptSsid.clear();
                wifiPassword.clear();
                refresh();
                return;
            }
            if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter) {
                invoke({Action::WifiPasswordSubmit}, 0);
                return;
            }
            if (e.sym == XKB_KEY_BackSpace) {
                if (!wifiPassword.empty()) {
                    while (!wifiPassword.empty() && (static_cast<unsigned char>(wifiPassword.back()) & 0xC0) == 0x80)
                        wifiPassword.pop_back();
                    if (!wifiPassword.empty())
                        wifiPassword.pop_back();
                    refresh();
                }
                return;
            }
            char utf8[16]{};
            int n = xkb_keysym_to_utf8(e.sym, utf8, sizeof(utf8));
            if (n > 1 && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f && wifiPassword.size() < 128) {
                wifiPassword.append(utf8, size_t(n - 1));
                refresh();
            }
            return;
        }
        if (e.sym == XKB_KEY_Escape || e.sym == XKB_KEY_Left) {
            if (owner.type == Control::Context && !ctxPage.empty()) {
                beginCtxPageSwap("", -1.f);
            } else if (!path.empty() && !collapsing) {
                hoveredParent = -1;
                branch(-1, 0);
            } else if (owner.type == Control::Drawer && drawerPage == "menu") {
                invoke({Action::DrawerBack}, 0);
            } else
                host.dismissPopups();
            return;
        }
        if (regions.empty())
            return;
        int i = (highlightIdx >= 0 && highlightIdx < int(regions.size()) && regions[highlightIdx].action == highlight)
                    ? highlightIdx
                    : 0;
        if (regions[i].action != highlight) {
            for (i = 0; i < int(regions.size()); ++i)
                if (regions[i].action == highlight)
                    break;
        }
        if (e.sym == XKB_KEY_Down || e.sym == XKB_KEY_Up || e.sym == XKB_KEY_Tab) {
            int direction = e.sym == XKB_KEY_Up ? -1 : 1;
            int count = regions.size();
            i = i == count ? (direction == 1 ? 0 : count - 1) : (i + count + direction) % count;
            auto &h = regions[i];
            highlight = h.action;
            highlightIdx = i;
            keyboardMode = true;
            submenuDue = 0;
            auto bounds = h.column ? subRect : mainRect;
            auto &s = scroll[h.column];
            if (h.action.type != Action::Dismiss) {
                float dy = h.rect.y - bounds.y;
                float correction = min(0.f, dy - (h.column ? 0 : 48)) + max(0.f, dy + h.rect.h - bounds.h);
                s.target(clamp(s.current + correction, 0.f, maxScroll[h.column]));
            }
            requestUpdate();
        } else if (i < int(regions.size())) {
            auto &h = regions[i];
            if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter || e.sym == XKB_KEY_space ||
                (e.sym == XKB_KEY_Right && h.action.type == Action::Submenu))
                invoke(h.action, h.column);
            else if ((h.action.type == Action::Volume || h.action.type == Action::BrightnessSet) &&
                     (e.sym == XKB_KEY_plus || e.sym == XKB_KEY_minus))
                step(h.action, e.sym == XKB_KEY_plus ? 1 : -1);
        }
    }
    void pointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        if (closing)
            return;
        px = e.sx;
        py = e.sy;
        keyboardMode = false;
        if (e.type == P::Leave) {
            px = py = -1;
            host.inside(false);
            hoveredParent = -2;
            pressed.reset();
            drag.reset();
            submenuDue = 0;
            highlight.reset();
            if (owner.type == Control::Hint && hintView && hintView->mounted())
                hintView->pointerLeave();
            requestUpdate();
            return;
        }
        if (e.type == P::Enter || (e.type == P::Motion && owner.type != Control::Hint))
            host.inside(true);
        if (owner.type == Control::Hint && hintView && hintView->mounted()) {
            const float bx = px - mainRect.x;
            const float by = py - (mainRect.y + bodyBaseY);
            bool needUpdate = false;
            if (e.type == P::Motion || e.type == P::Enter) {
                needUpdate = hintView->pointerMove(bx, by);
            } else if (e.type == P::Button) {
                if (e.pressed && !mainRect.contains(px, py)) {
                    host.dismissPopups();
                    return;
                }
                needUpdate = hintView->pointerButton(bx, by, e.button, e.pressed);
            } else if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
                if (e.time && e.time == lastWheel)
                    return;
                lastWheel = e.time;
                const float deltaY = e.axisValue120 ? (-float(e.axisValue120) / 120.f * 40.f) : (-float(e.axisValue) * 4.f);
                if (deltaY != 0.f)
                    needUpdate = hintView->pointerWheel(bx, by, deltaY, reduce);
            }
            if (needUpdate)
                requestUpdate();
            return;
        }
        auto h = hit();
        if (e.type == P::Button) {
            if (e.pressed && !mainRect.contains(px, py) && !subRect.contains(px, py) && !bridgeRect.contains(px, py)) {
                host.dismissPopups();
                return;
            }
            if (e.button == BTN_RIGHT) {
                if (e.pressed && h) {
                    if (h->action.type == Action::DrawerRow || h->action.type == Action::DrawerOpenMenu) {
                        if (auto *it = host.item(h->action.key); it && it->hasMenu)
                            invoke({Action::DrawerOpenMenu, 0, Audio::Output, 0, h->action.key}, h->column);
                    } else if (h->action.type == Action::TrayIcon || h->action.type == Action::TrayMenu) {
                        invoke({Action::TrayMenu, 0, Audio::Output, 0, h->action.key}, h->column);
                    }
                }
                return;
            }
            if (e.button == BTN_MIDDLE) {
                if (e.pressed && h && (h->action.type == Action::TrayIcon || h->action.type == Action::DrawerRow) &&
                    host.tray) {
                    host.tray->activate(h->action.key, true);
                    host.dismissPopups();
                }
                return;
            }
            if (e.button != BTN_LEFT)
                return;
            if (e.pressed) {
                if (h) {
                    pressed = h->action;
                    if (h->action.type == Action::Volume || h->action.type == Action::Seek ||
                        h->action.type == Action::BrightnessSet || h->action.type == Action::CtxSettingSlider) {
                        drag = *h;
                        adjust(*h);
                    }
                }
            } else {
                if (drag)
                    adjust(*drag);
                else if (h && pressed == h->action)
                    invoke(h->action, h->column);
                drag.reset();
                pressed.reset();
            }
        } else if (drag && e.type == P::Motion)
            adjust(*drag);
        else if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
            auto delta = e.axisValue120 ? e.axisValue120 : e.axisValue;
            if (!delta || (e.time && e.time == lastWheel))
                return;
            lastWheel = e.time;
            if (h && (h->action.type == Action::Volume || h->action.type == Action::BrightnessSet))
                step(h->action, delta > 0 ? -1 : 1);
            else if (owner.type == Control::Calendar)
                invoke({delta > 0 ? Action::Next : Action::Prev}, 0);
            else {
                int k = subRect.contains(px, py) ? 1 : 0;
                auto &s = scroll[k];
                s.target(clamp(s.to + (delta > 0 ? 1 : -1) * 72.f, 0.f, maxScroll[k]));
            }
        }
        if (!drag)
            updateHover();
        requestUpdate();
    }
};

// OsuMusicOverlay.qml: a fixed 340x130 floating now-playing card. The bar's
// media capsule toggles it; the playlist control opens the full music panel.
class MusicOverlay final : public Surface {
    Controls &host;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    Node root;
    Node *card = nullptr;
    Box *progressFill = nullptr;
    struct Button {
        int kind = 0; // 0 shuffle, 1 previous, 2 play/pause, 3 next, 4 playlist
        Rect rect{};
        Node *node = nullptr;
        Box *bg = nullptr;
        Pulse flash;
        Image *icon = nullptr;
        bool enabled = true, active = false;
        bool seenFill = false, seenBorder = false, seenTint = false;
        Color seenFillColor{}, seenBorderColor{}, seenTintColor{};
        float seenBorderW = -1.f;
    };
    vector<Button> buttons;
    static constexpr float kCardW = 340.f, kCardH = 130.f, kPadX = 12.f, kPadY = 20.f;
    Look look;
    bool interactive = false, closing = false, finished = false;
    bool reduce = reducedMotion(), dirty = true, moving = false, keyboardMode = false;
    Spring popSpring{.spec = springPop};
    Tween closeFade;
    int focusIndex = 0, hovered = -1, pressed = -1, flashIndex = -1;
    long long flashStart = 0;
    float px = -1, py = -1, anchorX = 0;

    Color gold() const { return look.gold; }
    bool bottom() const { return host.config.bottom; }
    float progress() const {
        auto p = host.player();
        return p && p->length > 0 ? clamp(float(p->position) / float(p->length), 0.f, 1.f) : 0.f;
    }
    struct State {
        bool has = false, playing = false, canPrev = false, canPlay = false, canNext = false;
        string title, artist;
    };
    State state() const {
        const auto view = host.mediaView();
        State s;
        s.has = view.has;
        s.playing = view.playing;
        s.title = view.title;
        s.artist = view.artist;
        s.canPrev = view.canPrev;
        s.canPlay = view.canToggle;
        s.canNext = view.canNext;
        return s;
    }
    void setKeyboard(bool active) {
        if (!role || !m_surface)
            return;
        zwlr_layer_surface_v1_set_keyboard_interactivity(
            role, active ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                         : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        wl_surface_commit(m_surface);
    }
    void setCardInput(bool active) {
        if (!m_surface)
            return;
        if (active)
            setInputRegion({{int(kPadX), int(kPadY), int(kCardW), int(kCardH)}});
        else
            setInputRegion({});
    }
    int hit(float x, float y) const {
        for (int i = 0; i < int(buttons.size()); ++i)
            if (buttons[i].rect.contains(x, y))
                return i;
        return -1;
    }
    int firstEnabled() const {
        for (int i = 0; i < int(buttons.size()); ++i)
            if (buttons[i].enabled)
                return i;
        return 0;
    }
    void activate(int i) {
        if (i < 0 || i >= int(buttons.size()) || !buttons[i].enabled || closing || !interactive)
            return;
        flashIndex = i;
        flashStart = micros();
        switch (buttons[i].kind) {
        case 0:
            host.musicShuffle = !host.musicShuffle;
            trace("music_overlay_action", "action=shuffle active=%d", host.musicShuffle ? 1 : 0);
            refresh();
            break;
        case 1:
            host.media->previous();
            trace("music_overlay_action", "action=previous");
            break;
        case 2:
            host.media->playPause();
            trace("music_overlay_action", "action=playpause");
            break;
        case 3:
            host.media->next();
            trace("music_overlay_action", "action=next");
            break;
        case 4:
            trace("music_overlay_action", "action=playlist");
            host.closeMusicOverlay();
            host.openMusicPanel(output, anchorX);
            return;
        }
        requestUpdate();
    }
    void rebuild(Renderer &r) {
        dirty = false;
        if (card)
            root.removeChild(card);
        card = nullptr;
        progressFill = nullptr;
        buttons.clear();
        root.setSize(kCardW + kPadX * 2.f, kCardH + kPadY * 2.f);
        look = host.hostLook.value_or(fallbackLook(host.light, host.config.flashGlow && !host.suppressEffects));
        if (!host.config.flashGlow || host.suppressEffects)
            look.halo = look.tickHalo = transparent;
        reduce = look.reduce;
        auto s = state();
        card = child<Node>(root);
        place(*card, kPadX, kPadY, kCardW, kCardH);
        card->setTransformOrigin(kCardW * 0.5f, bottom() ? kCardH * 0.78f : kCardH * 0.22f);
        place(*box(*card, withAlpha(look.surface, 0xE6 / 255.f), 4), 0, 0, 340, 130);
        place(*box(*card, look.accent, 0), 0, 0, 92, 126);
        alignText(r, *label(*card, "osu!", 22, readableTextColorForBackground(look.accent), FontWeight::Bold), 46, 63,
                  true);
        const string titleText = s.has && !s.title.empty() ? s.title : "暂无播放内容";
        auto title = label(*card, titleText, 16, look.ink, FontWeight::Bold);
        title->setMaxWidth(220);
        title->setEllipsize(TextEllipsize::End);
        title->measure(r);
        title->setPosition(106, 13);
        auto artist = label(*card, s.has ? s.artist : "", 12, withAlpha(look.muted, .72f));
        artist->setMaxWidth(220);
        artist->setEllipsize(TextEllipsize::End);
        artist->measure(r);
        artist->setPosition(106, 13 + title->height() + 2);
        place(*box(*card, look.light ? withAlpha(look.ink, 0.14f) : hex("#00000055"), 0), 0, 126, 340, 4);
        progressFill = box(*card, gold(), 0);
        place(*progressFill, 0, 126, 340 * progress(), 4);
        constexpr float centers[] = {127.f, 169.f, 216.f, 263.f, 305.f};
        constexpr float sizes[] = {30.f, 30.f, 40.f, 30.f, 30.f};
        const bool enabled[] = {true, s.canPrev, s.canPlay, s.canNext, true};
        const char *icons[] = {"shuffle.svg", "previous.svg", s.playing ? "pause.svg" : "play.svg", "next.svg",
                               "playlist.svg"};
        for (int i = 0; i < 5; ++i) {
            Button b;
            b.kind = i;
            b.enabled = enabled[i];
            b.active = i == 0 && host.musicShuffle;
            const float w = sizes[i], h = sizes[i];
            b.rect = {centers[i] - w / 2, 73, w, h};
            b.node = child<Node>(*card);
            place(*b.node, b.rect.x, b.rect.y, w, h);
            b.bg = box(*b.node, transparent, w / 2);
            place(*b.bg, 0, 0, w, h);
            const float iconSize = i == 2 ? 20.f : 18.f;
            b.icon = svg(*b.node, r, icons[i], iconSize, b.active ? gold() : look.ink);
            b.icon->setPosition(round((w - iconSize) / 2), round((h - iconSize) / 2));
            b.flash.mount(*b.node, look, w / 2.f);
            b.node->setOpacity(b.enabled ? 1.f : .45f);
            buttons.push_back(std::move(b));
        }
    }
    void syncVisuals() {
        for (size_t i = 0; i < buttons.size(); ++i) {
            auto &b = buttons[i];
            const bool focused = keyboardMode && int(i) == focusIndex && !closing;
            const bool hoverNow = interactive && !closing && int(i) == hovered && b.enabled;
            const Color fill = hoverNow ? look.hoverWash : transparent;
            const float bw = b.kind == 2 ? 2.f : (focused ? 1.f : 0.f);
            const Color bc = b.active ? gold() : look.ink;
            if (!b.seenFill || !(b.seenFillColor == fill)) {
                b.seenFill = true;
                b.seenFillColor = fill;
                b.bg->setFill(fill);
            }
            if (!b.seenBorder || b.seenBorderW != bw || !(b.seenBorderColor == bc)) {
                b.seenBorder = true;
                b.seenBorderW = bw;
                b.seenBorderColor = bc;
                if (bw <= 0.f)
                    b.bg->clearBorder();
                else
                    b.bg->setBorder(bc, bw);
            }
            const Color tint = b.active ? gold() : look.ink;
            if (!b.seenTint || !(b.seenTintColor == tint)) {
                b.seenTint = true;
                b.seenTintColor = tint;
                b.icon->setForegroundTint(fixedColorSpec(tint));
            }
        }
    }
    void prepare() {
        UiPhaseScope scope(UiPhase::Layout);
        if (dirty)
            rebuild(renderTarget().renderer());
        if (!closing) {
            moving = popSpring.advance(reduce);
            const float p = popSpring.current;
            const float cp = popSpring.clamped();
            const float alpha = reduce ? cp : ease(unit(cp / 0.55f));
            if (card) {
                card->setOpacity(alpha);
                card->setScale(reduce ? 1.f : max(0.01f, std::lerp(0.86f, 1.f, p)));
                const float dy = reduce ? 0.f : (bottom() ? 16.f : -16.f) * (1.f - p);
                card->setPosition(kPadX, kPadY + dy);
            }
        } else {
            moving = closeFade.advance(fast, reduce, Ease::InQuad);
            const float p = closeFade.current;
            if (card) {
                card->setOpacity(p);
                card->setScale(reduce ? 1.f : std::lerp(0.92f, 1.f, p));
                const float dy = reduce ? 0.f : (bottom() ? 10.f : -10.f) * (1.f - p);
                card->setPosition(kPadX, kPadY + dy);
            }
            if (p <= 0.f && !moving)
                finished = true;
        }
        if (!card)
            return;
        if (progressFill) {
            const float value = progress();
            place(*progressFill, 0, 126, 340 * value, 4);
            progressFill->setVisible(value > 0.f);
        }
        syncVisuals();
        for (int i = 0; i < int(buttons.size()); ++i) {
            auto &b = buttons[i];
            if (flashIndex == i && flashStart) {
                b.flash.start = reduce ? 0 : flashStart;
                if (!b.flash.draw(0.f, 0.f, b.rect.w, b.rect.h, false, look.light)) {
                    flashStart = 0;
                    flashIndex = -1;
                } else {
                    moving = true;
                }
            } else {
                b.flash.cancel();
            }
        }
        if (flashStart && (flashIndex < 0 || flashIndex >= int(buttons.size()))) {
            flashStart = 0;
            flashIndex = -1;
        }
        if (closing && closeFade.current <= 0.f && !moving)
            finished = true;
        requestRedraw();
    }
    void onFrameCallbackDone() override {
        if (moving)
            requestUpdate();
    }

  public:
    wl_output *targetOutput() const { return output; }
    bool isClosing() const { return closing; }
    bool isFinished() const { return finished; }
    MusicOverlay(Controls &c, WaylandConnection &w, RenderContext &context, wl_output *target = nullptr)
        : Surface(w), host(c), output(target) {
        setRenderContext(&context);
        setSceneRoot(&root);
        setHoldFirstFrameForPendingContent(false);
        setPrepareFrameCallback([this](bool, bool) { prepare(); });
        setConfigureCallback([this](uint32_t w, uint32_t h) {
            trace("music_overlay_configure", "width=%u height=%u scale=%.3f", w, h, effectiveBufferScale());
            refresh();
        });
        setScaleChangedCallback([this](float) { refresh(); });
    }
    ~MusicOverlay() override {
        setSceneRoot(nullptr);
        if (m_surface)
            m_connection.unregisterSurface(m_surface);
        if (role)
            zwlr_layer_surface_v1_destroy(role);
    }
    bool initialize() override {
        if (!createWlSurface())
            return false;
        role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                     ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-music-overlay");
        if (!role)
            return false;
        static const zwlr_layer_surface_v1_listener listener{
            [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
                zwlr_layer_surface_v1_ack_configure(s, serial);
                static_cast<MusicOverlay *>(p)->onConfigure(w, h);
            },
            [](void *p, zwlr_layer_surface_v1 *) { static_cast<MusicOverlay *>(p)->finished = true; }};
        zwlr_layer_surface_v1_add_listener(role, &listener, this);
        zwlr_layer_surface_v1_set_size(role, uint32_t(kCardW + kPadX * 2.f), uint32_t(kCardH + kPadY * 2.f));
        zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
                                                   (bottom() ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
                                                             : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP));
        zwlr_layer_surface_v1_set_exclusive_zone(role, -1);
        const int edge = max(0, host.config.margin + host.config.height + 4 - int(kPadY));
        const int right = max(0, host.config.margin + 12 - int(kPadX));
        zwlr_layer_surface_v1_set_margin(role, bottom() ? 0 : edge, right, bottom() ? edge : 0, 0);
        zwlr_layer_surface_v1_set_keyboard_interactivity(role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        setInputRegion({});
        setRunning(true);
        wl_surface_commit(m_surface);
        return true;
    }
    void show(float anchor) {
        if (!role)
            return;
        anchorX = anchor;
        interactive = true;
        closing = finished = false;
        popSpring.jump(reduce ? 1.f : 0.f);
        popSpring.target(1.f, springPop);
        closeFade.jump(1.f);
        keyboardMode = false;
        hovered = pressed = -1;
        flashIndex = -1;
        flashStart = 0;
        dirty = true;
        setKeyboard(true);
        setCardInput(true);
        wl_surface_commit(m_surface);
        focusIndex = firstEnabled();
        const auto s = state();
        trace("music_overlay_open", "bottom=%d can_prev=%d can_play=%d can_next=%d", bottom() ? 1 : 0,
              s.canPrev ? 1 : 0, s.canPlay ? 1 : 0, s.canNext ? 1 : 0);
        requestUpdate();
    }
    void hide() {
        if (closing)
            return;
        closing = true;
        interactive = false;
        setKeyboard(false);
        setCardInput(false);
        wl_surface_commit(m_surface);
        hovered = pressed = -1;
        popSpring.jump(popSpring.current);
        closeFade.jump(popSpring.clamped());
        closeFade.target(0.f);
        trace("music_overlay_close");
        requestUpdate();
    }
    void refresh() {
        dirty = true;
        requestUpdate();
    }
    void tick() {}
    void keyboard(const KeyboardEvent &e) {
        if (!interactive || closing || finished || !e.pressed || e.repeat || buttons.empty())
            return;
        if (e.sym == XKB_KEY_Escape) {
            host.closeMusicOverlay();
            return;
        }
        keyboardMode = true;
        if (e.sym == XKB_KEY_Tab || e.sym == XKB_KEY_Right || e.sym == XKB_KEY_Left) {
            const int dir = e.sym == XKB_KEY_Left ? -1 : 1;
            int i = focusIndex + dir;
            while (i >= 0 && i < int(buttons.size()) && !buttons[i].enabled)
                i += dir;
            if (i >= 0 && i < int(buttons.size())) {
                focusIndex = i;
                trace("music_overlay_focus", "index=%d", focusIndex);
            }
            requestUpdate();
            return;
        }
        if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter || e.sym == XKB_KEY_space)
            activate(focusIndex);
    }
    void pointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        if (closing || finished)
            return;
        px = float(e.sx);
        py = float(e.sy);
        keyboardMode = false;
        if (e.type == P::Leave) {
            px = py = -1;
            hovered = pressed = -1;
            requestUpdate();
            return;
        }
        const int h = hit(px - kPadX, py - kPadY);
        hovered = h >= 0 && buttons[h].enabled ? h : -1;
        if (e.type == P::Button && e.button == BTN_LEFT) {
            if (e.pressed) {
                pressed = interactive ? hovered : -1;
            } else {
                if (interactive && pressed >= 0 && pressed == h && buttons[pressed].enabled)
                    activate(pressed);
                pressed = -1;
            }
        }
        requestUpdate();
    }
};

Controls::Controls(WaylandConnection &w, RenderContext &r, const BarSettings &settings, AppIndex &apps)
    : wayland(w), context(r), config(settings), index(apps) {
    notices = make_unique<Notices>(config.notifications);
    if (config.managed) {
        notices->onHostIntent = [](string line) { sendHost(line); };
    } else {
        osdTracker.dndSeen = true;
        osdTracker.dnd = notices->dnd;
    }
    media = make_unique<Media>();
    ripple.durationMs = lazer::glowSweep;
    syncSources();
    syncSpectrum();
}
void Controls::syncSources() {
    if (!config.contains("volume"))
        audio.reset();
    else if (!audio)
        audio = make_unique<Audio>();
    if (!config.contains("tray"))
        tray.reset();
    else if (!tray)
        tray = make_unique<Tray>();
    if (config.managed) {
        standalone.reset();
        calendarStore.reset();
    } else {
        if (!standalone)
            standalone = make_unique<Devices>(config.brightnessStep);
        if (!calendarStore) {
            calendarStore = make_unique<CalendarStore>();
            calendar.known = true;
            calendar.events = calendarStore->allEvents;
            calendar.zones = calendarStore->worldClockZones;
            calendarRevision = calendarStore->revision;
        }
    }
    syncLyrics();
}
void Controls::syncLyrics() {
    const bool want = !config.managed && config.contains("media");
    if (!want) {
        if (lyrics)
            lyrics.reset();
        return;
    }
    if (!lyrics) {
        lyrics = make_unique<Lyrics>();
        lyrics->start(micros() / 1000);
    }
}
Controls::~Controls() {
    lyrics.reset();
    leftSidebar.reset();
    sidebar.reset();
    osd.reset();
    overlay.reset();
    flyout.reset();
    toasts.reset();
}
const Media::Player *Controls::player() const {
    auto it = ranges::find(media->players, media->selected, &Media::Player::key);
    return it == media->players.end() ? nullptr : &*it;
}
Controls::MediaView Controls::mediaView() const {
    MediaView view;
    const Media::Player *p = player();
    const auto &rm = remoteMedia;
    const bool remote = rm.known && rm.present;
    auto localCaps = [&] {
        if (!p)
            return;
        view.canPrev = p->canPrev;
        view.canNext = p->canNext;
        view.canToggle = p->playing ? p->canPause : p->canPlay;
        view.canSeek = p->canSeek;
    };
    if (remote) {
        // Managed Quick snapshot: it already owns metadata, cover fallback and
        // the merged lyric window; local MPRIS still drives transport/progress.
        view.has = true;
        view.hasPlayer = p != nullptr;
        view.playing = rm.playing;
        view.title = rm.title;
        view.artist = rm.artist;
        view.album = rm.album;
        view.art = rm.art;
        view.identity = rm.identity.empty() && p ? p->identity : rm.identity;
        view.lyric = rm.lyric;
        view.nextLyric = rm.nextLyric;
        view.hasLyric = !view.lyric.empty() || !view.nextLyric.empty();
        if (p)
            localCaps();
        else if (rm.capsKnown) {
            view.canPrev = rm.canPrev;
            view.canToggle = rm.canToggle;
            view.canNext = rm.canNext;
        }
        return view;
    }
    const bool lyricActive = lyrics && lyrics->active();
    if (p) {
        view.has = true;
        view.hasPlayer = true;
        view.playing = p->playing;
        view.title = p->title;
        view.artist = p->artist;
        view.album = p->album;
        view.art = p->art;
        view.identity = p->identity;
        localCaps();
        if (lyricActive && lyrics->bound(lyricsPlayback(p))) {
            view.lyric = lyrics->displayLyric();
            view.nextLyric = lyrics->displayNextLyric();
            view.hasLyric = !view.lyric.empty() || !view.nextLyric.empty();
            if (view.title.empty())
                view.title = lyrics->title();
            if (view.artist.empty())
                view.artist = lyrics->artist();
        }
        return view;
    }
    if (lyricActive) {
        // Web-only lyric session (browser NetEase / YesPlayMusic without an
        // active MPRIS player): read-only metadata and lyrics.
        view.has = true;
        view.playing = lyrics->playing();
        view.title = lyrics->title();
        view.artist = lyrics->artist();
        view.identity = "netease-web";
        view.lyric = lyrics->displayLyric();
        view.nextLyric = lyrics->displayNextLyric();
        view.hasLyric = !view.lyric.empty() || !view.nextLyric.empty();
    }
    return view;
}
void Controls::command(string_view cmd, wl_output *output) {
    if (cmd == "notifications")
        openSidebar("notifications", output);
    else if (cmd == "dnd")
        notices->setDnd(!notices->dnd);
    else if (cmd == "media")
        openMusicPanel(output);
    else if (cmd == "playPause")
        media->playPause();
    else if (cmd == "previous")
        media->previous();
    else if (cmd == "next")
        media->next();
    else if (cmd == "volume")
        openSidebar("audio", output);
    else if (audio) {
        if (cmd == "toggleSourceMute") {
            for (auto &d : audio->devices)
                if (d.active && d.kind == Audio::Input)
                    audio->setMuted(d.kind, d.id, !d.muted);
        } else if (auto d = sink()) {
            if (cmd == "toggleSinkMute")
                audio->setMuted(d->kind, d->id, !d->muted);
            if (cmd == "stepVolumeUp" || cmd == "stepVolumeDown")
                audio->setVolume(d->kind, d->id,
                                 clamp(d->volume + (cmd == "stepVolumeUp" ? 1 : -1) * config.volumeStep, 0, 150));
        }
    }
}
const Audio::Device *Controls::sink() const {
    if (audio)
        for (auto &d : audio->devices)
            if (d.kind == Audio::Output && d.active)
                return &d;
    return nullptr;
}
const Tray::Item *Controls::item(const string &key) const {
    if (tray)
        for (auto &i : tray->items)
            if (i.key == key)
                return &i;
    return nullptr;
}
void Controls::show(Control c, float x, bool pin, wl_output *output) {
    deadline = 0;
    if (c.type == Control::Volume && !audio)
        audio = make_unique<Audio>();
    if (c.type == Control::None || (c.type == Control::Item && !item(c.key)))
        return;
    if (overlay)
        closeMusicOverlay(false);
    if (flyout && (flyout->finished || (output && flyout->targetOutput() != output)))
        flyout.reset();
    if (!flyout) {
        flyout = make_unique<Flyout>(*this, wayland, context, output);
        if (!flyout->initialize()) {
            trace("popup_unavailable");
            flyout.reset();
            return;
        }
    }
    flyout->show(std::move(c), x, pin);
}
void Controls::showMusicOverlay(wl_output *output, float anchorX) {
    musicAnchor = anchorX;
    if (overlay && !overlay->isClosing() && overlay->targetOutput() == output)
        return;
    overlay.reset();
    overlay = make_unique<MusicOverlay>(*this, wayland, context, output);
    if (!overlay->initialize()) {
        trace("popup_unavailable");
        overlay.reset();
        return;
    }
    overlay->show(anchorX);
}
void Controls::closeMusicOverlay(bool immediate) {
    if (!overlay)
        return;
    if (immediate) {
        overlay.reset();
        trace("music_overlay_unmapped", "");
        return;
    }
    overlay->hide();
}
void Controls::openMusicPanel(wl_output *output, float anchorX) {
    deadline = 0;
    hintReturn = {};
    if (overlay)
        closeMusicOverlay(false);
    if (sidebar)
        closeSidebar(false);
    show({Control::Music}, anchorX, true, output);
}
static float logicalWidthForOutput(const WaylandConnection &wayland, wl_output *target) {
    for (const auto &wo : wayland.outputs()) {
        if (!wo.output)
            continue;
        if (target && wo.output != target)
            continue;
        const double ow = wo.logicalWidth > 0 ? wo.logicalWidth : wo.effectiveLogicalWidth();
        if (ow > 0)
            return float(ow);
    }
    return 0.f;
}
void Controls::openSidebar(string_view page, wl_output *output) {
    deadline = 0;
    hintReturn = {};
    if (flyout)
        flyout->hide();
    if (overlay)
        closeMusicOverlay(false);
    if (sidebar && !sidebar->isFinished() && (!output || sidebar->targetOutput() == output)) {
        if (sidebar->isOpenPage(page)) {
            sidebar->hide();
            return;
        }
        if (leftSidebar && !leftSidebar->isClosing() && !leftSidebar->isFinished() &&
            !sidebar::canSidebarsCoexist(logicalWidthForOutput(wayland, output)))
            closeLeftSidebar(false);
        sidebar->selectPage(page);
        return;
    }
    if (leftSidebar && !leftSidebar->isClosing() && !leftSidebar->isFinished() &&
        !sidebar::canSidebarsCoexist(logicalWidthForOutput(wayland, output)))
        closeLeftSidebar(false);
    sidebar = make_unique<RightSidebar>(*this, wayland, context, output);
    if (!sidebar->initialize()) {
        trace("sidebar_unavailable");
        sidebar.reset();
        return;
    }
    sidebar->open(page);
}
void Controls::closeSidebar(bool immediate) {
    if (!sidebar)
        return;
    if (immediate) {
        if (focusedSurface && focusedSurface == sidebar->wlSurface())
            focusedSurface = nullptr;
        sidebar.reset();
        trace("sidebar_unmapped");
        return;
    }
    sidebar->hide();
}
void Controls::openLeftSidebar(string_view page, int targetRow, wl_output *output) {
    deadline = 0;
    hintReturn = {};
    if (flyout)
        flyout->hide();
    if (overlay)
        closeMusicOverlay(false);
    if (leftSidebar && !leftSidebar->isFinished() && (!output || leftSidebar->targetOutput() == output)) {
        if (targetRow < 0 && leftSidebar->isOpenPage(page)) {
            leftSidebar->hide();
            return;
        }
        if (sidebar && !sidebar->isClosing() && !sidebar->isFinished() &&
            !sidebar::canSidebarsCoexist(logicalWidthForOutput(wayland, output)))
            closeSidebar(false);
        if (page == "settings" && targetRow >= 0)
            leftSidebar->focusSettingsRow(targetRow);
        else
            leftSidebar->selectPage(page);
        return;
    }
    if (sidebar && !sidebar->isClosing() && !sidebar->isFinished() &&
        !sidebar::canSidebarsCoexist(logicalWidthForOutput(wayland, output)))
        closeSidebar(false);
    leftSidebar = make_unique<LeftSidebar>(*this, wayland, context, output);
    if (!leftSidebar->initialize()) {
        trace("left_sidebar_unavailable");
        leftSidebar.reset();
        return;
    }
    leftSidebar->open(page, targetRow);
}
void Controls::closeLeftSidebar(bool immediate) {
    if (!leftSidebar)
        return;
    if (immediate) {
        if (focusedSurface && focusedSurface == leftSidebar->wlSurface())
            focusedSurface = nullptr;
        leftSidebar.reset();
        trace("left_sidebar_unmapped");
        return;
    }
    leftSidebar->hide();
}
bool Controls::isLeftSidebarOpen() const {
    return leftSidebar && !leftSidebar->isClosing() && !leftSidebar->isFinished();
}
bool Controls::isLeftSidebarOpenPage(string_view page) const {
    return leftSidebar && leftSidebar->isOpenPage(page);
}
wl_output *Controls::leftSidebarTargetOutput() const {
    return leftSidebar ? leftSidebar->targetOutput() : nullptr;
}
void Controls::setSidebarInsets(int top, int bottom) {
    if (sidebar && !sidebar->isFinished())
        sidebar->setInsets(top, bottom);
    if (leftSidebar && !leftSidebar->isFinished())
        leftSidebar->setInsets(top, bottom);
}
void Controls::setKeyboardFocus(wl_surface *surface, bool entered) {
    if (entered) {
        focusedSurface = surface;
    } else if (focusedSurface == surface) {
        focusedSurface = nullptr;
    }
    if (sidebar && sidebar->wlSurface() == surface)
        sidebar->setKeyboardFocused(entered);
    if (leftSidebar && leftSidebar->wlSurface() == surface)
        leftSidebar->setKeyboardFocused(entered);
}
void Controls::yieldOtherSidebarEditor(wl_surface *claimingSurface) {
    if (sidebar && !sidebar->isFinished() && sidebar->wlSurface() != claimingSurface)
        sidebar->yieldEditor();
    if (leftSidebar && !leftSidebar->isFinished() && leftSidebar->wlSurface() != claimingSurface)
        leftSidebar->yieldEditor();
}
void Controls::preferencesChanged() {
    if (leftSidebar && !leftSidebar->isClosing() && !leftSidebar->isFinished())
        leftSidebar->preferencesChanged();
}
void Controls::wallpaperCatalogChanged() {
    if (leftSidebar && !leftSidebar->isClosing() && !leftSidebar->isFinished())
        leftSidebar->wallpaperCatalogChanged();
}
void Controls::systemControlChanged() {
    if (leftSidebar && !leftSidebar->isClosing() && !leftSidebar->isFinished())
        leftSidebar->systemControlChanged();
}
bool Controls::updateDevices(string_view body) {
    if (standalone)
        return false;
    if (!devices.parse(body))
        return false;
    observeDevicesForOsd();
    if (flyout && !flyout->closing) {
        auto t = flyout->owner.type;
        if (t == Control::Brightness || t == Control::Battery || t == Control::Network || t == Control::Bluetooth)
            flyout->refresh();
    }
    return true;
}
bool Controls::updateWindowHint(string_view body, wl_output *output, float centerX) {
    WindowHintState next;
    if (!next.parse(body))
        return false;
    return updateWindowHint(std::move(next), output, centerX);
}
bool Controls::updateWindowHint(WindowHintState next, wl_output *output, float centerX) {
    hint = std::move(next);
    if (!hint.held) {
        if (flyout && flyout->owner.type == Control::Hint) {
            if (hintReturn.valid) {
                HintReturn ret = std::move(hintReturn);
                hintReturn = {};
                const bool itemOk = ret.control.type != Control::Item || item(ret.control.key) != nullptr;
                const bool drawerOk = ret.control.type != Control::Drawer || (tray && !tray->items.empty());
                bool outputOk = !ret.output;
                if (ret.output) {
                    for (const auto &o : wayland.outputs()) {
                        if (o.output == ret.output) {
                            outputOk = true;
                            break;
                        }
                    }
                }
                const bool stillOnWidget = hovered == ret.control && hoverOutput == ret.output;
                const bool verifyInside = !ret.pinned && !stillOnWidget && !ret.fromWidget && hovered.type == Control::None;
                const bool shouldRestore = ret.pinned || stillOnWidget || verifyInside;
                if (!suppressed && shouldRestore && itemOk && drawerOk && outputOk &&
                    ret.control.type != Control::None && ret.control.type != Control::Hint) {
                    trace("window_hint_restore", "type=%d anchor=%.0f pinned=%d verify=%d", int(ret.control.type),
                          ret.x, ret.pinned ? 1 : 0, verifyInside ? 1 : 0);
                    show(ret.control, ret.x, ret.pinned, ret.output);
                    if (verifyInside)
                        deadline = micros() + 150000;
                } else {
                    trace("window_hint_restore_skip", "type=%d hovered=%d from_widget=%d", int(ret.control.type),
                          int(hovered.type), ret.fromWidget ? 1 : 0);
                    dismissPopups(false);
                }
            } else {
                dismissPopups(false);
            }
        } else if (flyout && flyout->isPendingHint()) {
            hintReturn = {};
            flyout->cancelPending();
        } else {
            hintReturn = {};
        }
        trace("window_hint", "held=0");
        return true;
    }
    if (suppressed || (flyout && !flyout->closing && flyout->owner.type == Control::Context))
        return true;
    deadline = 0;
    if (flyout && !flyout->closing && flyout->owner.type == Control::Hint &&
        (!output || flyout->targetOutput() == output)) {
        flyout->updateHintInPlace(hint);
    } else {
        if (flyout && !flyout->closing && flyout->owner.type != Control::None &&
            flyout->owner.type != Control::Hint && flyout->owner.type != Control::Context &&
            !flyout->isPendingHint()) {
            const bool fromWidget = hovered == flyout->owner && hoverOutput == flyout->targetOutput();
            hintReturn = {true, flyout->owner, flyout->anchorX(), flyout->pinned, fromWidget,
                          flyout->targetOutput()};
            trace("window_hint_save", "type=%d anchor=%.0f pinned=%d from_widget=%d", int(hintReturn.control.type),
                  hintReturn.x, hintReturn.pinned ? 1 : 0, fromWidget ? 1 : 0);
        }
        show({Control::Hint}, centerX, false, output);
    }
    trace("window_hint", "held=1 ws=%d pos=%d windows=%zu prev=%zu next=%zu token=%d", hint.workspaceIndex,
          hint.activeWorkspacePosition, hint.windows.size(), hint.previousWindows.size(), hint.nextWindows.size(),
          hint.bindToken);
    return true;
}
bool Controls::updateNotices(string_view body, string &outPosition) {
    if (!notices->applyRemoteSnapshot(body, outPosition))
        return false;
    remoteNotices = true;
    remoteDnd = notices->dnd;
    remoteUnread = ranges::any_of(notices->history, &Notices::Entry::unread);
    return true;
}
bool Controls::updateCalendar(string_view body) {
    if (!calendar.parse(body))
        return false;
    refresh(Control::Calendar);
    return true;
}
bool Controls::updateMedia(string_view body) {
    auto data = nlohmann::json::parse(body, nullptr, false);
    if (!data.is_object())
        return false;
    auto present = data.find("present");
    if (present == data.end() || !present->is_boolean())
        return false;
    auto textOf = [&](const char *key, size_t limit = 4096) {
        auto it = data.find(key);
        if (it == data.end() || !it->is_string())
            return std::string{};
        auto value = it->get<std::string>();
        if (value.size() > limit)
            value.resize(limit);
        return value;
    };
    RemoteMedia next;
    next.known = true;
    next.present = present->get<bool>();
    if (next.present) {
        auto playing = data.find("playing");
        next.playing = playing != data.end() && playing->is_boolean() && playing->get<bool>();
        auto flag = [&](const char *key, bool &out) {
            auto it = data.find(key);
            if (it == data.end() || !it->is_boolean())
                return false;
            out = it->get<bool>();
            return true;
        };
        const bool anyPrev = flag("canGoPrevious", next.canPrev);
        const bool anyToggle = flag("canTogglePlayback", next.canToggle);
        const bool anyNext = flag("canGoNext", next.canNext);
        next.capsKnown = anyPrev || anyToggle || anyNext;
        next.title = textOf("title");
        next.artist = textOf("artist");
        next.album = textOf("album");
        auto art = textOf("artPath");
        if (!art.empty() && art.front() == '/' &&
            ranges::none_of(art, [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
            next.art = std::move(art);
        next.lyric = textOf("lyricLine");
        next.nextLyric = textOf("nextLyricLine");
        next.identity = textOf("sourceIdentity", 512);
    }
    remoteMedia = std::move(next);
    trace("media_remote", "present=%d playing=%d lyric=%d next=%d art=%d", remoteMedia.present,
          remoteMedia.playing, !remoteMedia.lyric.empty(), !remoteMedia.nextLyric.empty(), !remoteMedia.art.empty());
    refresh(Control::Music);
    return true;
}
void Controls::resetToasts() { toasts.reset(); }
void Controls::setBrightnessPercent(int pct) {
    pct = clamp(pct, 1, 100);
    if (devices.brightness.known)
        devices.brightness.percent = pct;
    else
        status.brightness = pct;
    if (config.managed) {
        sendHost("brightness-set:" + to_string(pct));
        trace("brightness_request", "percent=%d", pct);
    } else if (standalone) {
        standalone->setBrightness(pct);
        trace("brightness_request", "percent=%d backend=standalone", pct);
    }
    observeDevicesForOsd();
    refresh(Control::Brightness);
}
void Controls::hover(Control c, float x, wl_output *output) {
    if (suppressed)
        return;
    if (overlay) {
        musicAnchor = x;
        if (c.type == Control::Music)
            c = {};
    }
    if (c.type == Control::Settings || c.type == Control::Context || c.type == Control::Hint ||
        (config.managed && c.type == Control::Center))
        c = {};
    if (c.type == Control::Item) {
        auto p = item(c.key);
        if (!p || !p->hasMenu)
            c = {};
    }
    const bool hintActive =
        flyout && !flyout->closing && (flyout->owner.type == Control::Hint || flyout->isPendingHint()) && hint.held;
    if (hovered == c && hoverOutput == output) {
        anchor = x;
        return;
    }
    hovered = c;
    hoverOutput = output;
    anchor = x;
    if (hintActive)
        return;
    if (flyout && flyout->pinned)
        return;
    if (c.type == Control::None)
        inside(false);
    else if (flyout && flyout->owner == c && flyout->targetOutput() == output && !flyout->closing)
        deadline = 0;
    else
        deadline = micros() + (flyout ? 15000 : 240000);
}
void Controls::inside(bool entered) {
    deadline = 0;
    if (!entered && flyout && !flyout->pinned && !flyout->closing && hovered.type == Control::None &&
        !(flyout->owner.type == Control::Hint && hint.held))
        deadline = micros() + 100000;
}
void Controls::click(Control c, float x, uint32_t button, wl_output *output) {
    deadline = 0;
    hintReturn = {};
    if (c.type == Control::Context) {
        show(c, x, true, output);
        return;
    }
    if (c.type == Control::Bluetooth) {
        if (config.managed) {
            if (button != BTN_LEFT && !(button == BTN_MIDDLE && (bluetoothState || devices.bluetooth.available)))
                return;
            dismiss();
            puts(button == BTN_LEFT ? "bluetooth" : "bt-toggle");
            fflush(stdout);
            trace("bluetooth_request", "toggle=%d", button == BTN_MIDDLE);
            return;
        }
        if (button == BTN_MIDDLE) {
            if (!devices.bluetooth.known || devices.bluetooth.available)
                if (standalone)
                    standalone->toggleBluetooth();
            return;
        }
    }
    if (c.type == Control::Battery && config.managed && button == BTN_LEFT) {
        dismiss();
        sendHost("sidebar:battery");
        return;
    }
    if (c.type == Control::Network && config.managed) {
        if (button == BTN_LEFT) {
            dismiss();
            sendHost("sidebar:network");
            return;
        }
        if (button == BTN_MIDDLE) {
            sendHost("wifi-toggle");
            return;
        }
    }
    if (config.managed && (c.type == Control::Settings || (c.type == Control::Center && !remoteNotices))) {
        dismiss();
        puts(c.type == Control::Settings ? "settings" : button == BTN_LEFT ? "notifications" : "dnd");
        fflush(stdout);
        return;
    }
    if (c.type == Control::Settings) {
        if (config.managed) {
            dismiss();
            if (onOpenPreferences)
                onOpenPreferences();
        } else {
            openLeftSidebar("settings", -1, output);
        }
        return;
    }
    if (c.type == Control::Screenshot) {
        if (button == BTN_LEFT) {
            dismissPopups(true);
            if (onScreenshotAction)
                onScreenshotAction("region", output);
            return;
        }
        if (button == BTN_MIDDLE) {
            dismissPopups(true);
            if (onScreenshotAction)
                onScreenshotAction(config.screenshot.ocrEnabled ? "ocr" : "fullscreen", output);
            return;
        }
    }
    if (c.type == Control::Center && (button == BTN_MIDDLE || button == BTN_RIGHT)) {
        notices->setDnd(!notices->dnd);
        return;
    }
    if (c.type == Control::Music) {
        if (button != BTN_LEFT && button != BTN_MIDDLE)
            return;
        if (overlay)
            closeMusicOverlay();
        // Quick Media.qml: clicking the bar media widget toggles play/pause.
        media->playPause();
        return;
    }
    if (c.type == Control::None) {
        dismiss();
        return;
    }
    if (button == BTN_MIDDLE && c.type == Control::Volume) {
        if (auto d = sink())
            audio->setMuted(d->kind, d->id, !d->muted);
        return;
    }
    if (c.type == Control::Item) {
        auto p = item(c.key);
        if (!p)
            return;
        if (button == BTN_MIDDLE || (button == BTN_LEFT && !p->menuOnly) || !p->hasMenu) {
            tray->activate(c.key, button == BTN_MIDDLE);
            dismissPopups();
            return;
        }
    }
    // Standalone left-click on the 6 sidebar-backed bar widgets opens the right
    // system sidebar directly on the matching page (Quick TopBar.qml).
    if (!config.managed && button == BTN_LEFT) {
        string_view page;
        switch (c.type) {
        case Control::Center: page = "notifications"; break;
        case Control::Volume: page = "audio"; break;
        case Control::Network: page = "network"; break;
        case Control::Bluetooth: page = "bluetooth"; break;
        case Control::Battery: page = "battery"; break;
        case Control::Calendar: page = "calendar"; break;
        default: break;
        }
        if (!page.empty()) {
            openSidebar(page, output);
            return;
        }
    }
    if (flyout && flyout->owner == c && flyout->pinned && (!output || flyout->targetOutput() == output)) {
        dismissPopups();
        return;
    }
    show(c, x, true, output);
}
void Controls::wheel(Control c, const PointerEvent &e) {
    auto delta = e.axisValue120 ? e.axisValue120 : e.axisValue;
    if (!delta || (e.time && e.time == lastAxis))
        return;
    lastAxis = e.time;
    int direction = delta > 0 ? -1 : 1;
    if (c.type == Control::Volume) {
        if (auto d = sink(); d && d->volumeWritable)
            audio->setVolume(d->kind, d->id, clamp(d->volume + direction * config.volumeStep, 0, 150));
    } else if (c.type == Control::Brightness) {
        const auto &b = devices.brightness;
        int cur = b.known && b.percent >= 0 ? b.percent : status.brightness;
        if (cur >= 0)
            setBrightnessPercent(clamp(cur + direction * b.step, 1, 100));
    } else if (c.type == Control::Item)
        tray->scroll(c.key, e.axisValue120 ? -e.axisValue120 : direction * 120);
}
void Controls::dismissPopups(bool immediate) {
    deadline = 0;
    hintReturn = {};
    if (immediate) {
        hovered = {};
        hoverOutput = nullptr;
    }
    if (flyout) {
        flyout->hide();
        if (immediate && !flyoutDispatching)
            flyout.reset();
    }
    if (overlay)
        closeMusicOverlay(immediate);
}
void Controls::dismiss(bool immediate) {
    dismissPopups(immediate);
    if (sidebar)
        closeSidebar(immediate);
    if (leftSidebar)
        closeLeftSidebar(immediate);
}
void Controls::dismissForOverlay() {
    deadline = 0;
    hintReturn = {};
    hovered = {};
    hoverOutput = nullptr;
    if (flyout && flyout->owner.type == Control::Hint) {
        // Let the window hint play its normal retract underneath the launcher overlay.
        flyout->hide();
    } else if (flyout) {
        flyout->hide();
        if (!flyoutDispatching)
            flyout.reset();
    }
    if (overlay)
        closeMusicOverlay(true);
    if (sidebar)
        closeSidebar(true);
    if (leftSidebar)
        closeLeftSidebar(true);
}
void Controls::setElidedTrayKeys(wl_output *output, vector<string> keys) {
    ranges::sort(keys);
    keys.erase(ranges::unique(keys).begin(), keys.end());
    auto it = elidedTrayKeys_.find(output);
    const bool hadElided = (it != elidedTrayKeys_.end());
    if (keys.empty()) {
        if (!hadElided)
            return;
        elidedTrayKeys_.erase(it);
    } else if (hadElided && it->second == keys) {
        return;
    } else {
        elidedTrayKeys_[output] = std::move(keys);
    }
    if (flyout && !flyout->closing && flyout->owner.type == Control::Drawer &&
        (!output || !flyout->targetOutput() || flyout->targetOutput() == output)) {
        if (elidedTrayKeys_.find(output) == elidedTrayKeys_.end() && tray) {
            const bool hasUnpinned = ranges::any_of(tray->items, [&](const Tray::Item &item) {
                const string pk = trayPinKey(item);
                return pk.empty() || ranges::find(config.pinnedTrayKeys, pk) == config.pinnedTrayKeys.end();
            });
            if (!hasUnpinned) {
                dismissPopups();
                return;
            }
        }
        refresh(Control::Drawer);
    }
}
bool Controls::isTrayElided(wl_output *output, const string &key) const {
    auto it = elidedTrayKeys_.find(output);
    if (it == elidedTrayKeys_.end())
        return false;
    return ranges::find(it->second, key) != it->second.end();
}
void Controls::outputRemoved(wl_output *output) {
    if (!output)
        return;
    elidedTrayKeys_.erase(output);
    if (hintReturn.valid && hintReturn.output == output)
        hintReturn = {};
    if (hoverOutput == output) {
        hoverOutput = nullptr;
        hovered = {};
        deadline = 0;
    }
    if (flyout && flyout->targetOutput() == output) {
        flyout.reset();
        trace("popup_unmapped", "reason=output_removed");
    }
    if (overlay && overlay->targetOutput() == output) {
        overlay.reset();
        trace("music_overlay_unmapped", "reason=output_removed");
    }
    if (osd && osd->targetOutput() == output) {
        osd.reset();
        trace("osd_unmapped", "reason=output_removed");
    }
    if (sidebar && sidebar->targetOutput() == output) {
        if (focusedSurface && focusedSurface == sidebar->wlSurface())
            focusedSurface = nullptr;
        sidebar.reset();
        trace("sidebar_unmapped", "reason=output_removed");
    }
    if (leftSidebar && leftSidebar->targetOutput() == output) {
        if (focusedSurface && focusedSurface == leftSidebar->wlSurface())
            focusedSurface = nullptr;
        leftSidebar.reset();
        trace("left_sidebar_unmapped", "reason=output_removed");
    }
    if (toasts && toasts->targetOutput() == output)
        toasts.reset();
}
bool Controls::isOpenOn(wl_output *output) const {
    const bool barOpen = flyout && (!output || !flyout->targetOutput() || flyout->targetOutput() == output);
    const bool overlayOpen =
        overlay && (!output || !overlay->targetOutput() || overlay->targetOutput() == output);
    const bool sidebarOpen =
        sidebar && (!output || !sidebar->targetOutput() || sidebar->targetOutput() == output);
    const bool leftOpen =
        leftSidebar && (!output || !leftSidebar->targetOutput() || leftSidebar->targetOutput() == output);
    return barOpen || overlayOpen || sidebarOpen || leftOpen;
}
void Controls::pointer(const PointerEvent &e) {
    if (leftSidebar && e.surface == leftSidebar->wlSurface()) {
        leftSidebar->pointer(e);
        return;
    }
    if (sidebar && e.surface == sidebar->wlSurface()) {
        sidebar->pointer(e);
        return;
    }
    if (overlay && e.surface == overlay->wlSurface()) {
        overlay->pointer(e);
        return;
    }
    if (toasts && e.surface == toasts->wlSurface())
        toasts->pointer(e);
    if (flyout && e.surface == flyout->wlSurface()) {
        flyoutDispatching = true;
        flyout->pointer(e);
        flyoutDispatching = false;
    }
}
void Controls::keyboard(const KeyboardEvent &e) {
    const bool leftLive = leftSidebar && !leftSidebar->isClosing();
    const bool rightLive = sidebar && !sidebar->isClosing();
    const bool overlayLive = overlay && !overlay->isClosing();
    if (focusedSurface) {
        if (leftLive && focusedSurface == leftSidebar->wlSurface()) {
            leftSidebar->keyboard(e);
            return;
        }
        if (rightLive && focusedSurface == sidebar->wlSurface()) {
            sidebar->keyboard(e);
            return;
        }
        if (overlayLive && focusedSurface == overlay->wlSurface()) {
            overlay->keyboard(e);
            return;
        }
        if (flyout && focusedSurface == flyout->wlSurface()) {
            flyoutDispatching = true;
            flyout->keyboard(e);
            flyoutDispatching = false;
            return;
        }
    }
    if (leftLive && !rightLive) {
        leftSidebar->keyboard(e);
        return;
    }
    if (rightLive && !leftLive) {
        sidebar->keyboard(e);
        return;
    }
    if (leftLive) {
        leftSidebar->keyboard(e);
        return;
    }
    if (overlayLive) {
        overlay->keyboard(e);
        return;
    }
    if (flyout) {
        flyoutDispatching = true;
        flyout->keyboard(e);
        flyoutDispatching = false;
    }
}
void Controls::syncSpectrum() {
    const bool want = config.contains("media") && config.showAudioSpectrum && !suppressSpectrum;
    if (want && !spectrum)
        spectrum = make_unique<Spectrum>();
    if (spectrum)
        spectrum->setEnabled(want);
}
bool Controls::keepContextOpen() const {
    return flyout && flyout->keepsContextOpen();
}
void Controls::syncContextAfterLayout() {
    if (!flyout || flyout->closing || flyout->owner.type != Control::Context)
        return;
    if (!flyout->owner.instanceKey.empty()) {
        int newIdx = -1;
        const int newSec = ctxSectionIndexFromKey(config, flyout->owner.instanceKey, newIdx);
        if (newSec >= 0) {
            flyout->owner.section = newSec;
            flyout->owner.index = newIdx;
        }
    }
    flyout->refresh();
}
void Controls::refresh(Control::Type type) {
    syncSpectrum();
    if (flyout && !flyout->closing && (type == Control::None || type == flyout->owner.type))
        flyout->refreshOrSyncContext();
    if (overlay && (type == Control::None || type == Control::Music))
        overlay->refresh();
    if (osd && !osd->isFinished() && type == Control::None)
        osd->refresh();
    if (sidebar && !sidebar->isClosing())
        sidebar->refresh();
    if (leftSidebar && !leftSidebar->isClosing())
        leftSidebar->refresh();
}
bool Controls::shouldSuppressOsd(OsdKind kind) const {
    if (kind == OsdKind::Custom)
        return false;
    if (flyout && !flyout->closing) {
        const auto t = flyout->owner.type;
        if ((kind == OsdKind::Volume || kind == OsdKind::Microphone) && t == Control::Volume)
            return true;
        if (kind == OsdKind::Brightness && t == Control::Brightness)
            return true;
        if (kind == OsdKind::PowerProfile && t == Control::Battery)
            return true;
        if (kind == OsdKind::Bluetooth && t == Control::Bluetooth)
            return true;
        if (kind == OsdKind::Wifi && t == Control::Network)
            return true;
        if (kind == OsdKind::Dnd && t == Control::Center)
            return true;
        if (kind == OsdKind::Media && t == Control::Music)
            return true;
    }
    if (sidebar && !sidebar->isClosing()) {
        const auto page = sidebar->activePage();
        if ((kind == OsdKind::Volume || kind == OsdKind::Microphone) && page == "audio")
            return true;
        if (kind == OsdKind::PowerProfile && page == "battery")
            return true;
        if (kind == OsdKind::Bluetooth && page == "bluetooth")
            return true;
        if (kind == OsdKind::Wifi && page == "network")
            return true;
        if (kind == OsdKind::Dnd && page == "notifications")
            return true;
    }
    if (kind == OsdKind::Media && overlay && !overlay->isClosing())
        return true;
    return false;
}
void Controls::showOsd(const OsdContent &content, wl_output *output) {
    if (shouldSuppressOsd(content.kind))
        return;
    wl_output *target = output;
    if (!target && resolveOutput)
        target = resolveOutput();
    if (!target && !wayland.outputs().empty())
        target = wayland.outputs().front().output;
    if (osd && (osd->isFinished() || (target && osd->targetOutput() != target)))
        osd.reset();
    if (!osd) {
        osd = make_unique<OsdOverlay>(*this, wayland, context, target);
        if (!osd->initialize()) {
            osd.reset();
            return;
        }
    }
    osd->show(content);
}
void Controls::hideOsd(bool immediate) {
    if (!osd)
        return;
    osd->hide(immediate);
    if (immediate || osd->isFinished()) {
        osd.reset();
        trace("osd_unmapped", "reason=hide");
    }
}
void Controls::observeDevicesForOsd() {
    if (devices.brightness.known && devices.brightness.available && devices.brightness.percent >= 0) {
        const int pct = devices.brightness.percent;
        if (!osdTracker.brightnessSeen) {
            osdTracker.brightnessSeen = true;
            osdTracker.brightnessPercent = pct;
        } else if (pct != osdTracker.brightnessPercent) {
            osdTracker.brightnessPercent = pct;
            OsdContent c;
            c.kind = OsdKind::Brightness;
            c.icon = pct >= 66 ? "sun-high" : (pct <= 33 ? "sun-low" : "sun");
            c.value = to_string(pct) + "%";
            c.progress = pct / 100.f;
            c.showProgress = true;
            showOsd(c);
        }
    }
    if (devices.battery.known) {
        const string &profile =
            devices.battery.powerProfileAvailable && !devices.battery.powerProfile.empty()
                ? devices.battery.powerProfile
                : devices.battery.powerGovernorMode;
        if (!profile.empty()) {
            if (!osdTracker.powerProfileSeen) {
                osdTracker.powerProfileSeen = true;
                osdTracker.powerProfile = profile;
            } else if (profile != osdTracker.powerProfile) {
                osdTracker.powerProfile = profile;
                OsdContent c;
                c.kind = OsdKind::PowerProfile;
                c.showProgress = false;
                if (profile == "performance") {
                    c.icon = "bolt";
                    c.value = "性能模式";
                } else if (profile == "power-saver") {
                    c.icon = "leaf";
                    c.value = "节能模式";
                } else {
                    c.icon = "gauge";
                    c.value = "平衡模式";
                }
                showOsd(c);
            }
        }
    }
    if (devices.bluetooth.known && devices.bluetooth.available) {
        const bool enabled = devices.bluetooth.enabled;
        if (!osdTracker.bluetoothSeen) {
            osdTracker.bluetoothSeen = true;
            osdTracker.bluetoothEnabled = enabled;
        } else if (enabled != osdTracker.bluetoothEnabled) {
            osdTracker.bluetoothEnabled = enabled;
            OsdContent c;
            c.kind = OsdKind::Bluetooth;
            c.icon = enabled ? "bluetooth" : "bluetooth-off";
            c.value = enabled ? "蓝牙已开启" : "蓝牙已关闭";
            c.showProgress = false;
            c.inactive = !enabled;
            showOsd(c);
        }
    }
    if (devices.network.known && devices.network.wifiAvailable) {
        const bool enabled = devices.network.wifiEnabled;
        if (!osdTracker.wifiSeen) {
            osdTracker.wifiSeen = true;
            osdTracker.wifiEnabled = enabled;
        } else if (enabled != osdTracker.wifiEnabled) {
            osdTracker.wifiEnabled = enabled;
            OsdContent c;
            c.kind = OsdKind::Wifi;
            c.icon = enabled ? "wifi" : "wifi-off";
            c.value = enabled ? "Wi-Fi 已开启" : "Wi-Fi 已关闭";
            c.showProgress = false;
            c.inactive = !enabled;
            showOsd(c);
        }
    }
}
void Controls::observeAudioForOsd() {
    if (!audio || !audio->connected)
        return;
    if (const auto *d = sink()) {
        if (!osdTracker.sinkSeen) {
            osdTracker.sinkSeen = true;
            osdTracker.sinkId = d->id;
            osdTracker.sinkVolume = d->volume;
            osdTracker.sinkMuted = d->muted;
        } else if (d->id != osdTracker.sinkId) {
            osdTracker.sinkId = d->id;
            osdTracker.sinkVolume = d->volume;
            osdTracker.sinkMuted = d->muted;
        } else if (d->volume != osdTracker.sinkVolume || d->muted != osdTracker.sinkMuted) {
            osdTracker.sinkVolume = d->volume;
            osdTracker.sinkMuted = d->muted;
            OsdContent c;
            c.kind = OsdKind::Volume;
            c.icon = (d->muted || d->volume == 0) ? "volume-off" : (d->volume < 50 ? "volume-2" : "volume");
            c.value = d->muted ? "静音" : (to_string(d->volume) + "%");
            c.progress = d->muted ? 0.f : (d->volume / 100.f);
            c.showProgress = true;
            c.overLimit = !d->muted && d->volume > 100;
            c.inactive = d->muted;
            showOsd(c);
        }
    }
    const Audio::Device *src = nullptr;
    for (const auto &d : audio->devices) {
        if (d.kind == Audio::Input && d.active) {
            src = &d;
            break;
        }
    }
    if (src) {
        if (!osdTracker.sourceSeen) {
            osdTracker.sourceSeen = true;
            osdTracker.sourceId = src->id;
            osdTracker.sourceMuted = src->muted;
        } else if (src->id != osdTracker.sourceId) {
            osdTracker.sourceId = src->id;
            osdTracker.sourceMuted = src->muted;
        } else if (src->muted != osdTracker.sourceMuted) {
            osdTracker.sourceMuted = src->muted;
            OsdContent c;
            c.kind = OsdKind::Microphone;
            c.icon = src->muted ? "microphone-off" : "microphone";
            c.value = src->muted ? "麦克风已静音" : "麦克风已开启";
            c.showProgress = false;
            c.inactive = src->muted;
            showOsd(c);
        }
    }
}
void Controls::observeNoticesForOsd() {
    if (!notices)
        return;
    const bool dnd = notices->dnd;
    if (!osdTracker.dndSeen) {
        osdTracker.dndSeen = true;
        osdTracker.dnd = dnd;
        return;
    }
    if (dnd != osdTracker.dnd) {
        osdTracker.dnd = dnd;
        OsdContent c;
        c.kind = OsdKind::Dnd;
        c.icon = dnd ? "bell-off" : "bell";
        c.value = dnd ? "勿扰模式已开启" : "勿扰模式已关闭";
        c.showProgress = false;
        c.inactive = !dnd;
        showOsd(c);
    }
}
void Controls::observeMediaForOsd() {
    const auto view = mediaView();
    if (!osdTracker.mediaSeen) {
        osdTracker.mediaSeen = true;
        osdTracker.mediaIdentity = view.identity;
        osdTracker.mediaTitle = view.title;
        return;
    }
    const bool switchedTrack = view.has && view.playing && !view.title.empty() && !osdTracker.mediaTitle.empty() &&
                               view.title != osdTracker.mediaTitle && view.identity == osdTracker.mediaIdentity;
    osdTracker.mediaIdentity = view.identity;
    osdTracker.mediaTitle = view.title;
    if (switchedTrack) {
        OsdContent c;
        c.kind = OsdKind::Media;
        c.icon = "music";
        c.value = view.title;
        c.showProgress = false;
        showOsd(c);
    }
}
void Controls::addPoll(vector<pollfd> &fds) {
    fds.push_back({notices->fd, POLLIN, 0});
    fds.push_back({media->fd, POLLIN, 0});
    if (lyrics && lyrics->fd() >= 0)
        fds.push_back({lyrics->fd(), POLLIN, 0});
    if (audio)
        fds.push_back({audio->fd, POLLIN, 0});
    if (tray)
        fds.push_back({tray->fd, POLLIN, 0});
    if (standalone)
        fds.push_back({standalone->fd, POLLIN, 0});
    if (calendarStore && calendarStore->fd >= 0)
        fds.push_back({calendarStore->fd, POLLIN, 0});
    if (spectrum)
        fds.push_back({spectrum->fd, POLLIN, 0});
}
void Controls::dispatch(const vector<pollfd> &fds) {
    for (auto &p : fds) {
        if (!(p.revents & POLLIN))
            continue;
        if (p.fd == notices->fd)
            notices->drain();
        if (p.fd == media->fd)
            media->drain();
        if (lyrics && lyrics->fd() >= 0 && p.fd == lyrics->fd())
            lyrics->drain(micros() / 1000);
        if (audio && p.fd == audio->fd)
            audio->drain();
        if (tray && p.fd == tray->fd)
            tray->drain();
        if (standalone && p.fd == standalone->fd) {
            standalone->drain();
            if (standalone->revision != deviceRevision) {
                deviceRevision = standalone->revision;
                devices = standalone->state;
                deviceChanged = true;
                observeDevicesForOsd();
                trace("devices_state", "brightness=%d battery=%d network=%d bluetooth=%d",
                      devices.brightness.available, devices.battery.available, devices.network.wifiAvailable,
                      devices.bluetooth.available);
                refresh(Control::Brightness);
                refresh(Control::Battery);
                refresh(Control::Network);
                refresh(Control::Bluetooth);
            }
        }
        if (calendarStore && calendarStore->fd >= 0 && p.fd == calendarStore->fd) {
            calendarStore->drain();
            if (calendarStore->revision != calendarRevision) {
                calendarRevision = calendarStore->revision;
                calendar.known = true;
                calendar.events = calendarStore->allEvents;
                calendar.zones = calendarStore->worldClockZones;
                refresh(Control::Calendar);
            }
        }
        if (spectrum && p.fd == spectrum->fd && spectrum->drain()) {
            if (onVisualUpdate)
                onVisualUpdate();
            if (flyout && flyout->owner.type == Control::Music)
                flyout->requestUpdateOnly();
        }
    }
}
bool Controls::tick() {
    bool changed = false;
    ripple.prune(micros());
    syncSpectrum();
    if (lyrics)
        lyrics->update(lyricsPlayback(player()), micros() / 1000, config.preferTranslatedLyrics);
    if (calendarStore && calendarStore->revision != calendarRevision) {
        calendarRevision = calendarStore->revision;
        calendar.known = true;
        calendar.events = calendarStore->allEvents;
        calendar.zones = calendarStore->worldClockZones;
        refresh(Control::Calendar);
        changed = true;
    }
    if (deviceChanged) {
        deviceChanged = false;
        changed = true;
    }
    if (media->revision != mediaRevision) {
        mediaRevision = media->revision;
        auto p = player();
        string state = p ? p->key + (p->playing ? "1" : "0") + p->title + p->identity : "";
        if (state != displayedTrack) {
            displayedTrack = std::move(state);
            trace("media_state", "players=%zu playing=%d", media->players.size(), p && p->playing);
            changed = true;
        }
        if (onVisualUpdate)
            onVisualUpdate();
        refresh(Control::Music);
    }
    {
        const auto view = mediaView();
        const string signature = (view.has ? "1" : "0") + string(view.playing ? "1" : "0") + "|" + view.title +
                                 "|" + view.artist + "|" + view.album + "|" + view.art + "|" + view.identity + "|" +
                                 view.lyric + "|" + view.nextLyric + "|" +
                                 (view.hasLyric ? "1" : "0") + (view.hasPlayer ? "1" : "0") +
                                 (view.canPrev ? "1" : "0") + (view.canToggle ? "1" : "0") +
                                 (view.canNext ? "1" : "0") + (view.canSeek ? "1" : "0");
        if (signature != displayedMedia) {
            const bool wasPresent = !displayedMedia.empty();
            displayedMedia = signature;
            observeMediaForOsd();
            if (wasPresent || view.has) {
                changed = true;
                if (onVisualUpdate)
                    onVisualUpdate();
                refresh(Control::Music);
            }
        }
    }
    const bool centerOpen = flyout && !flyout->finished && flyout->owner.type == Control::Center;
    const bool leftEdgeNotice = config.noticePosition.ends_with("left");
    const bool sidebarCovers =
        (sidebar && !sidebar->isFinished() && (!leftEdgeNotice || sidebar->activePage() == "notifications")) ||
        (leftSidebar && !leftSidebar->isFinished() && leftEdgeNotice);
    const bool center = (flyout && !flyout->closing && flyout->owner.type == Control::Center) ||
                        (sidebar && !sidebar->isClosing() &&
                         (!leftEdgeNotice || sidebar->activePage() == "notifications"));
    if (holding != center) {
        holding = center;
        notices->suppress(center);
    }
    bool updated = noticeRevision != notices->revision;
    if (updated) {
        noticeRevision = notices->revision;
        observeNoticesForOsd();
        trace("notices", "connected=%d count=%zu popups=%zu dnd=%d", notices->connected, notices->history.size(),
              size_t(ranges::count(notices->history, true, &Notices::Entry::popup)), notices->dnd);
        refresh(Control::Center);
        changed = true;
    }
    const bool hideToasts = suppressed || centerOpen || sidebarCovers || notices->dnd;
    if (hideToasts || (toasts && toasts->finished))
        toasts.reset();
    if (!hideToasts && !toasts && ranges::any_of(notices->history, &Notices::Entry::popup)) {
        wl_output *primary = wayland.outputs().empty() ? nullptr : wayland.outputs().front().output;
        toasts = make_unique<ToastStack>(*this, wayland, context, primary);
        if (!toasts->initialize())
            toasts.reset();
    } else if (toasts && updated)
        toasts->refresh();
    if (audio && audio->revision != audioRevision) {
        audioRevision = audio->revision;
        observeAudioForOsd();
        trace("audio_state", "connected=%d devices=%zu", audio->connected, audio->devices.size());
        auto d = sink();
        int level = !d ? -2 : d->muted ? -1 : d->volume;
        changed |= level != displayedLevel;
        displayedLevel = level;
        refresh(Control::Volume);
    }
    if (tray && tray->revision != trayRevision) {
        trayRevision = tray->revision;
        trace("tray_state", "items=%zu rows=%zu", tray->items.size(), tray->menu.size());
        if (flyout && ((flyout->owner.type == Control::Item && !item(flyout->owner.key)) ||
                       (flyout->owner.type == Control::Drawer && tray->items.empty())))
            dismissPopups();
        if (itemsRevision != tray->itemsRevision) {
            itemsRevision = tray->itemsRevision;
            changed = true;
            refresh(Control::Drawer);
        }
        refresh(Control::Item);
        if (flyout && flyout->owner.type == Control::Drawer)
            refresh(Control::Drawer);
    }
    if (flyout && flyout->finished) {
        flyout.reset();
        trace("popup_unmapped");
    }
    if (overlay && overlay->isFinished()) {
        overlay.reset();
        trace("music_overlay_unmapped", "");
    }
    if (overlay)
        overlay->tick();
    if (osd && osd->isFinished()) {
        osd.reset();
        trace("osd_unmapped", "reason=finished");
    }
    if (osd)
        osd->tick();
    if (sidebar && sidebar->isFinished()) {
        if (focusedSurface && focusedSurface == sidebar->wlSurface())
            focusedSurface = nullptr;
        sidebar.reset();
        trace("sidebar_unmapped");
    }
    if (sidebar)
        sidebar->tick();
    if (leftSidebar && leftSidebar->isFinished()) {
        if (focusedSurface && focusedSurface == leftSidebar->wlSurface())
            focusedSurface = nullptr;
        leftSidebar.reset();
        trace("left_sidebar_unmapped");
    }
    if (leftSidebar)
        leftSidebar->tick();
    if (deadline && micros() >= deadline) {
        deadline = 0;
        if (suppressed)
            dismiss();
        else if (hovered.type == Control::None)
            dismissPopups();
        else
            show(hovered, anchor, false, hoverOutput);
    }
    if (flyout)
        flyout->tick();
    return changed;
}
void Controls::triggerClockRollover(clock_easter::Tier tier) {
    if (tier == clock_easter::Tier::None)
        return;
    clockRollover.trigger(tier, micros());
    if (flyout)
        flyout->notifyClockRollover(tier);
    if (sidebar && !sidebar->isClosing())
        sidebar->triggerClockRollover(tier);
    if (onClockRollover)
        onClockRollover(tier);
}

int Controls::timeoutMs() const {
    auto next = deadline;
    if (flyout && flyout->due() && (!next || flyout->due() < next))
        next = flyout->due();
    if (osd && osd->due() && (!next || osd->due() < next))
        next = osd->due();
    if (sidebar && sidebar->due() && (!next || sidebar->due() < next))
        next = sidebar->due();
    if (leftSidebar && leftSidebar->due() && (!next || leftSidebar->due() < next))
        next = leftSidebar->due();
    return next ? max(0LL, (next - micros() + 999) / 1000) : -1;
}
