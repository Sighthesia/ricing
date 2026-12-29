#pragma once
#include "bar_state.h"
#include "device_state.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <glib.h>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>

namespace power_policy {

constexpr std::array<std::pair<const char *, const char *>, 3> kPowerModeOptions{{
    {"power-saver", "节能"},
    {"auto", "自动"},
    {"performance", "性能"},
}};

constexpr std::array<std::pair<const char *, const char *>, 3> kEnergyModeOptions{{
    {"off", "关闭"},
    {"auto", "使用电池时"},
    {"on", "始终"},
}};

constexpr std::array<std::pair<const char *, const char *>, 3> kEnergySubOptions{{
    {"energyMotion", "减弱动效"},
    {"energyGlow", "关闭光晕"},
    {"energySpectrum", "关闭音频频谱"},
}};

inline std::string normalizeEnergyMode(std::string_view raw) {
    std::string mode;
    mode.reserve(raw.size());
    for (unsigned char c : raw) {
        if (!g_ascii_isspace(c))
            mode.push_back(char(g_ascii_tolower(c)));
    }
    if (mode == "off" || mode == "auto" || mode == "on")
        return mode;
    return {};
}

// Preserve legacy reduceEffectsOnBattery when energyMode is unset or invalid.
inline std::string resolveEnergyMode(std::string_view energyMode, bool reduceEffectsOnBattery) {
    std::string norm = normalizeEnergyMode(energyMode);
    if (!norm.empty())
        return norm;
    return reduceEffectsOnBattery ? "auto" : "off";
}

struct PowerSavingOutcome {
    bool reduceMotion = false;
    bool suppressEffects = false;
    bool suppressSpectrum = false;
    bool legacy = true;
    bool saving = false;
};

// Evaluates final runtime flags without coupling appearance.reducedMotionMode
// and power.energyMode. Empty energyMode keeps the legacy runtime branch.
inline PowerSavingOutcome evaluatePowerSaving(const BarSettings &cfg, bool onBattery, bool envReducedMotion) {
    PowerSavingOutcome out;
    const std::string mode = normalizeEnergyMode(cfg.energyMode);
    out.legacy = mode.empty();
    out.saving = mode == "on" || (mode == "auto" && onBattery);
    const bool motion = cfg.reducedMotionMode == "on" || (cfg.reducedMotionMode == "auto" && onBattery);
    out.reduceMotion = envReducedMotion || motion || (out.saving && cfg.energyMotion);
    out.suppressEffects = out.legacy ? (cfg.reduceEffectsOnBattery && onBattery) : (out.saving && cfg.energyGlow);
    out.suppressSpectrum = out.legacy ? (out.reduceMotion || out.suppressEffects) : (out.saving && cfg.energySpectrum);
    return out;
}

inline bool isEnergyOptionKey(std::string_view key) {
    for (const auto &[k, _] : kEnergySubOptions)
        if (key == k)
            return true;
    return false;
}

inline std::string effectiveEnergyModeForWrite(const nlohmann::ordered_json &powerObj) {
    std::string raw;
    if (auto it = powerObj.find("energyMode"); it != powerObj.end() && it->is_string())
        raw = it->get<std::string>();
    const bool legacyBattery =
        powerObj.contains("reduceEffectsOnBattery") && powerObj["reduceEffectsOnBattery"].is_boolean()
            ? powerObj["reduceEffectsOnBattery"].get<bool>()
            : true;
    return resolveEnergyMode(raw, legacyBattery);
}

// Writes power.energyMode only, never touching appearance or charge schedule keys.
inline bool applyEnergyModeUpdate(nlohmann::ordered_json &doc, std::string_view rawMode) {
    const std::string mode = normalizeEnergyMode(rawMode);
    if (mode.empty())
        return false;
    auto &pw = doc["power"];
    if (!pw.is_object())
        pw = nlohmann::ordered_json::object();
    pw["energyMode"] = mode;
    return true;
}

// First edit to a sub-option materializes the existing effective policy instead of
// implicitly flipping a legacy false config to "auto".
inline bool applyEnergyOptionValue(nlohmann::ordered_json &doc, std::string_view key, bool value) {
    if (!isEnergyOptionKey(key))
        return false;
    auto &pw = doc["power"];
    if (!pw.is_object())
        pw = nlohmann::ordered_json::object();
    std::string raw;
    if (auto it = pw.find("energyMode"); it != pw.end() && it->is_string())
        raw = it->get<std::string>();
    if (normalizeEnergyMode(raw).empty())
        pw["energyMode"] = effectiveEnergyModeForWrite(pw);
    pw[std::string(key)] = value;
    return true;
}

inline bool applyEnergyOptionToggle(nlohmann::ordered_json &doc, std::string_view key) {
    if (!isEnergyOptionKey(key))
        return false;
    auto &pw = doc["power"];
    const std::string k(key);
    const bool current = pw.is_object() && pw.contains(k) && pw[k].is_boolean() ? pw[k].get<bool>() : true;
    return applyEnergyOptionValue(doc, key, !current);
}

inline std::string formatDurationCompact(int seconds) {
    if (seconds <= 0)
        return "—";
    const int mins = (seconds + 30) / 60;
    const int h = mins / 60;
    const int m = mins % 60;
    if (h > 0)
        return std::to_string(h) + "h " + std::to_string(m) + "m";
    return std::to_string(std::max(1, m)) + "m";
}

inline std::string formatWattsFixed1(double w) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f W", w);
    return buf;
}

