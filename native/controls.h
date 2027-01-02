#pragma once
#include "audio.h"
#include "calendar_store.h"
#include "clock_easter.h"
#include "device_state.h"
#include "devices.h"
#include "feedback.h"
#include "osd.h"
#include <optional>
#include <unordered_map>
#include "media.h"
#include "lyrics.h"
#include "bar_state.h"
#include "panel.h"
#include "ripple.h"
#include "spectrum.h"
#include "tray.h"
#include <poll.h>

struct Control {
    enum Type {
        None,
        Volume,
        Item,
        Drawer,
        System,
        Calendar,
        Center,
        Music,
        Settings,
        Bluetooth,
        Brightness,
        Battery,
        Network,
        Screenshot,
        Context,
        Hint
    } type = None;
    std::string key;
    std::string instanceKey;
    unsigned instance = 0;
    int section = -1;
    int index = -1;
    bool operator==(const Control &) const = default;
};

class Flyout;
class MusicOverlay;
class OsdOverlay;
class RightSidebar;
class LeftSidebar;
class ToastStack;
class WallpaperCatalog;
class SystemControlService;

// Shared lifecycle for non-grabbing previews and click-pinned system panels.
class Controls {
    WaylandConnection &wayland;
    RenderContext &context;
    std::unique_ptr<Flyout> flyout;
    std::unique_ptr<MusicOverlay> overlay;
    std::unique_ptr<OsdOverlay> osd;
    std::unique_ptr<RightSidebar> sidebar;
    std::unique_ptr<LeftSidebar> leftSidebar;
    wl_surface *focusedSurface = nullptr;
    float musicAnchor = 0;
    Control hovered;
    wl_output *hoverOutput = nullptr;
    float anchor = 0;
    long long deadline = 0;
    uint64_t audioRevision = 0, trayRevision = 0, itemsRevision = 0, deviceRevision = 0, calendarRevision = 0;
    int displayedLevel = -2;
    uint32_t lastAxis = 0;
    uint64_t mediaRevision = 0, noticeRevision = 0;
    bool holding = false;
    struct HintReturn {
        bool valid = false;
        Control control{};
        float x = 0.f;
        bool pinned = false;
        bool fromWidget = false;
        wl_output *output = nullptr;
    } hintReturn;
    std::string displayedTrack;
    std::unordered_map<wl_output *, std::vector<std::string>> elidedTrayKeys_;
    struct OsdTracker {
        bool sinkSeen = false;
        uint32_t sinkId = 0;
        int sinkVolume = -1;
        bool sinkMuted = false;

        bool sourceSeen = false;
        uint32_t sourceId = 0;
        bool sourceMuted = false;

        bool brightnessSeen = false;
        int brightnessPercent = -1;

        bool powerProfileSeen = false;
        std::string powerProfile;

        bool bluetoothSeen = false;
        bool bluetoothEnabled = false;

        bool wifiSeen = false;
        bool wifiEnabled = false;

        bool dndSeen = false;
        bool dnd = false;

        bool mediaSeen = false;
        std::string mediaIdentity;
        std::string mediaTitle;
    } osdTracker;
    void show(Control, float x, bool pin, wl_output *output = nullptr);
    bool shouldSuppressOsd(OsdKind kind) const;
    void observeDevicesForOsd();
    void observeAudioForOsd();
    void observeNoticesForOsd();
    void observeMediaForOsd();

