#include "bar_state.h"
#include "config_snapshot.h"
#include "power_policy.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <sstream>
#include <stdexcept>
using namespace std;
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

namespace {
template <class T> T value(const Json &obj, const char *key, T fallback) {
    try {
        return obj.value(key, fallback);
    } catch (const Json::exception &) {
        return fallback;
    }
}

template <class T = string> T field(const fs::path &path, T fallback = {}) {
    T result;
    ifstream f(path);
    return f >> result ? result : fallback;
}

vector<fs::path> devices(const char *category) {
    vector<fs::path> result;
    error_code ec;
    for (fs::directory_iterator it(fs::path("/sys/class") / category, ec), end; !ec && it != end; it.increment(ec))
        result.push_back(it->path());
    ranges::sort(result);
    return result;
}

struct Load {
    long long total = 0, idle = 0;
    void sample(Status &s) {
        string key;
        long long user, nice, system, wait, irq, softirq, steal, rest;
        if (ifstream("/proc/stat") >> key >> user >> nice >> system >> rest >> wait >> irq >> softirq >> steal) {
            auto sum = user + nice + system + rest + wait + irq + softirq + steal;
            if (total && sum > total)
                s.cpu = clamp<int>(100 - 100 * (rest + wait - idle) / (sum - total), 0, 100);
            total = sum;
            idle = rest + wait;
        }
        long long mem = 0, n;
        ifstream file("/proc/meminfo");
        string unit;
        while (file >> key >> n >> unit) {
            if (key == "MemTotal:")
                mem = n;
            if (key == "MemAvailable:" && mem > 0) {
                s.memory = 100 - 100 * n / mem;
                break;
            }
        }
    }
};
// Widgets whose registry entry exists but that Quick's ShippedWidgets filter
// never instantiates; native follows the same visible set.
static bool ignoredWidget(const string &id) { return id == "system-monitor"; }

static string qtFormatToStrftime(string format) {
    static const pair<string_view, string_view> tokens[] = {
        {"MMMM", "%B"}, {"MMM", "%b"}, {"MM", "%m"}, {"M", "%m"}, {"dddd", "%A"}, {"ddd", "%a"}, {"dd", "%d"},
        {"d", "%d"},    {"yyyy", "%Y"}, {"yy", "%y"}, {"HH", "%H"}, {"hh", "%H"},   {"H", "%H"},   {"h", "%H"},
        {"mm", "%M"},   {"m", "%M"},    {"ss", "%S"}, {"s", "%S"}, {"AP", "%p"},   {"ap", "%p"}};
    string out;
    for (size_t i = 0; i < format.size();) {
        bool matched = false;
        for (const auto &[from, to] : tokens) {
            if (format.compare(i, from.size(), from) == 0) {
                out.append(to);
                i += from.size();
                matched = true;
                break;
            }
        }
        if (!matched)
            out.push_back(format[i++]);
    }
    return out;
}

static string cleanFontFamily(const Json &appearance, const char *key, const char *fallback) {
    auto family = value(appearance, key, ""s);
    while (!family.empty() && isspace(static_cast<unsigned char>(family.front())))
        family.erase(family.begin());
    while (!family.empty() && isspace(static_cast<unsigned char>(family.back())))
        family.pop_back();
    return family.empty() ? string(fallback) : family;
}

static float cleanFontScale(const Json &appearance, const char *key, int barHeight) {
    float scale = 1.f;
    if (appearance.is_object() && appearance.contains(key) && appearance[key].is_number())
        scale = appearance[key].get<float>();
    if (!(scale > 0.f))
        scale = 1.f;
    const float widgetH = float(clamp(barHeight, 40, 64) - 6);
    const float maximum = max(0.8f, min(1.6f, widgetH / 34.8f));
    return clamp(scale, 0.8f, maximum);
}

static double dividerOpacity(const Json &instWidgets, const string &key) {
    auto it = instWidgets.find(key);
    if (it != instWidgets.end() && it->is_object()) {
        auto op = it->find("opacity");
        if (op != it->end() && op->is_number())
            return clamp(op->get<double>() / 100.0, 0.05, 1.0);
    }
    return 0.14;
}

static string dividerColorName(const Json &instWidgets, const string &key) {
    auto it = instWidgets.find(key);
    if (it != instWidgets.end() && it->is_object()) {
        auto col = it->find("color");
        if (col != it->end() && col->is_string()) {
            const string v = col->get<string>();
            if (v == "default" || v == "white" || v == "muted" || v == "pink" || v == "green")
                return v;
        }
    }
    return "default";
}

// Sum non-loopback interface counters from /proc/net/dev: returns {rx, tx} bytes.
static bool readNetDev(uint64_t &rx, uint64_t &tx) {
    ifstream file("/proc/net/dev");
    if (!file)
        return false;
    string line;
    uint64_t r = 0, t = 0;
    bool first = true;
    while (getline(file, line)) {
        if (first) {
            first = false;
            continue;
        }
        auto colon = line.find(':');
        if (colon == string::npos)
            continue;
        string name = line.substr(0, colon);
        name.erase(0, name.find_first_not_of(" \t"));
        if (name == "lo")
            continue;
        istringstream fields(line.substr(colon + 1));
        uint64_t v = 0, rxBytes = 0, txBytes = 0;
        for (int i = 0; i < 16 && (fields >> v); ++i) {
            if (i == 0)
                rxBytes = v;
            else if (i == 8)
                txBytes = v;
        }
        r += rxBytes;
        t += txBytes;
    }
    rx = r;
    tx = t;
    return true;
}
} // namespace