struct BatterySummary {
    bool useHost = false;
    bool avail = false;
    bool ready = false;
    int percent = -1;
    bool charging = false;
    bool full = false;
    bool plugged = false;
    bool warn = false;
    bool low = false;
    bool critical = false;
    std::string stateText;
    bool showRate = false;
    bool showTime = false;
    std::string rateText;
    std::string timeText;
    enum class Tone { Normal, Charging, Warning } tone = Tone::Normal;
};

inline BatterySummary summarizeBattery(const DeviceState::Battery &b, const Status &s) {
    BatterySummary out;
    out.useHost = b.known && b.available;
    out.avail = out.useHost || s.battery >= 0;
    out.ready = out.useHost ? b.ready : s.battery >= 0;
    out.percent = out.useHost ? b.percent : s.battery;
    out.charging = out.useHost ? b.charging : s.charging;
    out.full = out.useHost && b.full;
    out.plugged = out.useHost && b.pluggedIn;
    out.low = out.useHost && b.low;
    out.critical = out.useHost && b.critical;
    out.warn = out.useHost ? (b.low || b.critical) : (out.percent >= 0 && out.percent <= 20 && !out.charging);
    out.tone = (out.charging || out.plugged) ? BatterySummary::Tone::Charging
               : out.warn                    ? BatterySummary::Tone::Warning
                                             : BatterySummary::Tone::Normal;
    out.stateText = !out.avail     ? "无电池"
                    : !out.ready   ? "读取中"
                    : out.charging ? "充电中"
                    : out.full     ? "已充满"
                    : out.plugged  ? "已接电源"
                    : out.critical ? "电量极低"
                    : out.low      ? "电量低"
                                   : "放电中";
    out.showRate = out.avail && out.ready && !(out.full && b.rateW <= 0.05) && b.rateW > 0.05;
    out.showTime = out.avail && out.ready && !out.full && b.timeSec > 0;
    if (out.showRate)
        out.rateText = formatWattsFixed1(b.rateW);
    if (out.showTime)
        out.timeText = formatDurationCompact(b.timeSec);
    return out;
}

struct LidRowInfo {
    std::string title = "合盖保持运行";
    std::string subtitle;
    bool available = false;
    bool active = false;
};

inline LidRowInfo lidRowInfo(const DeviceState::Battery &b) {
    LidRowInfo info;
    info.available = b.lidAvailable;
    info.active = b.lidAvailable && b.lidEnabled;
    if (!b.lidAvailable)
        info.subtitle = b.lidReason.empty() ? "未检测到合盖开关" : b.lidReason;
    else if (!b.lidReason.empty())
        info.subtitle = b.lidReason;
    else
        info.subtitle = "合盖仅关闭屏幕，不进入休眠";
    return info;
}

} // namespace power_policy