  public:
    const BarSettings &config;
    AppIndex &index;
    std::unique_ptr<Notices> notices;
    std::unique_ptr<Media> media;
    // Standalone NetEase / YesPlayMusic lyric session; null while managed or
    // when the bar has no media widget.
    std::unique_ptr<Lyrics> lyrics;
    std::unique_ptr<Spectrum> spectrum;
    std::function<void()> onVisualUpdate;
    std::unique_ptr<ToastStack> toasts;
    const Media::Player *player() const;
    void command(std::string_view, wl_output *output = nullptr);
    std::unique_ptr<Audio> audio;
    std::unique_ptr<Tray> tray;
    // Standalone-mode device backend; null while a Quick host owns devices.
    std::unique_ptr<Devices> standalone;
    // Standalone-mode calendar, lunar, world-clock & TickTick ICS store.
    std::unique_ptr<CalendarStore> calendarStore;
    bool deviceChanged = false;
    Status status;
    DeviceState devices;
    WindowHintState hint;
    CalendarState calendar;
    std::function<void(uint64_t)> onFocusWindow;
    std::function<wl_output *()> resolveOutput;
    std::function<void()> onOpenPreferences;
    std::function<void()> onOpenShortcuts;
    std::function<void()> onPreferencesOpened;
    std::function<void(const std::string &)> onGeocodeCity;
    std::function<void()> onStandaloneConfigChanged;
    WallpaperCatalog *wallpaperCatalog = nullptr;
    SystemControlService *systemControl = nullptr;
    bool wallpaperFilePickerBusy = false;
    bool wallpaperDirPickerBusy = false;
    bool screenshotDirPickerBusy = false;
    std::string wallpaperPathError;
    std::string wallpaperDirError;
    std::string screenshotDirError;
    std::function<void(const std::string &, wl_output *, bool, float, float)> onSetWallpaper;
    std::function<void(int)> onStepWallpaper;
    std::function<void()> onPickWallpaperFile;
    std::function<void()> onPickWallpaperDir;
    std::function<void()> onPickScreenshotDir;
    std::function<void(std::string_view, wl_output *)> onScreenshotAction;
    std::function<void()> onRefreshWallpaperCatalog;
    std::function<void()> onWallpaperPageOpened;
    std::function<bool()> isLayoutMode;
    std::function<void(bool)> onSetLayoutMode;
    bool keepContextOpen() const;
    void syncContextAfterLayout();
    std::optional<lazer::Look> hostLook;
    // Wallpaper-derived surface/adapt tokens; empty until a palette arrives.
    std::optional<Color> themeSurface;
    bool themeAdapt = false;
    uint32_t themeRevision = 0;
    bool light = false;
    bool suppressEffects = false, suppressSpectrum = false;
    RipplePulseService ripple;
    int bluetoothState = 0, bluetoothSignal = 0, bluetoothCharge = -1;
    bool remoteDnd = false, remoteUnread = false, remoteNotices = false;
    bool musicShuffle = false;
    bool suppressed = false;
    clock_easter::Event clockRollover;
    std::function<void(clock_easter::Tier)> onClockRollover;
    void triggerClockRollover(clock_easter::Tier tier);
    // A flyout action can open the launcher or settings panel, which dismisses
    // the popup. Reset it only after its own event handler has returned.
    bool flyoutDispatching = false;
    lazer::ConfigLease *configLease = nullptr;
    // Managed snapshot from the Quick host: metadata, cover fallback and
    // current/next lyric lines. Progress remains on Media's local clock.
    struct RemoteMedia {
        bool known = false, present = false, playing = false;
        bool capsKnown = false, canPrev = false, canToggle = false, canNext = false;
        std::string title, artist, album, art, lyric, nextLyric, identity;
    } remoteMedia;
    // Effective surface state: managed Quick snapshot, or local MPRIS merged
    // with the standalone lyric session. Progress stays on Media's local clock.
    struct MediaView {
        bool has = false, playing = false, hasPlayer = false, hasLyric = false;
        bool canPrev = false, canToggle = false, canNext = false, canSeek = false;
        std::string title, artist, album, art, identity, lyric, nextLyric;
    };
    MediaView mediaView() const;
    std::string displayedMedia;
    void syncLyrics();
    Controls(WaylandConnection &, RenderContext &, const BarSettings &, AppIndex &);
    ~Controls();
    bool updateDevices(std::string_view);
    bool updateWindowHint(std::string_view, wl_output *output, float centerX);
    bool updateWindowHint(WindowHintState next, wl_output *output, float centerX);
    bool updateNotices(std::string_view, std::string &outPosition);
    bool updateCalendar(std::string_view);
    bool updateMedia(std::string_view);
    void resetToasts();
    void setBrightnessPercent(int pct);
    const Audio::Device *sink() const;
    const Tray::Item *item(const std::string &key) const;
    void setElidedTrayKeys(wl_output *output, std::vector<std::string> keys);
    bool isTrayElided(wl_output *output, const std::string &key) const;
    void hover(Control, float x, wl_output *output = nullptr);
    void click(Control, float x, uint32_t button, wl_output *output = nullptr);
    void showMusicOverlay(wl_output *output, float anchorX);
    void closeMusicOverlay(bool immediate = false);
    void showOsd(const OsdContent &content, wl_output *output = nullptr);
    void hideOsd(bool immediate = false);
    void openMusicPanel(wl_output *output = nullptr, float anchorX = 0);
    void openSidebar(std::string_view page, wl_output *output = nullptr);
    void closeSidebar(bool immediate = false);
    void openLeftSidebar(std::string_view page = "settings", int targetRow = -1, wl_output *output = nullptr);
    void closeLeftSidebar(bool immediate = false);
    bool isLeftSidebarOpen() const;
    bool isLeftSidebarOpenPage(std::string_view page) const;
    bool isLeftSidebarOpenOn(wl_output *output) const;
    bool isRightSidebarOpenOn(wl_output *output) const;
    wl_output *leftSidebarTargetOutput() const;
    void setSidebarInsets(int top, int bottom);
    void setKeyboardFocus(wl_surface *surface, bool entered);
    void yieldOtherSidebarEditor(wl_surface *claimingSurface);
    void preferencesChanged();
    void wallpaperCatalogChanged();
    void systemControlChanged();
    void wheel(Control, const PointerEvent &);
    void dismissPopups(bool immediate = false);
    void dismiss(bool immediate = false);
    void dismissForOverlay();
    void outputRemoved(wl_output *output);
    void inside(bool entered);
    void pointer(const PointerEvent &);
    void keyboard(const KeyboardEvent &);
    void addPoll(std::vector<pollfd> &);
    void dispatch(const std::vector<pollfd> &);
    bool tick();
    int timeoutMs() const;
    bool isOpen() const { return bool(flyout); }
    bool isOpenOn(wl_output *output) const;
    void syncSources();
    void syncSpectrum();
    void refresh(Control::Type type = Control::None);
};