static bool supportedWidget(const string &id) {
    static const vector<string> supported{"launcher", "active-window", "workspaces", "clock", "divider",
                                          "tray", "volume", "network", "brightness", "battery",
                                          "bluetooth", "system-monitor", "notifications", "media", "settings",
                                          "screenshot"};
    return ranges::find(supported, id) != supported.end();
}

bool BarSettings::contains(string_view key) const {
    return ranges::any_of(sections, [&](const auto &s) { return ranges::find(s, key) != s.end(); });
}

// Live rows already have the host's normalized order. Validate the entire
// snapshot before touching geometry, service subscriptions or hit targets.
bool BarSettings::applyLayout(string_view body) {
    auto data = Json::parse(body, nullptr, false);
    if (!data.is_object() || !data["height"].is_number_integer() || !data["margin"].is_number_integer() ||
        !data["bottom"].is_boolean() || !data["sections"].is_array() || data["sections"].size() != 3 ||
        data["height"] < 40 || data["height"] > 64 || data["margin"] < 0 || data["margin"] > 24)
        return false;
    decltype(sections) next;
    decltype(instanceKeys) nextKeys;
    decltype(dividerAlphas) nextAlphas;
    decltype(dividerColors) nextColors;
    unordered_map<string, unsigned> seenIds;
    for (size_t i = 0; i < next.size(); ++i) {
        const auto &zone = data["sections"][i];
        if (!zone.is_array() || zone.size() > 256)
            return false;
        for (const auto &item : zone) {
            if (!item.is_string() || !supportedWidget(item.get_ref<const string &>()))
                return false;
            const auto id = item.get<string>();
            if (ignoredWidget(id))
                continue;
            const unsigned n = seenIds[id]++;
            next[i].push_back(id);
            nextKeys[i].push_back(id + ":" + to_string(n));
            nextAlphas[i].push_back(0.14f);
            nextColors[i].push_back("default");
        }
    }
    sections = std::move(next);
    instanceKeys = std::move(nextKeys);
    dividerAlphas = std::move(nextAlphas);
    dividerColors = std::move(nextColors);
    height = data["height"].get<int>();
    bottom = data["bottom"].get<bool>();
    margin = data["margin"].get<int>();
    floating = data.contains("floating") && data["floating"].is_boolean() ? data["floating"].get<bool>() : (margin > 0);
    if (data.contains("cornerRadius") && data["cornerRadius"].is_number())
        cornerRadius = clamp(int(data["cornerRadius"].get<double>() + 0.5), 0, 64);
    if (data.contains("opacity") && data["opacity"].is_number())
        opacity = clamp(float(data["opacity"].get<double>()), .35f, 1.f);
    if (data.contains("seconds") && data["seconds"].is_boolean())
        seconds = data["seconds"].get<bool>();
    if (data.contains("showDate") && data["showDate"].is_boolean())
        showDate = data["showDate"].get<bool>();
    if (data.contains("showActiveIcon") && data["showActiveIcon"].is_boolean())
        showActiveIcon = data["showActiveIcon"].get<bool>();
    if (data.contains("activeMaxWidth") && data["activeMaxWidth"].is_number())
        activeMaxWidth = clamp(int(data["activeMaxWidth"].get<double>() + 0.5), 120, 480);
    if (data.contains("showBatteryState") && data["showBatteryState"].is_boolean())
        showBatteryState = data["showBatteryState"].get<bool>();
    if (data.contains("brightnessReadout") && data["brightnessReadout"].is_string()) {
        auto mode = data["brightnessReadout"].get<string>();
        if (mode == "always" || mode == "transient" || mode == "off")
            brightnessReadout = std::move(mode);
    }
    if (data.contains("volumeReadout") && data["volumeReadout"].is_string()) {
        auto mode = data["volumeReadout"].get<string>();
        if (mode == "always" || mode == "transient" || mode == "off")
            volumeReadout = std::move(mode);
    }
    if (data.contains("showAudioSpectrum") && data["showAudioSpectrum"].is_boolean())
        showAudioSpectrum = data["showAudioSpectrum"].get<bool>();
    if (data.contains("mediaMinWidth") && data["mediaMinWidth"].is_number())
        mediaMinWidth = clamp(int(data["mediaMinWidth"].get<double>() + 0.5), 0, 600);
    return true;
}

