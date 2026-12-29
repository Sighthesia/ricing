#pragma once
#include "calendar_store.h"
#include "cards.h"
#include "config_snapshot.h"
#include "config_store.h"
#include "launcher_motion.h"
#include "power_policy.h"
#include "right_sidebar.h"
#include "sidebar_chart.h"
#include "style.h"
#include "ui_controls.h"
#include "wayland/text_input_service.h"
#include "core/ui_phase.h"
#include "render/core/texture_manager.h"
#include "ui/controls/glyph.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <glib.h>
#include <future>
#include <thread>
#include <linux/input-event-codes.h>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace sidebar {
using namespace std;
using namespace lazer;

constexpr float kContentW = 400.f;
constexpr float kRailExpandedW = 170.f;
constexpr float kRailCollapsedW = 70.f;
constexpr float kFlingReserveW = 360.f;
constexpr float kSurfaceW = kFlingReserveW + kContentW + kRailExpandedW; // 930px
constexpr float kTitleBandH = 52.f;
constexpr float kRailContentTop = 62.f;
constexpr float kRailNavH = 46.f;
constexpr float kRailNavPitch = 50.f;
constexpr float kRailSubRowH = 28.f;
constexpr float kSectionHeaderH = lazer::sectionHeaderH;
// Content column for hero/control cards and section bodies (kept inset).
constexpr float kSectionX = 12.f;
constexpr float kSectionW = kContentW - 24.f; // 376px
// Full-bleed section surface, matching the settings panel's category blocks.
constexpr float kSectionSurfaceX = 0.f;
constexpr float kSectionSurfaceW = kContentW;
constexpr float kSectionGap = lazer::sectionGap;

struct SRect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

struct PageDef {
    const char *key;
    const char *title;
    const char *iconPath;
};

constexpr array<PageDef, 6> kPages = {{
    {"notifications", "通知", "icons/bell.svg"},
    {"audio", "音频", "../bar/icons/volume.svg"},
    {"network", "网络", "../bar/icons/wifi.svg"},
    {"bluetooth", "蓝牙", "../bar/icons/bluetooth.svg"},
    {"battery", "电池", "../bar/icons/battery.svg"},
    {"calendar", "日历", "icons/clock.svg"},
}};

struct SubSectionDef {
    const char *key;
    const char *label;
    const char *iconPath;
};

inline vector<SubSectionDef> defaultSubSections(int pageIdx) {
    switch (pageIdx) {
    case 0:
        return {{"all", "全部", "icons/bell.svg"}, {"sticky", "置顶", "icons/pin.svg"}};
    case 1:
        return {{"output", "输出", "../bar/icons/volume.svg"},
                {"input", "输入", "icons/chat.svg"},
                {"apps", "应用", "icons/apps.svg"},
                {"config", "配置", "icons/settings.svg"}};
    case 2:
        return {{"wifi", "Wi-Fi", "../bar/icons/wifi.svg"},
                {"wired", "有线", "../bar/icons/network-wired.svg"},
                {"profiles", "配置", "icons/library.svg"}};
    case 3:
        return {{"paired", "已配对", "../bar/icons/bluetooth.svg"},
                {"nearby", "附近", "icons/search.svg"}};
    case 4:
        return {{"health", "健康", "../bar/icons/battery-100.svg"},
                {"history", "历史", "icons/system-monitor.svg"},
                {"power", "电源", "../bar/icons/power-bolt.svg"}};
    case 5:
        return {{"calendar", "月历", "icons/layout.svg"},
                {"agenda", "日程", "icons/playlist.svg"},
                {"clocks", "时钟", "icons/globe.svg"},
                {"ticktick", "滴答清单", "icons/clipboard.svg"}};
    default:
        return {};
    }
}

inline SubSectionDef findSubDef(int pageIdx, string_view key) {
    for (const auto &d : defaultSubSections(pageIdx))
        if (d.key == key)
            return d;
    return {"", "", ""};
}

inline int pageIndexOf(string_view key) {
    for (int i = 0; i < int(kPages.size()); ++i)
        if (kPages[i].key == key)
            return i;
    return 0;
}

inline string pctText(int n) { return n < 0 ? "—" : to_string(n) + "%"; }

inline string fmtDuration(int seconds) {
    if (seconds <= 0)
        return {};
    int mins = (seconds + 30) / 60;
    int h = mins / 60, m = mins % 60;
    if (h > 0)
        return to_string(h) + "h " + to_string(m) + "m";
    return to_string(max(1, m)) + "m";
}

