#pragma once
#include "calendar_store.h"
#include "cards.h"
#include "config_snapshot.h"
#include "config_store.h"
#include "power_policy.h"
#include "right_sidebar.h"
#include "sidebar_chart.h"
#include "sidebar_shell.h"
#include "style.h"
#include "ui_controls.h"
#include "wayland/text_input_service.h"
#include "render/core/texture_manager.h"
#include "ui/controls/glyph.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <future>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace sidebar {
using namespace std;
using namespace lazer;

struct PageDef {
    const char *key;
    const char *title;
    const char *iconPath;
};

inline constexpr array<PageDef, 6> kRightPages = {{
    {"notifications", "通知", "icons/bell.svg"},
    {"audio", "音频", "../bar/icons/volume.svg"},
    {"network", "网络", "../bar/icons/wifi.svg"},
    {"bluetooth", "蓝牙", "../bar/icons/bluetooth.svg"},
    {"battery", "电池", "../bar/icons/battery.svg"},
    {"calendar", "日历", "icons/clock.svg"},
}};

inline vector<SubSectionDef> rightDefaultSubSections(int pageIdx) {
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
    } type = Dnd;
    int id = 0;
    Audio::Kind kind = Audio::Output;
    uint32_t device = 0;
    string key{};
    string extra{};
    enum Origin { Regular, Disclosure, Shortcut } origin = Regular;
    bool operator==(const SAction &) const = default;
};

struct SRegion {
    SRect rect{};
    SAction action{};
    Box *hover = nullptr;
    Node *overlay = nullptr;
    float radius = 0.f;
    enum Layer { Content, Drawer } layer = Content;
    Tween level{};
    Pulse pulse{};
    SliderTick slider{};
    Node *pressNode = nullptr;
    Tween pressT{};
    ui_controls::SwitchHandles toggleSw{};
    float toggleX = 0.f, toggleY = 0.f;
    bool toggleChecked = false;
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

struct RightSidebar::Impl : sidebar::SidebarDelegate, TextInputClient {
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
    using SectionBuild = sidebar::SectionBuild;
    using FlingCard = sidebar::FlingCard;
    using RollDigit = sidebar::RollDigit;
    using TextField = sidebar::TextField;
    using SubDrawerKind = sidebar::SubDrawerKind;

    Controls &host;
    WaylandConnection &wayland;

    // Palette mirrors synced from SidebarShell::colors().
    Look look{};
    Color panelBg{}, sectionBg{}, cardBg{}, actionBg{}, actionHover{}, primaryHover{}, dividerCol{}, inkColor{},
        secondary{}, accent{}, selectedFill{}, notifRailBg{}, greenCol{}, amberCol{}, errorCol{};
    bool reduce = false;
    bool moving = false;

    // Overlay nodes mounted on shell->contentNode().
    Node *waitLayer = nullptr;
    Node *flingLayer = nullptr;
    Node *drawerClip = nullptr;
    Node *drawerNode = nullptr;
    Node *drawerScrollClip = nullptr;
    Node *drawerScrollBody = nullptr;

    vector<SRegion> regions;
    vector<SRegion> previousRegions;
    optional<SAction> pressed, flash, dragAction;
    SRect dragRect{};
    long long flashStart = 0;
    float originX = 0.f, originY = 0.f;
    float buildOriginY = 0.f;
    float px = -1.f, py = -1.f;

    bool stickyOnly = false;

    // Notifications fling & staggered clear state.
    vector<FlingCard> flingingCards;
    set<uint32_t> flingingIds;
    set<uint32_t> pendingRemoveIds;
    vector<pair<Notices::Entry, float>> clearQueue;
    long long clearNextUs = 0;
    bool clearingAll = false;
    map<uint32_t, float> notifCardY;
    uint32_t pendingNoticeJumpId = 0;

    // Horizontal slide-in sub-drawer state.
    SubDrawerKind drawerKind = SubDrawerKind::None;
    SubDrawerKind closingDrawerKind = SubDrawerKind::None;
    Tween drawerT{};
    lazer::LazerScroll drawerScrollT{};
    float drawerMaxScroll = 0.f;
    Audio::Kind routeStreamKind = Audio::Stream;
    uint32_t routeStreamId = 0;
    string routeStreamTitle;

