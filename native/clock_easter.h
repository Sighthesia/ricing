#pragma once
#include "style.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <string>
#include <string_view>

namespace clock_easter {

enum class Tier : uint8_t {
    None = 0,
    Day = 1,
    Month = 2,
    Year = 3,
};

inline bool parseTier(std::string_view s, Tier &out) {
    if (s == "day") {
        out = Tier::Day;
        return true;
    }
    if (s == "month") {
        out = Tier::Month;
        return true;
    }
    if (s == "year") {
        out = Tier::Year;
        return true;
    }
    return false;
}

inline const char *tierName(Tier t) {
    switch (t) {
    case Tier::Day: return "day";
    case Tier::Month: return "month";
    case Tier::Year: return "year";
    default: return "none";
    }
}

inline Tier detectRollover(int prevY, int prevM, int prevD, int curY, int curM, int curD) {
    if (prevY <= 0 || curY <= 0)
        return Tier::None;
    if (prevY == curY && prevM == curM && prevD == curD)
        return Tier::None;
    if (curY != prevY)
        return Tier::Year;
    if (curM != prevM)
        return Tier::Month;
    return Tier::Day;
}

inline bool parseDateKey(std::string_view key, int &y, int &m, int &d) {
    if (key.size() < 10)
        return false;
    int py = 0, pm = 0, pd = 0;
    if (std::sscanf(std::string(key).c_str(), "%d-%d-%d", &py, &pm, &pd) != 3)
        return false;
    y = py;
    m = pm;
    d = pd;
    return true;
}

inline Tier detectRolloverKey(std::string_view prevKey, std::string_view curKey) {
    int py = 0, pm = 0, pd = 0, cy = 0, cm = 0, cd = 0;
    if (!parseDateKey(prevKey, py, pm, pd) || !parseDateKey(curKey, cy, cm, cd))
        return Tier::None;
    return detectRollover(py, pm, pd, cy, cm, cd);
}

struct Spec {
    std::array<int, 6> clockLaps{};
    std::array<int, 6> clockDurMs{};
    int clockStaggerMs = 0;
    float dialExtraTurns = 0.f;
    int dialDurMs = 300;
    int celebrationMs = 0;
    int finaleAtMs = 0;
    // Calendar header digits: [Y0, Y1, Y2, Y3, M0, M1]
    std::array<int, 6> calHeaderLaps{};
    std::array<int, 6> calHeaderDurMs{};
    int calHeaderStaggerMs = 0;
    int calGridWaveMs = 0;
    int calCellStaggerMs = 0;
    float calCellLiftPx = 0.f;
};

inline Spec specFor(Tier tier) {
    Spec s{};
    switch (tier) {
    case Tier::Day:
        s.clockLaps = {1, 1, 1, 1, 1, 2};
        s.clockDurMs = {640, 700, 760, 820, 880, 940};
        s.clockStaggerMs = 40;
        s.dialExtraTurns = 1.f;
        s.dialDurMs = 820;
        s.celebrationMs = 1500;
        s.finaleAtMs = 0;
        s.calHeaderLaps = {0, 0, 0, 0, 0, 0};
        s.calHeaderDurMs = {0, 0, 0, 0, 0, 0};
        s.calHeaderStaggerMs = 0;
        s.calGridWaveMs = 680;
        s.calCellStaggerMs = 16;
        s.calCellLiftPx = 3.f;
        break;
    case Tier::Month:
        s.clockLaps = {2, 2, 3, 3, 4, 4};
        s.clockDurMs = {1200, 1300, 1420, 1520, 1640, 1760};
        s.clockStaggerMs = 60;
        s.dialExtraTurns = 2.f;
        s.dialDurMs = 1500;
        s.celebrationMs = 2600;
        s.finaleAtMs = 0;
        s.calHeaderLaps = {0, 0, 0, 0, 3, 4};
        s.calHeaderDurMs = {0, 0, 0, 0, 1180, 1420};
        s.calHeaderStaggerMs = 70;
        s.calGridWaveMs = 1150;
        s.calCellStaggerMs = 26;
        s.calCellLiftPx = 5.f;
        break;
    case Tier::Year:
        s.clockLaps = {4, 5, 6, 7, 8, 9};
        s.clockDurMs = {2050, 2250, 2480, 2700, 2950, 3200};
        s.clockStaggerMs = 85;
        s.dialExtraTurns = 5.f;
        s.dialDurMs = 2900;
        s.celebrationMs = 5200;
        s.finaleAtMs = 3150;
        s.calHeaderLaps = {3, 4, 5, 6, 7, 8};
        s.calHeaderDurMs = {1650, 1850, 2100, 2350, 2600, 2850};
        s.calHeaderStaggerMs = 80;
        s.calGridWaveMs = 1900;
        s.calCellStaggerMs = 45;
        s.calCellLiftPx = 7.f;
        break;
    case Tier::None:
    default:
        break;
    }
    return s;
}

// Compute forward continuous target so a rolling digit spins `extraLaps` full
// 0..9 revolutions and lands cleanly on `targetDigit` (0..9).
inline float forwardTarget(float currentDisplay, int targetDigit, int extraLaps) {
    float curMod = std::fmod(currentDisplay, 10.f);
    if (curMod < 0.f)
        curMod += 10.f;
    float delta = float(targetDigit) - curMod;
    if (delta <= 0.001f)
        delta += 10.f;
    return currentDisplay + delta + float(std::max(0, extraLaps)) * 10.f;
}

// Normalize a continuous display position into [0, 10).
inline float mod10(float v) {
    float m = std::fmod(v, 10.f);
    if (m < 0.f)
        m += 10.f;
    return m;
}

// Shortest modular signed offset from `phase` in [0, 10) to digit `k` in 0..9.
// Returns value in [-5, +5), so wrap seam sits 5 cells outside the 1-cell clip.
inline float wrapDiff(int k, float phase) {
    float diff = float(k) - phase;
    if (diff < -5.f)
        diff += 10.f;
    else if (diff >= 5.f)
        diff -= 10.f;
    return diff;
}

// Festive gold highlight tuned for dark/light surfaces.
inline Color goldAccent(bool light) {
    return light ? Color{217.f / 255.f, 119.f / 255.f, 6.f / 255.f, 1.f}
                 : Color{255.f / 255.f, 209.f / 255.f, 102.f / 255.f, 1.f};
}

inline float easeOutQuint(float t) {
    const float u = 1.f - lazer::unit(t);
    return 1.f - u * u * u * u * u;
}

// Blend between accent and festive gold during a Year celebration.
inline Color celebrationColor(Tier tier, const Color &accent, bool light, float elapsedMs) {
    if (tier != Tier::Year)
        return accent;
    const float wave = 0.5f + 0.5f * std::sin(elapsedMs * 0.011f);
    return lazer::blendColor(accent, goldAccent(light), 0.35f + 0.65f * wave);
}

// Shared per-digit rolling animation state supporting multi-lap wrapping.
struct RollStrip {
    std::array<Label *, 10> labels{};
    std::array<float, 10> labelW{};
    float cellW = 0.f, cellH = 0.f, labelH = 0.f;
    int target = 0;
    float from = 0.f, to = 0.f, current = 0.f;
    long long startUs = 0;
    int durMs = 180;
    bool active = false;
    bool easter = false;