inline string fmtFixed1(double v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.1f", v);
    return buf;
}

inline string fmtFixed2(double v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.2f", v);
    return buf;
}

inline string fmtHistoryTime(int64_t tsSec, int spanSec) {
    if (tsSec <= 0)
        return {};
    g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(tsSec);
    if (!dt)
        return {};
    g_autofree char *s = g_date_time_format(dt, spanSec >= 172800 ? "%m-%d" : "%H:%M");
    return s ? string(s) : string{};
}

inline string volGlyph(bool muted, int volume) {
    if (muted || !volume)
        return "volume-3";
    return volume < 50 ? "volume-2" : "volume";
}

inline int rssiToPercent(int rssi) {
    if (rssi <= -500)
        return -1;
    return clamp(int(lround(double(rssi + 100) * 100.0 / 60.0)), 0, 100);
}

// NotificationCenterLogic.js staggerEase: 42ms lead-in, 42ms step per slot, 300ms OutCubic.
inline float staggerEase(float progress, int slot) {
    if (progress >= 1.f)
        return 1.f;
    if (progress <= 0.f)
        return 0.f;
    const int s = clamp(slot, 0, 6);
    const float start = 0.07f + float(s) * 0.07f;
    const float local = (progress - start) / 0.50f;
    if (local <= 0.f)
        return 0.f;
    if (local >= 1.f)
        return 1.f;
    const float inv = 1.f - local;
    return 1.f - inv * inv * inv;
}

enum class TextField {
    None,
    WifiPassword,
    HiddenSsid,
    HiddenPassword,
    ProfileAddresses,
    ProfileGateway,
    ProfileDns,
    BtAlias,
    EventTitle,
    EventTime,
    TickTickUrl,
    ChargeStart,
    ChargeEnd,
};

enum class SubDrawerKind { None, AudioRoute, NetworkProfile, BluetoothDetail };

struct SAction {
    enum Type {
        Close,
        ToggleRail,
        NavPage,
        RailSubItem,
        SectionHeader,
        SectionGrip,
        Dnd,
        ClearAll,
        NoticeRead,
        NoticeDismiss,
        NoticeAction,
        // Audio
        Device,
        PortSelect,
        Mute,
        Volume,
        OpenRouteDrawer,
        RouteSelect,
        CardProfileSelect,
        // Network
        WifiToggle,
        WifiScan,
        WifiConnect,
        WifiDisconnect,
        WifiForget,
        WifiErrorDismiss,
        WifiErrorForgetRetry,
        WifiPwSubmit,
        WifiPwCancel,
        HiddenToggle,
        HiddenSubmit,
        HiddenCancel,
        WiredProfileToggle,
        VpnToggle,
        OpenProfileDrawer,
        ProfileAutoToggle,
        ProfileMethodSet,
        ProfileSave,
        ProfileDelete,
        // Bluetooth
        BtToggle,
        BtDiscoverableToggle,
        BtScan,
        BtDeviceConnect,
        BtDevicePair,
        OpenBtDrawer,
        BtTrustedToggle,
        BtBlockedToggle,
        BtAliasSave,
        BtForget,
        // Battery
        BatterySpan,
        BatteryRefresh,
        LidToggle,
        EnergyModeSet,
        EnergyOptionToggle,
        PowerProfileSet,
        PowerKeepOnRebootToggle,
        ChargeThresholdToggle,
        ChargeLimitSlider,
        ChargeLimitOff,
        ChargeScheduleToggle,
        ChargeDay,
        ChargeOnce,
        ChargeScheduleStep,
        ChargeScheduleSave,
        // Calendar
        CalPrev,
        CalToday,
        CalNext,
        CalSelectDay,
        CalToggleAddEvent,
        CalAddEventSave,
        CalAddEventCancel,
        CalToggleEventDone,
        CalDeleteEvent,
        CalOpenTimeEdit,
        CalStepEditDate,
        ToggleFold,
        CalAddZone,
        CalRemoveZone,
        TickTickToggle,
        TickTickAddUrl,
        TickTickRemoveUrl,
        TickTickRefresh,
        // Shared
        FocusField,
        DrawerBack,
    } type = Close;
    int id = 0;
    Audio::Kind kind = Audio::Output;
    uint32_t device = 0;
    string key{};
    string extra{};
    // Distinguish controls that invoke the same command across scene rebuilds.
    enum Origin { Regular, Disclosure, Shortcut } origin = Regular;
    bool operator==(const SAction &) const = default;
};