    bool profileChanged() const;
    bool confirmDelete = false, addUrlOpen = false, remoteEvent = false;
    string editProfileUuid, editProfileName, editProfileKind;
    bool editProfileAuto = true;
    string editProfileMethod = "auto";
    string editProfileAddrs, editProfileGateway, editProfileDns;
    string btDetailAddr, btAliasInput;

    // Legacy inline text input state.
    TextField activeField = TextField::None;
    long long caretStartUs = 0;
    string wifiPromptSsid, wifiPassword;
    void resetWifiForms();
    string hiddenSsid, hiddenPassword;
    string chargeStartInput = "22:00", chargeEndInput = "05:30";
    string powerError;
    Tween profileSlide, energySlide;
    bool modeInit = false;

    // Calendar state.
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
    void actionRow(Node &parent, Renderer &r, float y, float w, string_view title, string_view icon, SAction action,
                   bool busy, optional<float> expansion = std::nullopt);
    float disclosure(Node &parent, Renderer &r, float y, float w, Fold id, string_view title, string_view icon,
                     SAction action, const std::function<float(Node &)> &draw);
    string ticktickNewUrl;
    long long clockDue = 0;
    gint64 lastClockSec = 0;
    clock_easter::RollStrip clockDigits[6]{};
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
    string clockDateKey;
    bool clockInit = false;
    bool calEasterActive(long long nowUs = -1) const;
    void triggerClockRollover(clock_easter::Tier tier);

    // Legacy TextInputClient state.
    TextField editingField = TextField::None;
    size_t cursor = 0, anchor = 0;
    string composition;
    int imeX = 0, imeY = 0;
    std::future<string> paste;
    TextField pasteField = TextField::None;
    long long pasteStart = 0;

    // Declared LAST so shell tears down before Impl members.
    std::unique_ptr<sidebar::SidebarShell> shell;

    Impl(Controls &h, WaylandConnection &w, RenderContext &ctx, wl_output *out);
    ~Impl() override;

    // Helpers.
    void ensureCalendarNow();
    const Audio::Device *findAudio(Audio::Kind kind, uint32_t id) const;
    const Audio::Card *findBtCard(string_view btAddr) const;
    int todayPendingEventCount() const;
    vector<CalendarState::Event> eventsForDate(string_view dk) const;
    bool hasEventsOnDate(string_view dk) const;
    vector<string> worldClockZones() const;

    Label *line(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth, float size = 13.f,
                FontWeight weight = FontWeight::Normal, bool dim = false, optional<Color> customColor = std::nullopt);
    Label *monoLine(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth, float size = 11.f,
                    FontWeight weight = FontWeight::Normal, bool dim = false,
                    optional<Color> customColor = std::nullopt, bool rightAlign = false);
    void glyph(Node &parent, Renderer &r, string_view name, float cx, float cy, float size, Color color);
    void addAction(Node &n, SRect rect, SAction a, float radius = 0.f, SRegion::Layer layer = SRegion::Content);
    void addSpinner(Node &parent, float x, float y, float size);
    void registerWave(Node *node, float x, float y);

    SectionBuild beginSection(Node &parent, Renderer &r, float y, string_view key, string_view title,
                              string_view iconRel, string_view summary = {}, optional<Color> summaryCol = std::nullopt,
                              bool summaryMono = false, bool draggable = true);
    float finishSection(SectionBuild &sb, float bodyContentH, float viewH);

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

    // Page & drawer builders (filterQuery empty = full page, non-empty = single-page in-place filter).
    float buildNotifications(Node &body, Renderer &r, float viewH, string_view filterQuery);
    float buildAudio(Node &body, Renderer &r, float viewH, string_view filterQuery);
    float buildNetwork(Node &body, Renderer &r, float viewH, string_view filterQuery);
    float buildBluetooth(Node &body, Renderer &r, float viewH, string_view filterQuery);
    float buildBattery(Node &body, Renderer &r, float viewH, string_view filterQuery);
    float buildCalendar(Node &body, Renderer &r, float viewH, string_view filterQuery);
    void buildSubDrawer(Node &contentNode, Renderer &r, float topChromeH, float viewH);
    float buildAudioRouteDrawer(Node &body, Renderer &r, float w);
    float buildNetProfileDrawer(Node &body, Renderer &r, float w);
    float buildBtDetailDrawer(Node &body, Renderer &r, float w);