BarSettings BarSettings::load(bool managed) {
    const auto snapshot = ConfigSnapshot::read();
    auto out = project(snapshot);
    if (managed && (!snapshot.valid() || !out.layoutValid || out.unsupported))
        throw runtime_error("unsupported desktop configuration; leaving the Quick bar in place");
    out.managed = managed;
    out.notifications.claimBus = !managed;
    return out;
}

BarSettings BarSettings::project(const ConfigSnapshot &snapshot) {
    BarSettings out;
    const auto &settings = snapshot.settings.data;
    const auto bar = value(settings, "bar", Json::object());
    const auto appearance = value(settings, "appearance", Json::object());
    out.height = clamp(value(bar, "height", 48), 40, 64);
    out.bottom = value(bar, "position", "top"s) == "bottom";
    out.floating = value(bar, "floating", false);
    out.autoHideFullscreen = value(bar, "autoHideFullscreen", true);
    if (out.floating)
        out.margin = clamp(value(bar, "floatingMargin", 4), 0, 24);
    out.cornerRadius =
        value(appearance, "screenRoundedCorners", true) ? clamp(value(appearance, "screenCornerRadius", 16), 0, 64) : 0;
    auto scheme = value(appearance, "colorScheme", "auto"s);
    for (auto &c : scheme)
        c = char(g_ascii_tolower(c));
    out.light = scheme == "light";
    out.automatic = scheme != "dark" && scheme != "light";
    auto textField = [&](const char *key) -> string {
        auto it = appearance.find(key);
        if (it == appearance.end())
            return {};
        if (it->is_string())
            return it->get<string>();
        if (it->is_number())
            return it->dump();
        return {};
    };
    const string autoMode = textField("colorSchemeAutoMode");
    out.colorSchemeAutoMode = autoMode == "location" || autoMode == "system" ? autoMode : "time";
    out.autoLatitude = textField("autoLatitude");
    out.autoLongitude = textField("autoLongitude");
    out.syncAppThemes = value(appearance, "syncAppThemes", false);
    out.syncSystemTheme = value(appearance, "syncSystemTheme", true);
    out.terminalClearText = value(appearance, "terminalClearText", true);
    auto niriAnim = textField("niriAnimationPreset");
    for (auto &c : niriAnim)
        c = char(g_ascii_tolower(c));
    out.niriAnimationPreset =
        (niriAnim == "custom" || niriAnim == "squash" || niriAnim == "toss" || niriAnim == "tilt3d" ||
         niriAnim == "sweep" || niriAnim == "wave")
            ? niriAnim
            : "squash";
    auto rmMode = textField("reducedMotionMode");
    for (auto &c : rmMode)
        c = char(g_ascii_tolower(c));
    out.reducedMotionMode = (rmMode == "auto" || rmMode == "on") ? rmMode : "off";
    const auto power = value(settings, "power", Json::object());
    out.reduceEffectsOnBattery = value(power, "reduceEffectsOnBattery", true);
    out.energyMode = power_policy::normalizeEnergyMode(value(power, "energyMode", string{}));
    out.energyMotion = value(power, "energyMotion", true);
    out.energyGlow = value(power, "energyGlow", true);
    out.energySpectrum = value(power, "energySpectrum", true);
    auto minutes = [&](const char *field, int fallback) {
        auto time = value(appearance, field, ""s);
        int h, m;
        if (sscanf(time.c_str(), "%2d:%2d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60)
            return h * 60 + m;
        return fallback;
    };
    out.sunrise = minutes("autoSunrise", out.sunrise);
    out.sunset = minutes("autoSunset", out.sunset);
    out.ripplePulse = value(appearance, "ripplePulseEnabled", true);
    out.flashGlow = value(appearance, "flashGlowEnabled", true);
    out.opacity = clamp(value(appearance, "panelOpacity", .9f), .35f, 1.f);
    out.wallpaperPath = value(appearance, "wallpaperPath", ""s);
    out.wallpaperDir = value(appearance, "wallpaperDir", ""s);
    out.wallpaperRecursive = value(appearance, "wallpaperRecursive", false);
    {
        auto sortMode = textField("wallpaperSort");
        for (auto &c : sortMode)
            c = char(g_ascii_tolower(static_cast<unsigned char>(c)));
        out.wallpaperSort = (sortMode == "mtime" || sortMode == "size") ? sortMode : "name";
    }
    if (auto it = appearance.find("wallpaperFavorites"); it != appearance.end() && it->is_array()) {
        for (const auto &entry : *it) {
            if (entry.is_string()) {
                const string s = entry.get<string>();
                if (!s.empty() && s.size() <= 4096)
                    out.wallpaperFavorites.push_back(s);
            }
        }
    }
    {
        const int interval = value(appearance, "wallpaperCycleInterval", 0);
        out.wallpaperCycleInterval = (interval == 5 || interval == 15 || interval == 30 || interval == 60 ||
                                      interval == 180 || interval == 1440)
                                         ? interval
                                         : 0;
        auto order = textField("wallpaperCycleOrder");
        for (auto &c : order)
            c = char(g_ascii_tolower(static_cast<unsigned char>(c)));
        out.wallpaperCycleOrder = order == "random" ? "random" : "sequential";
    }
    out.lockClockAutoPlacement = value(appearance, "lockClockAutoPlacement", true);
    auto wallpaperMode = value(appearance, "wallpaperMode", "crop"s);
    if (wallpaperMode == "fit" || wallpaperMode == "stretch" || wallpaperMode == "tile" || wallpaperMode == "center" ||
        wallpaperMode == "crop")
        out.wallpaperMode = std::move(wallpaperMode);
    auto legacyVertOn = false;
    if (auto it = appearance.find("wallpaperParallaxVertical"); it != appearance.end()) {
        if (it->is_boolean()) {
            out.wallpaperParallaxVertical = it->get<bool>();
        } else if (it->is_string()) {
            string v = it->get<string>();
            for (auto &c : v)
                c = char(g_ascii_tolower(c));
            legacyVertOn = (v == "on");
            out.wallpaperParallaxVertical = legacyVertOn;
        }
    }
    out.wallpaperParallaxHorizontal = value(appearance, "wallpaperParallaxHorizontal", true);
    if (auto it = appearance.find("wallpaperParallax"); it != appearance.end()) {
        if (it->is_string()) {
            string p = it->get<string>();
            for (auto &c : p)
                c = char(g_ascii_tolower(c));
            if (p == "off" || p == "force" || p == "adaptive")
                out.wallpaperParallax = std::move(p);
        } else if (it->is_boolean()) {
            out.wallpaperParallax = it->get<bool>() ? (legacyVertOn ? "force" : "adaptive") : "off";
        }
    }
    auto parallaxMode = textField("wallpaperParallaxMode");
    for (auto &c : parallaxMode)
        c = char(g_ascii_tolower(c));
    out.wallpaperParallaxMode = (parallaxMode == "fixed") ? "fixed" : "adaptive";
    auto parallaxSingle = textField("wallpaperParallaxSingleAlign");
    for (auto &c : parallaxSingle)
        c = char(g_ascii_tolower(c));
    out.wallpaperParallaxSingleAlign = (parallaxSingle == "start") ? "start" : "center";
    auto parallaxCurve = textField("wallpaperParallaxCurve");
    for (auto &c : parallaxCurve)
        c = char(g_ascii_tolower(c));
    out.wallpaperParallaxCurve =
        (parallaxCurve == "sync" || parallaxCurve == "heavy") ? parallaxCurve : "smooth";
    out.wallpaperParallaxSpan = clamp(value(appearance, "wallpaperParallaxSpan", 4), 2, 8);
    out.wallpaperParallaxZoom = clamp(value(appearance, "wallpaperParallaxZoom", 0.15f), 0.f, 0.30f);
    out.overviewBackground = value(appearance, "overviewBackground", false);
    out.overviewBackgroundSolid = value(appearance, "overviewBackgroundSolid", false);
    out.overviewBackgroundBlur = clamp(value(appearance, "overviewBackgroundBlur", 0.4f), 0.f, 1.f);
    out.overviewBackgroundTint = clamp(value(appearance, "overviewBackgroundTint", 0.5f), 0.f, 1.f);
    auto themeScheme = value(appearance, "themeScheme", "tonal-spot"s);
    for (const char *known : {"tonal-spot", "content", "fruit-salad", "rainbow", "monochrome", "vibrant", "faithful",
                              "muted"})
        if (themeScheme == known) {
            out.themeScheme = themeScheme;
            break;
        }
    auto preset = value(appearance, "presetScheme", ""s);
    if (preset.size() <= 128)
        out.presetScheme = std::move(preset);
    out.themeAdaptation = value(appearance, "themeAdaptation", true);
    auto controls = value(settings, "controls", Json::object());
    out.volumeStep = clamp(int(value(controls, "volumeStep", .05f) * 100 + .5f), 1, 50);
    out.brightnessStep = clamp(int(value(controls, "brightnessStep", .05f) * 100 + .5f), 1, 25);
    {
        auto osdPos = value(controls, "osdPosition", "top"s);
        out.osdPosition = (osdPos == "bottom") ? "bottom" : "top";
        out.screenshot.hintTop = (out.osdPosition != "bottom");
    }
    auto widgets = value(settings, "widgetSettings", Json::object());
    auto n = value(settings, "notifications", Json::object());
    out.noticePosition = value(n, "position", "top-right"s);
    auto &cfg = out.notifications;
    cfg.dnd = value(n, "dnd", cfg.dnd);
    cfg.maxVisible = clamp(value(n, "maxVisible", cfg.maxVisible), 1, 12);
    cfg.timeoutLow = max(0, value(n, "timeoutLow", cfg.timeoutLow));
    cfg.timeout = max(0, value(n, "timeout", cfg.timeout));
    cfg.timeoutCritical = max(0, value(n, "timeoutCritical", cfg.timeoutCritical));
    auto clockCfg = value(widgets, "clock", Json::object());
    {
        out.monoFontFamily = cleanFontFamily(appearance, "fontFixed", "monospace");
        out.monoFontScale = cleanFontScale(appearance, "fontFixedScale", out.height);
        out.uiFontFamily = cleanFontFamily(appearance, "fontDefault", "");
        out.uiFontScale = cleanFontScale(appearance, "fontDefaultScale", out.height);
        auto fmt = value(clockCfg, "timeFormat", "yyyy.MM.dd|HH:mm"s);
        auto barPos = fmt.find('|');
        string dateQt = barPos == string::npos ? fmt : fmt.substr(0, barPos);
        string timeQt = barPos == string::npos ? "HH:mm"s : fmt.substr(barPos + 1);
        if (timeQt.empty())
            timeQt = "HH:mm";
        if (dateQt.empty())
            dateQt = "yyyy.MM.dd";
        out.clockTimeQt = timeQt;
        out.clockDateQt = dateQt;
        out.clockRolling = timeQt == "HH:mm" || timeQt == "hh:mm" || timeQt == "HH:mm:ss" || timeQt == "hh:mm:ss";
        out.clockHasSeconds = timeQt.find('s') != string::npos;
        out.seconds = out.clockRolling || out.clockHasSeconds;
        out.clockTimeFormat = qtFormatToStrftime(timeQt);
        out.clockDateFormat = qtFormatToStrftime(dateQt);
        out.showDate = value(clockCfg, "showDate", true);
    }
    auto activeCfg = widgets.contains("activeWindow") ? value(widgets, "activeWindow", Json::object())
                                                      : value(widgets, "active-window", Json::object());
    out.showActiveIcon = value(activeCfg, "showIcon", true);
    out.activeMaxWidth = clamp(value(activeCfg, "maxWidth", 240), 120, 480);
    auto desktopLabel = value(activeCfg, "desktopLabel", "桌面"s);
    if (!desktopLabel.empty())
        out.activeDesktopLabel = std::move(desktopLabel);
    auto instWidgets = value(settings, "widgetInstanceSettings", Json::object());
    auto batteryCfg = instWidgets.contains("battery:0") ? value(instWidgets, "battery:0", Json::object())
                                                        : value(widgets, "battery", Json::object());
    out.showBatteryState = value(batteryCfg, "showStateLabel", true);
    Json networkCfg = widgets.contains("network") ? value(widgets, "network", Json::object()) : Json::object();
    for (const auto &[key, entry] : instWidgets.items())
        if (key.starts_with("network:") && entry.is_object()) {
            networkCfg = entry;
            break;
        }
    out.networkShowTraffic = networkCfg.is_object() && value(networkCfg, "showTraffic", false);
    auto trayCfg = value(settings, "tray", Json::object());
    if (auto pinned = value(trayCfg, "pinnedIds", ""s); !pinned.empty()) {
        size_t start = 0;
        while (start <= pinned.size()) {
            auto end = pinned.find('\n', start);
            if (end == string::npos)
                end = pinned.size();
            string item = pinned.substr(start, end - start);
            item.erase(0, item.find_first_not_of(" \t\r"));
            item.erase(item.find_last_not_of(" \t\r") + 1);
            if (!item.empty())
                out.pinnedTrayKeys.push_back(std::move(item));
            start = end + 1;
        }
    }
    auto brightCfg = instWidgets.contains("brightness:0") ? value(instWidgets, "brightness:0", Json::object())
                                                          : value(widgets, "brightness", Json::object());
    auto brightMode = value(brightCfg, "levelReadout", "transient"s);
    if (brightMode == "always" || brightMode == "transient" || brightMode == "off")
        out.brightnessReadout = brightMode;
    auto volCfg = instWidgets.contains("volume:0") ? value(instWidgets, "volume:0", Json::object())
                                                   : value(widgets, "volume", Json::object());
    auto volMode = value(volCfg, "deviceReadout", "transient"s);
    if (volMode == "always" || volMode == "transient" || volMode == "off")
        out.volumeReadout = volMode;
    Json mediaCfg = widgets.contains("media") ? value(widgets, "media", Json::object()) : Json::object();
    for (const auto &[key, entry] : instWidgets.items())
        if (key.starts_with("media:") && entry.is_object()) {
            mediaCfg = entry;
            break;
        }
    if (!mediaCfg.is_object())
        mediaCfg = Json::object();
    out.showAudioSpectrum = value(mediaCfg, "showAudioSpectrum", true);
    out.preferTranslatedLyrics = value(mediaCfg, "lyricsDisplayMode", "Translated"s) != "Original";
    out.mediaMinWidth = clamp(value(mediaCfg, "minWidth", 180), 0, 600);

    const auto shot = value(settings, "screenshot", Json::object());
    out.screenshot.freezeScreen = value(shot, "freezeScreen", true);
    out.screenshot.smartDetect = value(shot, "smartDetect", true);
    out.screenshot.confirmRegion = value(shot, "confirmRegion", true);
    out.screenshot.rememberLastRegion = value(shot, "rememberLastRegion", false);
    out.screenshot.showMagnifier = value(shot, "showMagnifier", true);
    out.screenshot.showDimensions = value(shot, "showDimensions", true);
    out.screenshot.showCursor = value(shot, "showCursor", false);
    out.screenshot.dimOpacity = clamp(float(value(shot, "dimOpacity", 0.58)), 0.f, 0.90f);
    out.screenshot.saveToFile = value(shot, "saveToFile", true);
    out.screenshot.copyToClipboard = value(shot, "copyToClipboard", true);
    out.screenshot.directory = value(shot, "directory", ""s);
    out.screenshot.filenamePattern = value(shot, "filenamePattern", "screenshot_%Y%m%d_%H%M%S"s);
    out.screenshot.appendModeSuffix = value(shot, "appendModeSuffix", true);
    {
        auto fmt = value(shot, "format", "png"s);
        if (fmt == "png" || fmt == "webp" || fmt == "jpeg" || fmt == "jxl")
            out.screenshot.format = std::move(fmt);
    }
    out.screenshot.quality = clamp(value(shot, "quality", 90), 1, 100);
    out.screenshot.pipeToCommand = value(shot, "pipeToCommand", false);
    out.screenshot.pipeCommand = value(shot, "pipeCommand", ""s);
    out.screenshot.ocrEnabled = value(shot, "ocrEnabled", true);
    {
        auto be = value(shot, "ocrBackend", "auto"s);
        if (be == "auto" || be == "tesseract" || be == "command")
            out.screenshot.ocrBackend = std::move(be);
    }
    out.screenshot.ocrLanguage = value(shot, "ocrLanguage", "auto"s);
    {
        auto psm = value(shot, "ocrPsm", "auto"s);
        if (psm == "auto" || psm == "3" || psm == "4" || psm == "6" || psm == "7" || psm == "11")
            out.screenshot.ocrPsm = std::move(psm);
    }
    out.screenshot.ocrAutoCopy = value(shot, "ocrAutoCopy", true);
    out.screenshot.ocrShowResult = value(shot, "ocrShowResult", true);
    out.screenshot.ocrCommand = value(shot, "ocrCommand", ""s);

    const auto sw = value(settings, "switcher", Json::object());
    {
        auto st = value(sw, "style", "grid"s);
        if (st == "grid" || st == "carousel" || st == "compact" || st == "icons")
            out.switcher.style = std::move(st);
    }
    out.switcher.showThumbnails = value(sw, "showThumbnails", true);
    {
        auto sc = value(sw, "defaultScope", "all"s);
        if (sc == "all" || sc == "workspace" || sc == "output" || sc == "app")
            out.switcher.defaultScope = std::move(sc);
    }
    out.switcher.backdropOpacity = clamp(float(value(sw, "backdropOpacity", 0.28)), 0.f, 0.70f);
    out.switcher.cardScale = clamp(value(sw, "cardScale", 100), 80, 130);
    out.switcher.showHints = value(sw, "showHints", true);

    // A missing model uses Quick's shipped default. An explicitly empty
    // widgets array is a valid empty bar, not a request to seed defaults.
    const auto &layout = snapshot.layout.data;
    auto model = value(layout, "layoutModel", Json::object());
    if (!model.is_object()) {
        out.layoutValid = false;
        model = Json::object();
    }
    if (model.contains("version") && value(model, "version", -1) != 1)
        out.layoutValid = false;
    struct Placement {
        string id, key;
        double order;
        float dividerAlpha = 0.14f;
        string dividerColor = "default";
    };
    array<vector<Placement>, 3> sections;
    static const array<string, 3> names{"left", "center", "right"};
    auto append = [&](const Json &items, size_t fallback) {
        if (!items.is_array()) {
            out.layoutValid = false;
            return;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            const auto &item = items[i];
            if (!item.is_object()) {
                out.layoutValid = false;
                continue;
            }
            if (!value(item, "enabled", true))
                continue;
            auto id = value(item, "id", ""s);
            if (id.empty() || id == "dynamic-island-dock-zone" || id == "DynamicIslandDockZone" ||
                id == "placeholder" || id == "widget-picker-button" ||
                value(item, "source", ""s).contains("DynamicIslandDockZone"))
                id = "clock";
            if (ignoredWidget(id))
                continue;
            if (!supportedWidget(id)) {
                ++out.unsupported;
                continue;
            }
            const auto section = ranges::find(names, value(item, "section", ""s));
            const auto slot = section == names.end() ? fallback : size_t(section - names.begin());
            auto key = value(item, "instanceKey", ""s);
            if (key.empty())
                key = id + ":" + to_string(i);
            float alpha = 0.14f;
            string colName = "default";
            if (id == "divider" && instWidgets.is_object()) {
                alpha = float(dividerOpacity(instWidgets, key));
                colName = dividerColorName(instWidgets, key);
            }
            sections[slot].push_back({id, key, value(item, "order", double(i)), alpha, std::move(colName)});
        }
    };
    if (model.contains("widgets")) {
        append(model.at("widgets"), 1);
    } else {
        // Older layouts store a separate array for each of the three zones.
        bool any = false;
        for (size_t i = 0; i < names.size(); ++i) {
            if (auto entries = model.find(names[i]); entries != model.end()) {
                append(*entries, i);
                any |= !entries->empty();
            }
        }
        if (!any) {
            out.sections = {{{"launcher", "active-window", "media"}, {"workspaces"},
                             {"tray", "volume", "brightness", "notifications", "settings", "clock"}}};
            out.instanceKeys = {{{"launcher:0", "active-window:0", "media:0"}, {"workspaces:0"},
                                 {"tray:0", "volume:0", "brightness:0", "notifications:0", "settings:0", "clock:0"}}};
            out.dividerAlphas = {{{0.14f, 0.14f, 0.14f}, {0.14f},
                                  {0.14f, 0.14f, 0.14f, 0.14f, 0.14f, 0.14f}}};
            out.dividerColors = {{{"default", "default", "default"}, {"default"},
                                  {"default", "default", "default", "default", "default", "default"}}};
        }
    }
    if (out.instanceKeys[0].empty() && out.instanceKeys[1].empty() && out.instanceKeys[2].empty()) {
        for (size_t i = 0; i < sections.size(); ++i) {
            ranges::stable_sort(sections[i], {}, [](const Placement &p) { return tie(p.order, p.key); });
            for (const auto &entry : sections[i]) {
                out.sections[i].push_back(entry.id);
                out.instanceKeys[i].push_back(entry.key);
                out.dividerAlphas[i].push_back(entry.dividerAlpha);
                out.dividerColors[i].push_back(entry.dividerColor);
            }
        }
    }
    // Resolve per-instance styles using the live instanceKeys (so remove + re-add
    // producing e.g. volume:1 or multiple dividers/network pills all apply cleanly).
    auto firstLiveKey = [&](string_view id) -> string {
        for (size_t s = 0; s < 3; ++s)
            for (size_t i = 0; i < out.sections[s].size(); ++i)
                if (out.sections[s][i] == id && i < out.instanceKeys[s].size())
                    return out.instanceKeys[s][i];
        return {};
    };
    auto resolveObj = [&](string_view id, const string &key) -> Json {
        if (instWidgets.is_object() && !key.empty()) {
            if (auto it = instWidgets.find(key); it != instWidgets.end() && it->is_object())
                return *it;
        }
        const string zero = string(id) + ":0";
        if (instWidgets.is_object()) {
            if (auto it = instWidgets.find(zero); it != instWidgets.end() && it->is_object())
                return *it;
        }
        if (widgets.is_object()) {
            if (auto it = widgets.find(string(id)); it != widgets.end() && it->is_object())
                return *it;
        }
        return Json::object();
    };
    auto validReadout = [](string mode) -> string {
        return (mode == "always" || mode == "transient" || mode == "off") ? mode : "transient"s;
    };
    for (size_t s = 0; s < 3; ++s) {
        for (size_t i = 0; i < out.sections[s].size(); ++i) {
            const string &id = out.sections[s][i];
            const string &key = out.instanceKeys[s][i];
            const Json cfg = resolveObj(id, key);
            BarSettings::InstanceStyle st;
            st.showTraffic = value(cfg, "showTraffic", false);
            st.showBatteryState = value(cfg, "showStateLabel", true);
            st.showAudioSpectrum = value(cfg, "showAudioSpectrum", true);
            st.preferTranslatedLyrics = value(cfg, "lyricsDisplayMode", "Translated"s) != "Original";
            st.mediaMinWidth = clamp(value(cfg, "minWidth", 180), 0, 600);
            st.brightnessReadout = validReadout(value(cfg, "levelReadout", "transient"s));
            st.volumeReadout = validReadout(value(cfg, "deviceReadout", "transient"s));
            st.dividerAlpha = out.dividerAlphas[s][i];
            st.dividerColor = out.dividerColors[s][i];
            out.instanceStyles[key] = std::move(st);
        }
    }
    if (const string k = firstLiveKey("battery"); !k.empty())
        out.showBatteryState = out.instanceStyles[k].showBatteryState;
    if (const string k = firstLiveKey("network"); !k.empty())
        out.networkShowTraffic = out.instanceStyles[k].showTraffic;
    if (const string k = firstLiveKey("brightness"); !k.empty())
        out.brightnessReadout = out.instanceStyles[k].brightnessReadout;
    if (const string k = firstLiveKey("volume"); !k.empty())
        out.volumeReadout = out.instanceStyles[k].volumeReadout;
    if (const string k = firstLiveKey("media"); !k.empty()) {
        out.showAudioSpectrum = out.instanceStyles[k].showAudioSpectrum;
        out.preferTranslatedLyrics = out.instanceStyles[k].preferTranslatedLyrics;
        out.mediaMinWidth = out.instanceStyles[k].mediaMinWidth;
    }
    if (out.unsupported)
        fprintf(stderr, "bar: %u unsupported enabled widget(s)\n", out.unsupported);
    return out;
}

StatusSource::StatusSource(const BarSettings &settings) { configure(settings); }

void StatusSource::configure(const BarSettings &settings) {
    const Demand next{settings.contains("system-monitor"), settings.contains("battery"),
                      settings.contains("network"), settings.contains("brightness")};
    {
        lock_guard lock(mutex);
        if (next == demand)
            return;
        demand = next;
    }
    if (worker.joinable()) {
        wake.notify_one();
        return;
    }
    worker = jthread([this](stop_token stop) {
        Load load;
        uint64_t prevRx = 0, prevTx = 0;
        long long prevNs = 0;
        while (!stop.stop_requested()) {
            unique_lock lock(mutex);
            if (!wake.wait(lock, stop, [&] { return demand != Demand{}; }))
                break;
            const auto active = demand;
            lock.unlock();
            const auto [monitor, battery, net, brightness] = active;
            Status s;
            if (monitor)
                load.sample(s);
            if (brightness)
                for (auto &p : devices("backlight")) {
                    int max = field(p / "max_brightness", 0), v = field(p / "brightness", -1);
                    if (max > 0 && v >= 0) {
                        s.brightness = int(100. * v / max + .5);
                        break;
                    }
                }
            if (battery)
                for (auto &p : devices("power_supply")) {
                    if (field(p / "type") == "Battery") {
                        s.battery = field(p / "capacity", -1);
                        s.charging = field(p / "status") == "Charging";
                        break;
                    }
                }
            if (net) {
                for (auto &p : devices("net")) {
                    error_code ec;
                    if (!fs::exists(p / "device", ec))
                        continue;
                    if (field(p / "operstate") == "up") {
                        s.network = fs::exists(p / "wireless", ec) ? "wifi" : "ethernet";
                        break;
                    }
                    s.network = "wifi-off";
                }
                uint64_t rx = 0, tx = 0;
                const auto nowNs = chrono::duration_cast<chrono::nanoseconds>(
                                       chrono::steady_clock::now().time_since_epoch())
                                       .count();
                if (readNetDev(rx, tx)) {
                    if (prevNs > 0 && nowNs > prevNs && (s.network == "wifi" || s.network == "ethernet")) {
                        const double seconds = double(nowNs - prevNs) / 1e9;
                        if (rx >= prevRx)
                            s.rxRate = double(rx - prevRx) / seconds;
                        if (tx >= prevTx)
                            s.txRate = double(tx - prevTx) / seconds;
                    }
                    prevRx = rx;
                    prevTx = tx;
                    prevNs = nowNs;
                }
            }
            lock.lock();
            if (demand == active)
                latest = std::move(s);
            wake.wait_for(lock, stop, 2s, [&] { return demand != active; });
        }
    });
}

Status StatusSource::read() {
    lock_guard lock(mutex);
    return latest;
}