struct SRegion {
    SRect rect{};
    SAction action{};
    Box *hover = nullptr;
    Node *overlay = nullptr;
    float radius = 0.f;
    enum Layer { Content, Header, Rail, Drawer } layer = Content;
    Tween level{};
    Pulse pulse{};
    SliderTick slider{};
    Node *pressNode = nullptr;
    Tween pressT{};
    ui_controls::SwitchHandles toggleSw{};
    float toggleX = 0.f, toggleY = 0.f;
    bool toggleChecked = false;
};

struct WaveSlot {
    Node *node = nullptr;
    float baseX = 0.f;
    float baseY = 0.f;
    int slot = 0;
};

struct SectionState {
    bool expanded = true;
    Tween openT{};
    Tween chevronT{};
    long long flashStart = 0;
    SectionState() {
        openT.jump(1.f);
        chevronT.jump(0.f);
    }
};

struct SectionMetric {
    string key;
    bool expanded = true;
    float topY = 0.f;
    float bottomY = 0.f;
    float headerCenterY = 0.f;
};

struct FlingCard {
    Notices::Entry entry;
    Node *node = nullptr;
    float startX = 20.f;
    float startY = 0.f;
    float vx = -0.5f;
    float vy = 0.f;
    float dragX = 0.f;
    float dragY = 0.f;
    long long startUs = 0;
    long long lastUs = 0;
    bool fromClearAll = false;
};

struct RollDigit {
    Node *strip = nullptr;
    float digitH = 30.f;
    int target = 0;
    float current = 0.f, from = 0.f;
    long long start = 0;
    bool active = false;
};
} // namespace sidebar

struct RightSidebar::Impl : TextInputClient {
    using string = std::string;
    using string_view = std::string_view;
    template <class T> using vector = std::vector<T>;
    template <class T, size_t N> using array = std::array<T, N>;
    template <class K, class V> using map = std::map<K, V>;
    template <class T> using set = std::set<T>;
    template <class A, class B> using pair = std::pair<A, B>;
    template <class T> using optional = std::optional<T>;
    using Look = lazer::Look;
    using Tween = lazer::Tween;
    using SRect = sidebar::SRect;
    using SAction = sidebar::SAction;
    using SRegion = sidebar::SRegion;
    using WaveSlot = sidebar::WaveSlot;
    using SectionState = sidebar::SectionState;
    using SectionMetric = sidebar::SectionMetric;
    using FlingCard = sidebar::FlingCard;
    using RollDigit = sidebar::RollDigit;
    using TextField = sidebar::TextField;
    using SubDrawerKind = sidebar::SubDrawerKind;

    RightSidebar &self;
    Controls &host;
    wl_output *output = nullptr;
    zwlr_layer_surface_v1 *role = nullptr;

    Node root;
    Node *contentNode = nullptr;
    Node *railNode = nullptr;
    Node *titleBand = nullptr;
    Label *outTitleLbl = nullptr;
    Label *inTitleLbl = nullptr;
    Node *scrollClip = nullptr;
    Node *scrollBody = nullptr;
    Box *scrollThumb = nullptr;
    Node *flingLayer = nullptr;
    Node *drawerClip = nullptr;
    Node *drawerNode = nullptr;
    Node *drawerScrollClip = nullptr;
    Node *drawerScrollBody = nullptr;
    Box *railMark = nullptr;
    vector<Node *> spinNodes;
    long long spinStart = 0;

    Look look{};
    Color panelBg{}, sectionBg{}, cardBg{}, actionBg{}, actionHover{}, primaryHover{}, dividerCol{}, inkColor{}, secondary{}, accent{},
        selectedFill{}, notifRailBg{}, greenCol{}, amberCol{}, errorCol{};

    vector<SRegion> regions;
    vector<WaveSlot> waveSlots;
    optional<SAction> pressed, flash, dragAction;
    SRect dragRect{};
    long long flashStart = 0;

    // Navigation & section layout state
    int pageIdx = 0;
    int pageSlideSign = 1;
    string outgoingTitle;
    bool railExpanded = true;
    bool stickyOnly = false;
    array<vector<string>, 6> sectionOrders;
    array<map<string, SectionState>, 6> sectionStates;
    vector<SectionMetric> sectionMetrics;
    set<string> activeSubKeys;
    set<string> expandedSubKeys;
    string jumpedSectionKey;
    bool jumpedSeen = false;
    long long jumpedStartUs = 0;