    // Search providers for all 6 pages.
    vector<sidebar::SearchHit> searchNotifications(string_view q) const;
    vector<sidebar::SearchHit> searchAudio(string_view q) const;
    vector<sidebar::SearchHit> searchNetwork(string_view q) const;
    vector<sidebar::SearchHit> searchBluetooth(string_view q) const;
    vector<sidebar::SearchHit> searchBattery(string_view q) const;
    vector<sidebar::SearchHit> searchCalendar(string_view q) const;

    // Interactions.
    const SRegion *hit(float contentX, float topChromeH) const;
    void adjustSlider(const SAction &a, const SRect &r);
    void openDrawer(SubDrawerKind kind);
    void closeDrawer();
    void startNotificationFling(const Notices::Entry &entry, float startY, bool fromClearAll);
    void startClearAllAnimated();
    void invoke(const SAction &a);
    void setActiveField(TextField f);
    void syncEditor();
    void insertText(string_view value);
    TextInputState textInputState() const override;
    void textInputApplyEdit(const TextInputEdit &edit) override;
    void textInputResetPreedit() override;
    void textInputActivated(TextInputService &) override {}
    void textInputDeactivated(TextInputService &) override { textInputResetPreedit(); }
    bool canAddEvent() const;
    bool validSubscription() const;
    string *fieldBuffer(TextField f);
    void submitActiveField();
    bool handleLegacyKey(const KeyboardEvent &e);

    // SidebarDelegate overrides.
    int pageCount() const override { return int(sidebar::kRightPages.size()); }
    sidebar::PageMeta pageMeta(int idx) const override;
    vector<sidebar::SubSectionDef> defaultSubSections(int idx) const override {
        return sidebar::rightDefaultSubSections(idx);
    }
    string pageBadge(int idx) const override;
    bool isSectionOrderPersisted(int idx) const override { return idx > 0; }
    bool isFilterSubMenu(int idx) const override { return idx == 0; }
    set<string> filterActiveSubKeys(int idx) const override;
    bool onFilterSubClick(int idx, string_view subKey) override;
    vector<sidebar::BottomAction> bottomActions(int idx) const override;
    float buildImmediatePage(int idx, Node &body, Renderer &r, float viewH, string_view foldedQuery) override;
    void buildOverlays(Node &contentNode, Renderer &r, float topChromeH, float viewH) override;
    void updateOverlays(float topChromeH, float viewH, bool &movingOut) override;
    void clearOverlayNodes() override;
    void onBeforeCrossPageSearch() override;
    vector<sidebar::SearchHit> searchPage(int idx, string_view foldedQuery) override;
    void onSearchQueryChanged(string_view foldedQuery) override;
    void onJumpToHit(const sidebar::SearchHit &hit) override;
    void onPageSwitched(int oldPage, int newPage) override;
    void onOpen(int idx) override;
    void onClose() override;
    void onLookChanged(const sidebar::SidebarColors &c) override;
    void onPrepareBegin(bool &movingOut, bool &needRebuild) override;
    void onAfterRebuild() override;
    bool hitTestOverlay(float contentLocalX, float sy, float topChromeH) const override;
    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH) override;
    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH) override;
    bool handleKey(const KeyboardEvent &e) override;
    void onPointerLeave() override;
    bool hasInlineEditor() const override { return activeField != TextField::None; }
    bool hasSubDrawerOrConfirmOpen() const override {
        return confirmDelete || drawerKind != SubDrawerKind::None;
    }
    void exitInlineEditor() override;
    void closeSubDrawerOrConfirm() override;
    void releaseLegacyEditor() override;
    long long extraDue() const override;
    void extraTick() override;
};