    void clearNodes() {
        labels.fill(nullptr);
        labelW.fill(0.f);
    }

    void snapTo(int digit) {
        target = std::clamp(digit, 0, 9);
        from = to = current = float(target);
        active = false;
        easter = false;
        applyPositions();
    }

    void startNormal(int digit, long long nowUs, int durationMs, bool reduce) {
        digit = std::clamp(digit, 0, 9);
        if (reduce) {
            snapTo(digit);
            return;
        }
        from = mod10(current);
        current = from;
        target = digit;
        to = float(digit);
        startUs = nowUs;
        durMs = durationMs;
        active = true;
        easter = false;
    }

    void startSpin(int digit, int extraLaps, long long startAtUs, int durationMs, bool reduce) {
        digit = std::clamp(digit, 0, 9);
        if (reduce || (extraLaps <= 0 && durationMs <= 0)) {
            snapTo(digit);
            return;
        }
        from = mod10(current);
        current = from;
        target = digit;
        to = forwardTarget(from, digit, extraLaps);
        startUs = startAtUs;
        durMs = std::max(120, durationMs);
        active = true;
        easter = true;
    }

    bool advance(long long nowUs, bool reduce) {
        if (!active)
            return false;
        if (reduce) {
            snapTo(target);
            return false;
        }
        if (nowUs < startUs)
            return true;
        const float elMs = float(nowUs - startUs) / 1000.f;
        const float t = lazer::unit(elMs / float(std::max(1, durMs)));
        const float eased = easter ? easeOutQuint(t) : lazer::easeInOutQuad(t);
        current = from + (to - from) * eased;
        if (t >= 1.f) {
            current = float(target);
            from = to = current;
            active = false;
            easter = false;
        }
        applyPositions();
        return active;
    }