    // Rail & section drag-to-reorder state
    struct ReorderDrag {
        bool active = false;
        bool fromRail = false;
        bool dragging = false;
        int page = 0;
        string key;
        float startY = 0.f;
        float subColTopY = 0.f;
    } reorder;

    // Notifications fling & staggered clear state
    vector<FlingCard> flingingCards;
    set<uint32_t> flingingIds;
    set<uint32_t> pendingRemoveIds;
    vector<pair<Notices::Entry, float>> clearQueue;
    long long clearNextUs = 0;
    long long clearTailUs = 0;
    bool clearingAll = false;
    map<uint32_t, float> notifCardY;

    // Horizontal slide-in sub-drawer state
    SubDrawerKind drawerKind = SubDrawerKind::None;
    SubDrawerKind closingDrawerKind = SubDrawerKind::None;
    Tween drawerT{};
    Tween drawerScrollT{};
    float drawerMaxScroll = 0.f;
    // Audio route drawer payload
    Audio::Kind routeStreamKind = Audio::Stream;
    uint32_t routeStreamId = 0;
    string routeStreamTitle;
    // Network profile drawer payload
    bool profileChanged() const;
    bool confirmDelete = false, addUrlOpen = false, remoteEvent = false;
    string editProfileUuid;
    string editProfileName;
    string editProfileKind;
    bool editProfileAuto = true;
    string editProfileMethod = "auto";
    string editProfileAddrs;
    string editProfileGateway;
    string editProfileDns;
    // Bluetooth detail drawer payload
    string btDetailAddr;
    string btAliasInput;

    // Inline form & text input state
    TextField activeField = TextField::None;
    long long caretStartUs = 0;
    string wifiPromptSsid, wifiPassword;
    void resetWifiForms();
    string hiddenSsid, hiddenPassword;

    // Battery schedule text draft
    string chargeStartInput = "22:00", chargeEndInput = "05:30";

    string powerError;
    lazer::Tween profileSlide, energySlide;
    bool modeInit = false;

    // Calendar UI state
    int viewYear = 0, viewMonth = 0;
    string selectedDate;
    bool addEventOpen = false;
    string newEventTitle, newEventTime;
    string editingEventId, editDateKey;
    enum Fold { Energy, Charging, Cities, Agenda, Subscription, HiddenNetwork, FoldCount };
    array<Tween, FoldCount> folds{};
    Fold followingFold = FoldCount;
    float followBottom = 0.f;
    void setFold(Fold id, bool open);
    void actionRow(Node &parent, Renderer &r, float y, float w, string_view title, string_view icon,
                   SAction action, bool busy, optional<float> expansion = std::nullopt);
    float disclosure(Node &parent, Renderer &r, float y, float w, Fold id, string_view title, string_view icon,
                     SAction action, const std::function<float(Node &)> &draw);
    string ticktickNewUrl;
    long long clockDue = 0;
    gint64 lastClockSec = 0;
    RollDigit clockDigits[6]{};
    string clockDateKey;
    bool clockInit = false;

    // Motion clocks
    Tween reveal{}, railW{}, scrollT{}, waveT{}, titleSwapT{};
    array<Tween, 6> railSubT{};
    Tween dndSlotT{}, clearSlotT{}, netScanSlotT{}, btScanSlotT{};
    launcher::Trail railTrail{};
    float maxScroll = 0.f;
    float originX = 0.f, originY = 0.f;
    float px = -1.f, py = -1.f;
    uint32_t lastWheel = 0;
    vector<InputRect> lastInputRegion;
    bool keyboardExclusive = false;

    bool closing = false, finished = false, dirty = true, moving = false, reduce = false;
    int waveSlotCounter = 0;

    Impl(RightSidebar &s, Controls &h, wl_output *out);

    // Settings persistence
    void loadSettings();
    void saveRailExpanded();
    void saveSectionLayout();
    void ensureCalendarNow();
    void syncKeyboardMode();
    void syncInputRegion();

    // Audio / Calendar lookups
    const Audio::Device *findAudio(Audio::Kind kind, uint32_t id) const;
    const Audio::Card *findBtCard(string_view btAddr) const;
    int todayPendingEventCount() const;
    vector<CalendarState::Event> eventsForDate(string_view dk) const;
    bool hasEventsOnDate(string_view dk) const;
    vector<string> worldClockZones() const;

