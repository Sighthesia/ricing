#pragma once
#include "notices.h"
#include <array>
#include <string_view>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct ConfigSnapshot;

struct ScreenshotConfig {
    bool freezeScreen = true;
    bool smartDetect = true;
    bool confirmRegion = true;
    bool rememberLastRegion = false;
    bool showMagnifier = true;
    bool showDimensions = true;
    bool hintTop = true;
    bool showCursor = false;
    float dimOpacity = 0.58f;

    bool saveToFile = true;
    bool copyToClipboard = true;
    std::string directory;
    std::string filenamePattern = "screenshot_%Y%m%d_%H%M%S";
    bool appendModeSuffix = true;
    std::string format = "png";
    int quality = 90;
    bool pipeToCommand = false;
    std::string pipeCommand;

    bool ocrEnabled = true;
    std::string ocrBackend = "auto";
    std::string ocrLanguage = "auto";
    std::string ocrPsm = "auto";
    bool ocrAutoCopy = true;
    bool ocrShowResult = true;
    std::string ocrCommand;

    bool operator==(const ScreenshotConfig &) const = default;
};

struct SwitcherConfig {
    std::string style = "grid";       // "grid" | "carousel" | "compact" | "icons"
    bool showThumbnails = true;       // async ext-image-copy-capture-v1 live previews
    std::string defaultScope = "all"; // "all" | "workspace" | "output" | "app"
    float backdropOpacity = 0.28f;    // 0.0 .. 0.70
    int cardScale = 100;              // 80 .. 130 (%)
    bool showHints = true;            // header shortcut hint text

    bool operator==(const SwitcherConfig &) const = default;
};

struct BarSettings {
    Notices::Config notifications;
    ScreenshotConfig screenshot;
    SwitcherConfig switcher;
    std::string noticePosition = "top-right";
    std::string osdPosition = "top";
    int height = 48, margin = 0, volumeStep = 5, brightnessStep = 5, cornerRadius = 16, activeMaxWidth = 240;
    float opacity = 1;
    bool bottom = false, floating = false, light = false, seconds = false, automatic = false;
    bool showDate = true, showActiveIcon = true, showBatteryState = true;
    bool showAudioSpectrum = true;
    bool preferTranslatedLyrics = true;
    bool syncAppThemes = false, syncSystemTheme = true, terminalClearText = true;
    std::string niriAnimationPreset = "squash";
    std::string reducedMotionMode = "off"; // "off", "auto", "on"
    bool reduceEffectsOnBattery = true;
    std::string energyMode;
    bool energyMotion = true, energyGlow = true, energySpectrum = true;
    int mediaMinWidth = 180;
    std::string brightnessReadout = "transient";
    std::string volumeReadout = "transient";
    std::string activeDesktopLabel = "桌面";
    bool networkShowTraffic = false;
    std::string clockTimeFormat = "%H:%M", clockDateFormat = "%Y.%m.%d";
    std::string clockTimeQt = "HH:mm", clockDateQt = "yyyy.MM.dd";
    std::string monoFontFamily = "monospace";
    float monoFontScale = 1;
    std::string uiFontFamily; // empty means follow the system default
    float uiFontScale = 1;
    bool clockRolling = true, clockHasSeconds = false;
    std::string wallpaperPath, wallpaperDir, wallpaperMode = "crop";
    bool wallpaperRecursive = false;
    std::string wallpaperSort = "name";
    std::vector<std::string> wallpaperFavorites;
    int wallpaperCycleInterval = 0; // minutes, 0 = off
    std::string wallpaperCycleOrder = "sequential"; // "sequential" | "random"
    std::string wallpaperParallax = "adaptive";           // "adaptive", "force", "off"
    bool wallpaperParallaxHorizontal = true;              // used in "force" mode
    bool wallpaperParallaxVertical = false;               // used in "force" mode
    std::string wallpaperParallaxMode = "adaptive";       // "fixed", "adaptive"
    std::string wallpaperParallaxSingleAlign = "center";  // "start", "center"
    std::string wallpaperParallaxCurve = "smooth";        // "smooth" (OutCubic), "heavy" (heavy spring), "sync" (tight spring)
    int wallpaperParallaxSpan = 4;
    float wallpaperParallaxZoom = 0.15f;
    bool overviewBackground = false;
    bool overviewBackgroundSolid = false;
    float overviewBackgroundBlur = 0.4f;
    float overviewBackgroundTint = 0.5f;
    bool lockClockAutoPlacement = true;
    std::string themeScheme = "tonal-spot", presetScheme;
    bool themeAdaptation = true;
    bool autoHideFullscreen = true;
    // Automatic switching source: "time" uses autoSunrise/autoSunset,
    // "location" resolves the solar timetable from autoLatitude/autoLongitude
    // (falling back to the manual times when invalid), "system" follows the
    // OS color scheme with a time fallback.
    std::string colorSchemeAutoMode = "time";
    std::string autoLatitude, autoLongitude;
    int sunrise = 390, sunset = 1110;
    std::array<std::vector<std::string>, 3> sections;
    // Parallel to sections: persistent instanceKey (<id>:<idx>) per slot.
    std::array<std::vector<std::string>, 3> instanceKeys;
    // Parallel to sections: per-slot divider alpha & named color from divider:<key>.
    std::array<std::vector<float>, 3> dividerAlphas;
    std::array<std::vector<std::string>, 3> dividerColors;
    struct InstanceStyle {
        bool showTraffic = false;
        bool showBatteryState = true;
        bool showAudioSpectrum = true;
        bool preferTranslatedLyrics = true;
        int mediaMinWidth = 180;
        std::string brightnessReadout = "transient";
        std::string volumeReadout = "transient";
        std::string dividerColor = "default";
        float dividerAlpha = 0.14f;
        bool operator==(const InstanceStyle &) const = default;
    };
    std::unordered_map<std::string, InstanceStyle> instanceStyles;
    const InstanceStyle *instanceStyle(std::string_view key) const {
        if (key.empty())
            return nullptr;
        auto it = instanceStyles.find(std::string(key));
        return it == instanceStyles.end() ? nullptr : &it->second;
    }
    std::vector<std::string> pinnedTrayKeys;
    bool managed = false;
    bool layoutValid = true, flashGlow = true, ripplePulse = true;
    unsigned unsupported = 0;
    bool applyLayout(std::string_view);
    bool contains(std::string_view key) const;
    static BarSettings project(const ConfigSnapshot &);
    static BarSettings load(bool managed = false);
};

struct Status {
    int cpu = -1, memory = -1, brightness = -1, battery = -1;
    bool charging = false;
    std::string network;
    double rxRate = 0, txRate = 0;
    bool operator==(const Status &) const = default;
};

// Never touch potentially blocking kernel drivers on the Wayland thread.
class StatusSource {
    std::mutex mutex;
    std::condition_variable_any wake;
    struct Demand {
        bool monitor, battery, network, brightness;
        bool operator==(const Demand &) const = default;
    } demand{};
    Status latest;
    std::jthread worker;

  public:
    explicit StatusSource(const BarSettings &);
    void configure(const BarSettings &);
    Status read();
};