    void applyPositions() const {
        const float phase = mod10(current);
        for (int k = 0; k < 10; ++k) {
            if (!labels[k])
                continue;
            const float diff = wrapDiff(k, phase);
            const float lx = std::round((cellW - labelW[k]) / 2.f);
            const float ly = (cellH - labelH) / 2.f + diff * cellH;
            labels[k]->setPosition(lx, ly);
        }
    }

    void setColor(const Color &activeCol, const Color &mutedCol, bool highlightAll) const {
        for (int k = 0; k < 10; ++k) {
            if (!labels[k])
                continue;
            labels[k]->setColor((highlightAll || k == target) ? activeCol : mutedCol);
        }
    }
};

// Shared rollover event broadcast through Controls so Bar, Flyout, and Sidebar stay in sync.
struct Event {
    Tier tier = Tier::None;
    long long startedUs = 0;
    uint64_t seq = 0;
    static constexpr long long kCatchupWindowUs = 60LL * 1000000LL;

    void trigger(Tier t, long long nowUs) {
        if (t == Tier::None)
            return;
        tier = t;
        startedUs = nowUs;
        ++seq;
    }

    bool withinCatchup(long long nowUs) const {
        return tier != Tier::None && startedUs > 0 && (nowUs - startedUs) >= 0 &&
               (nowUs - startedUs) <= kCatchupWindowUs;
    }
};

inline std::filesystem::path stateFilePath() {
    if (const char *xdg = std::getenv("XDG_STATE_HOME"); xdg && *xdg == '/')
        return std::filesystem::path(xdg) / "afloat" / "native" / "last-rollover-date";
    if (const char *home = std::getenv("HOME"); home && *home == '/')
        return std::filesystem::path(home) / ".local" / "state" / "afloat" / "native" / "last-rollover-date";
    return {};
}

inline std::string todayDateKey() {
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    if (!now)
        return {};
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", g_date_time_get_year(now), g_date_time_get_month(now),
                  g_date_time_get_day_of_month(now));
    return std::string(buf);
}

inline void recordRolloverDate(std::string_view dateKey) {
    if (dateKey.size() < 10)
        return;
    const auto path = stateFilePath();
    if (path.empty())
        return;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::trunc);
    if (out)
        out << dateKey << '\n';
}

inline void recordTodayRolloverDate() {
    recordRolloverDate(todayDateKey());
}

// Check whether a day/month/year boundary was crossed since the last shell session
// (e.g. first boot or first shell open after midnight) and record today's date.
inline Tier checkAndRecordStartupRollover() {
    const std::string today = todayDateKey();
    if (today.size() < 10)
        return Tier::None;
    const auto path = stateFilePath();
    std::string stored;
    if (!path.empty()) {
        std::ifstream in(path);
        if (in)
            std::getline(in, stored);
        while (!stored.empty() && (stored.back() == '\r' || stored.back() == '\n' || stored.back() == ' '))
            stored.pop_back();
    }
    Tier tier = Tier::None;
    if (stored.size() >= 10) {
        if (today > stored)
            tier = detectRolloverKey(stored, today);
    } else if (today.size() == 10 && today.ends_with("-01-01")) {
        tier = Tier::Year;
    }
    recordRolloverDate(today);
    return tier;
}

} // namespace clock_easter