    // Shared UI primitives
    Label *line(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth, float size = 13.f,
                FontWeight weight = FontWeight::Normal, bool dim = false, optional<Color> customColor = std::nullopt);
    Label *monoLine(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth, float size = 11.f,
                    FontWeight weight = FontWeight::Normal, bool dim = false, optional<Color> customColor = std::nullopt,
                    bool rightAlign = false);
    void glyph(Node &parent, Renderer &r, string_view name, float cx, float cy, float size, Color color);
    void addAction(Node &n, SRect rect, SAction a, float radius = 0.f,
                   SRegion::Layer layer = SRegion::Content);
    void addSpinner(Node &parent, float x, float y, float size);
    void registerWave(Node *node, float x, float y);

    // Collapsible section host primitives
    struct SectionBuild {
        Node *sec = nullptr;
        Node *drawer = nullptr;
        Node *body = nullptr;
        string key;
        float topY = 0.f;
        float openFrac = 1.f;
        float savedOx = 0.f, savedOy = 0.f;
    };
    SectionBuild beginSection(Node &parent, Renderer &r, float y, string_view key, string_view title,
                              string_view iconRel, string_view summary = {}, optional<Color> summaryCol = std::nullopt,
                              bool summaryMono = false, bool draggable = true);
    float finishSection(SectionBuild &sb, float bodyContentH, float viewH);

    // Shared lazer settings controls
    void splitSliderRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                        string_view valueTxt, float frac, SAction act, int sliderVal, bool muted = false,
                        bool enabled = true, SRegion::Layer layer = SRegion::Content);
    void toggleRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt, bool checked,
                   SAction act, bool enabled = true, SRegion::Layer layer = SRegion::Content);
    void twoLineToggleRow(Node &parent, Renderer &r, float x, float y, float w, string_view titleTxt,
                          string_view subTxt, bool checked, SAction act, bool enabled = true,
                          SRegion::Layer layer = SRegion::Content);
    void actionButton(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                      string_view iconSvg, SAction act, bool active = false, bool enabled = true, bool busy = false,
                      bool danger = false, SRegion::Layer layer = SRegion::Content);
    void selectableRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                       string_view stateTxt, bool selected, SAction act, optional<Color> stateColor = std::nullopt,
                       SRegion::Layer layer = SRegion::Content);
    void textFieldRow(Node &parent, Renderer &r, float x, float y, float w, TextField field, string_view value,
                      string_view placeholder, bool secret = false, SRegion::Layer layer = SRegion::Content);
    void kvRow(Node &parent, Renderer &r, float x, float y, float w, string_view k, string_view v, bool mono = true,
               optional<Color> valColor = std::nullopt);
    void syncClockDigits(bool snap = false);

    // Page & Drawer builders
    float buildNotifications(Node &body, Renderer &r, float viewH);
    float buildAudio(Node &body, Renderer &r, float viewH);
    float buildNetwork(Node &body, Renderer &r, float viewH);
    float buildBluetooth(Node &body, Renderer &r, float viewH);
    float buildBattery(Node &body, Renderer &r, float viewH);
    float buildCalendar(Node &body, Renderer &r, float viewH);
    void buildSubDrawer(Renderer &r, float viewH);
    float buildAudioRouteDrawer(Node &body, Renderer &r, float w);
    float buildNetProfileDrawer(Node &body, Renderer &r, float w);
    float buildBtDetailDrawer(Node &body, Renderer &r, float w);

    // Core lifecycle
    void rebuild(Renderer &r);
    void recomputeViewportSections(float viewH);
    const SRegion *hit() const;
    void prepare();
    void adjustSlider(const SAction &a, const SRect &r);
    void openDrawer(SubDrawerKind kind);
    void closeDrawer();
    void startNotificationFling(const Notices::Entry &entry, float startY, bool fromClearAll);
    void startClearAllAnimated();
    void invoke(const SAction &a);
    TextField editingField = TextField::None;
    size_t cursor = 0, anchor = 0;
    string composition;
    int imeX = 0, imeY = 0;
    void syncEditor();
    void insertText(string_view value);
    TextInputState textInputState() const override;
    void textInputApplyEdit(const TextInputEdit &edit) override;
    void textInputResetPreedit() override;
    void textInputActivated(TextInputService &) override {}
    void textInputDeactivated(TextInputService &) override { textInputResetPreedit(); }
    std::future<string> paste;
    TextField pasteField = TextField::None;
    long long pasteStart = 0;
    bool canAddEvent() const;
    bool validSubscription() const;
    string *fieldBuffer(TextField f);
    void submitActiveField();
    void handleKey(const KeyboardEvent &e);
};
