#include "bar.h"
#include "bar_shoulder.h"
#include "clock_easter.h"
#include "ripple.h"
#include "screen_corners.h"
#include "widget_settings.h"
#include "launcher_motion.h"
#include "style.h"
#include "theme_schedule.h"
#include "spectrum_view.h"
#include "core/ui_phase.h"
#include "render/core/texture_manager.h"
#include <linux/input-event-codes.h>
#include <unordered_map>
#include <functional>
#include <charconv>

constexpr float kPi = 3.14159265358979323846f;
using namespace std;
using namespace lazer;

namespace {
struct Target {
    enum Kind { None, Launcher, Workspace, Window, Popup, WsScroll } kind = None;
    uint64_t id = 0;
    Control control{};
    unsigned instance = 0;
    bool operator==(const Target &) const = default;
};
struct Hit {
    Target target;
    float x, width;
    Box *hover;
    lazer::Pulse pulse;
    Tween level;
    Node *scaleNode = nullptr;
    Tween scaleT{};
    bool iconHoverScale = false;
    float pulseX = 0.f, pulseW = 0.f;
    bool inWsViewport = false;
    float wsLocalX = 0.f, wsLocalW = 0.f;
};
struct Slot {
    string key;
    string instanceKey;
    float width;
    unsigned instance;
    int section = -1;
    int index = -1;
    float dividerAlpha = 0.14f;
    string dividerColor = "default";
    bool trayHasUnpinned = false;
    bool trayShowDrawer = false;
    int trayTotalPinned = 0;
    int trayShownPinned = 0;
    float wsSoftFloor = 0.f;
    float wsHardFloor = 0.f;
};
struct SlotBounds {
    string key;
    string instanceKey;
    int section, index;
    float x, width;
};
using Group = vector<Slot>;
float spanWidth(const Group &group) {
    float w = 0;
    for (auto &slot : group)
        w += slot.width + 6;
    return max(0.f, w - 6);
}
void trimDividers(Group &group, bool framed = false) {
    if (!framed || group.size() <= 2) {
        while (!group.empty() && group.front().key == "divider")
            group.erase(group.begin());
        while (!group.empty() && group.back().key == "divider")
            group.pop_back();
    }
    for (size_t i = 1; i < group.size();) {
        if (group[i].key == "divider" && group[i - 1].key == "divider")
            group.erase(group.begin() + long(i));
        else
            ++i;
    }
}
string percent(int value) { return value < 0 ? "—" : to_string(value) + "%"; }

// Quick Network.formatSpeed: 5-character readings ("0.00B", "35.1K") so the
// two traffic rows align at both ends; units step at 100 rather than 1000.
string speedText(double bytesPerSecond) {
    static const vector<string> units{"B", "K", "M", "G", "T"};
    double value = max(0.0, bytesPerSecond);
    char buf[32];
    auto text = [&](double v) {
        snprintf(buf, sizeof(buf), v < 9.995 ? "%.2f" : "%.1f", v);
        return string(buf);
    };
    size_t unit = 0;
    while (unit < units.size() - 1) {
        auto t = text(value);
        if (stod(t) < 100.0)
            return t + units[unit];
        value /= 1000.0;
        ++unit;
    }
    return text(value) + units[unit];
}

// Quick BatteryMetrics.formatDurationCompact / formatSignedDurationCompact.
string durationCompact(int seconds) {
    if (seconds <= 0)
        return "—";
    const int totalMinutes = max(1, int(lround(seconds / 60.0)));
    char buf[32];
    if (totalMinutes < 60)
        return to_string(totalMinutes) + "m";
    const double hours = totalMinutes / 60.0;
    if (hours < 24) {
        snprintf(buf, sizeof(buf), "%.1fh", hours);
        return buf;
    }
    snprintf(buf, sizeof(buf), "%.1fd", hours / 24.0);
    return buf;
}
} // namespace

class BarScene {
    Bar &bar;
    BarHost &host;
    const BarSettings &config;
    AppIndex &index;
    Color text, sub, accentColor = accent, inactiveColor = inactive;
    Node *content = nullptr;
    BarFillNode *barFillNode = nullptr;
    Color barBgColor{};
    RippleNode *rippleNode = nullptr;
    Box *edgeHint = nullptr;
    Node *bezel = nullptr;
    Tween shoulderLeft{}, shoulderRight{};
    bool shouldersInitialized = false;
    float lastShoulderTargetL = -1.f, lastShoulderTargetR = -1.f;
    float mid = 0;
    bool reduce = reducedMotion();
    Target pressed, flash;
    unsigned instance = 0;
    long long flashStart = 0, wheel = 0;
    float pointerX = -1;
    vector<Hit> hits;
    vector<SlotBounds> slotBounds;
    struct SectionBound {
        float left = 0, right = 0;
        bool hasWidgets = false;
    } sectionBounds[3]{};
    struct WidgetCenter {
        string instanceKey;
        float left = 0, right = 0, centerX = 0;
    };
    vector<WidgetCenter> widgetCenters[3];
    struct DragState {
        bool active = false;
        string instanceKey, widgetId;
        int srcSection = -1, srcIndex = -1;
        int ghostSection = -1, ghostIndex = -1;
        float visualCenterX = 0;
    } layoutDrag;
    Node *editOverlay = nullptr;
    Box *dockZones[3]{};
    Box *dropCaret = nullptr;
    Tween editOpacity{};
    vector<pair<string, Node *>> dragFadeTargets;
    bool lastLayoutMode = false;
    vector<const Niri::Workspace *> spaces;
    unordered_map<string, const App *> apps;
    vector<function<void(Renderer &)>> updates;
    launcher::Trail marker;
    int markerKey = -1;
    int markerSerial = 1;
    uint64_t markerTargetWinId = 0, markerTargetWsId = 0;
    float markerTargetRelX = 0.f;
    bool markerUseDest = false;
    uint64_t markerOwnerWinId = 0, markerOwnerWsId = 0;
    int markerOwnerSlot = -1;
    vector<uint64_t> markerOwnerWsWins;
    Tween activeX, activeWidth;
    Box *activeFill = nullptr;
    bool light = false, hadActive = false, lastSeconds = false;
    uint32_t lastThemeRevision = 0;
    int lastBrightness = -1;
    long long brightnessReadoutUntil = 0;
    int lastVolumePct = -1;
    bool lastVolumeMuted = false;
    string lastVolumeLabel;
    long long volumeReadoutUntil = 0;
    long long readoutArmedAt = 0;
    struct RippleGate {
        int lastValue = -1;
        long long lastChangeUs = 0;
        long long lastFireUs = 0;
    };
    RippleGate rippleVol, rippleBright;
    bool rippleMuteInit = false, lastRippleMuted = false;
    int lastRippleBluetooth = -1;
    long long lastRippleBtUs = 0;
    int lastRippleAcPlugged = -1, lastRippleBatBand = -1;
    int lastRippleNetMode = -1;
    string lastRippleSsid;
    Box *underline = nullptr;
    bool hadFocus = false;
    string clockTime, date;
    string lastBatteryPrimary, lastBatterySecondary, lastUpText, lastDownText;
    Status status;
    long long lastTime = -1;
    uint64_t revision = 0, activeWindow = 0;
    uint64_t indexed = 0;
    SpectrumView spectrumView;
    uint32_t spectrumBeat = 0;
    Box *progressTrack = nullptr, *progressBeatWash = nullptr, *progressFill = nullptr, *progressTick = nullptr;
    RectNode *progressGlow = nullptr;
    bool progressColorsSet = false, progressGlowSet = false;
    Color progressAccent{}, progressTrackColor{}, progressBeatColor{}, progressTickColor{}, progressGlowFill{};
    struct ClockDigit {
        Node *clip = nullptr;
        array<Label *, 10> strips{};
        array<float, 10> stripW{};
        float cellW = 0, cellH = 0, labelH = 0;
        int colorTarget = -1;
        float applied = -1.f;
    };
    struct ClockDigitAnim {
        int target = 0;
        float from = 0, to = 0, display = 0;
        long long start = 0, dur = 0;
        bool animating = false;
        bool easter = false;
    };
    struct WsCellState {
        uint64_t id = 0;
        Box *hover = nullptr;
        Box *activeBox = nullptr;
        Label *badge = nullptr;
        float cellX = 0.f, cellW = 0.f;
        float badgeX = 0.f, badgeSlot = 0.f;
        float badgeHalfW = 0.f, badgeY = 0.f;
        bool active = false;
        Color inactiveColor{}, activeColor{};
        Tween level{};
    };
    struct WsBadgeAnim {
        Tween opacity, x, cellX, cellW;
        lazer::Pulse pulse;
        bool active = false, seen = false;
    };
    enum class SweepMode : uint8_t {
        Scan,
        FastEnterThenExit,
        FastExit,
    };
    enum class GlyphRole : uint8_t {
        ScanGhost,
        FastEnterExit,
        FastExitOnly,
    };
    static constexpr float kGhostFallMs = 200.f;
    static constexpr float kScanSweepMs = 480.f;
    static constexpr float kFallTailMs = 480.f;
    static constexpr float kScanGapMs = kGhostFallMs + 60.f;
    static constexpr float kScanRevealMs = 140.f;
    static constexpr float kFastEnterMs = 100.f;
    static constexpr float kFastExitMs = 140.f;
    static constexpr float kFastExitNowMs = 100.f;
    struct MarqueeGlyph {
        string ch;
        float x = 0, w = 0, delayMs = 0, fallDist = 0;
        GlyphRole role = GlyphRole::ScanGhost;
        float startOp = 1.f, startY = 0.f;
        float curOp = 1.f, curY = 0.f;
        Label *node = nullptr;
    };
    struct MarqueeState {
        string text, prevText;
        float overflow = 0, lastOffset = 0, sweepFallDist = 16.f;
        float lastSlotW = 0, prevSlotW = 0, ghostSpan = 0;
        float baseX = 0;
        long long start = 0, sweepStart = 0;
        bool active = false, sweeping = false;
        SweepMode sweepMode = SweepMode::Scan;
        SweepMode pendingMode = SweepMode::Scan;
        float enterDelayMs = 0.f;
        bool keepSweepClock = false;
        Label *label = nullptr;
        Node *clip = nullptr;
        Node *ghostHost = nullptr;
        float baseY = 0;
        float size = 12.f;
        Color color{};
        FontWeight weight = FontWeight::Normal;
        bool uiFont = true, subtitle = false;
        vector<MarqueeGlyph> ghosts, enters;
        bool pendingSweep = false;
        float prevScrollX = 0;
        void reset() {
            label = nullptr;
            clip = nullptr;
            ghostHost = nullptr;
            for (auto &g : ghosts)
                g.node = nullptr;
            for (auto &e : enters)
                e.node = nullptr;
        }
        void clearSweep() {
            sweeping = false;
            pendingSweep = false;
            keepSweepClock = false;
            sweepMode = SweepMode::Scan;
            pendingMode = SweepMode::Scan;
            enterDelayMs = 0.f;
            ghostSpan = 0.f;
            ghosts.clear();
            enters.clear();
            if (label)
                label->setOpacity(1.f);
        }
    };
    static vector<string> splitUtf8Chars(string_view s) {
        vector<string> out;
        for (size_t i = 0; i < s.size();) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            size_t len = (c & 0x80) == 0 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
            if (i + len > s.size())
                len = s.size() - i;
            out.emplace_back(s.substr(i, len));
            i += len;
        }
        return out;
    }
    struct SlotMotion {
        Tween x, w;
        float targetX = 0, targetW = 0;
        bool seen = false;
        bool clipElastic = false;
        string key;
        Node *clip = nullptr;
        Node *inner = nullptr;
    };
    unordered_map<string, MarqueeState> marquees;
    unordered_map<string, SlotMotion> slotMotions;
    vector<SlotMotion *> activeMotions;
    bool buildingWsViewport = false;
    Node *wsViewportNode = nullptr, *wsScrollInner = nullptr;
    Node *wsLeftCueNode = nullptr, *wsRightCueNode = nullptr;
    RectNode *wsLeftCueGrad = nullptr, *wsRightCueGrad = nullptr;
    Image *wsLeftChevron = nullptr, *wsRightChevron = nullptr;
    SlotMotion *wsSlotMotion = nullptr;
    size_t wsLeftCueHitIdx = string::npos, wsRightCueHitIdx = string::npos;
    Tween wsScrollX{}, wsLeftCueT{}, wsRightCueT{};
    float wsScrollTarget = 0.f, wsActiveScrollTarget = 0.f, wsManualScrollDelta = 0.f;
    float wsStripW = 0.f, wsAllocatedW = 0.f;
    bool wsScrollReady = false, wsOverflow = false;
    uint64_t wsLastActiveId = 0, wsLastFocusedWinId = 0;
    string lastFitTrace;
    struct WsIconState {
        Tween x, scale, opacity;
        uint64_t wsId = 0;
        float badgeOffsetX = 0.f;
        string appId, iconPath;
        bool seen = false;
        Node *node = nullptr;
        Node *parent = nullptr;
    };
    unordered_map<uint64_t, WsIconState> wsIcons;
    vector<WsIconState> retiringWsIcons;
    struct CrossfadeImage {
        string current, outgoing;
        Tween t;
        bool active = false;
        bool initialized = false;
        bool waitingReady = false;
        bool outPlaceholder = false;
        float placeholderBaseOp = 1.f;
        Image *outImg = nullptr, *inImg = nullptr;
        Node *placeholder = nullptr;
        void reset() {
            outImg = inImg = nullptr;
            placeholder = nullptr;
        }
    };
    CrossfadeImage activeIconFade, mediaCoverFade;
    float mediaBandOffsetX = 0.f;
    float mediaBandRightPad = 12.f;
    Target hoveredForLayout{};
    Node *currentSlotNode = nullptr;
    bool currentSlotIconHover = false;
    uint64_t lastNoticeRev = 0;
    vector<WsCellState> wsCells;
    unordered_map<uint64_t, WsBadgeAnim> wsBadges;
    unordered_map<uint64_t, uint64_t> winToWs;
    vector<ClockDigit> clockDigits;
    array<ClockDigitAnim, 6> clockAnim{};
    Box *clockDialHand = nullptr;
    Box *clockDialRing = nullptr;
    Box *clockDialDot = nullptr;
    Label *clockDateLabel = nullptr;
    float clockDialFrom = 0, clockDialCurrent = 0, clockDialTarget = 0;
    long long clockDialStart = 0;
    int clockDialDurMs = 300;
    int clockHandSecond = 0;
    bool clockDialAnimating = false;
    int clockYear = 0, clockMonth = 0, clockDay = 0;
    int clockHour = 0, clockMinute = 0, clockSecond = 0;
    bool clockShowSeconds = false;
    Color clockLastText{}, clockLastMuted{};
    clock_easter::Tier clockEasterTier = clock_easter::Tier::None;
    long long clockEasterStart = 0;
    long long clockEasterUntil = 0;
    bool clockEasterFinaleFired = false;
    bool clockEasterWasActive = false;

    Target hit() const {
        for (auto &h : hits)
            if (pointerX >= h.x && pointerX < h.x + h.width)
                return h.target;
        return {};
    }
    void buttonRect(Target t, float x, float width, bool drawHover = true, float pulseX = -1.f, float pulseW = -1.f) {
        // Two clocks have the same action but distinct anchors. Assign
        // occurrences before fitting so telemetry appearing cannot renumber them.
        t.instance = instance;
        if (t.kind == Target::Popup)
            t.control.instance = instance;
        Box *hover = nullptr;
        const float bh = max(16.f, float(config.height) - 10);
        if (drawHover) {
            hover = box(*content, text);
            // BarPill: surface spans widget height - 4, centred (bar y = 3 + 2 = 5).
            place(*hover, x, 5, width, bh);
        }
        lazer::Pulse pulse;
        const auto look = host.controls.hostLook.value_or(
            lazer::fallbackLook(light, config.flashGlow && !host.controls.suppressEffects));
        pulse.mount(*content, look, 0.f);
        Tween sc;
        sc.jump(1.f);
        hits.push_back({t, x, width, hover, pulse, {}, currentSlotNode, sc, currentSlotIconHover,
                        pulseX >= 0.f ? pulseX : x, pulseW >= 0.f ? pulseW : width, buildingWsViewport, x, width});
    }
    void button(Target t, float x, float width) { buttonRect(std::move(t), x, width, true); }

    // Quick bar tokens derived from the palette; Look carries no error token,
    // so keep Material's dark/light error tones as the fallback scheme.
    static constexpr FontWeight kSubtitleWeight = FontWeight::Medium;
    static constexpr FontWeight kMonoSubtitleWeight = FontWeight::SemiBold;
    Color errorTone() const {
        return host.controls.hostLook ? host.controls.hostLook->error : fallbackLook(light).error;
    }
    Color powerTone() const {
        return host.controls.hostLook ? host.controls.hostLook->warning : fallbackLook(light).warning;
    }
    Color secondaryTone() const {
        return light ? withAlpha(text, .55f) : blendColor(accentColor, hex("#FFFFFF"), .46f);
    }
    Color subtitleTone() const { return withAlpha(text, light ? .82f : .96f); }
    void applySubtitleStyle(Label *item) const {
        // Cairo 11px strokes already render with Medium weight at gamma-matched opacity;
        // omit the downward (0, 1) drop shadow that darkens descenders on dark bars.
        (void)item;
    }
    // Shared second-line vertical band matching ActiveWindow/Media/Clock/Network QML.
    float secondLineBandTop(float subLineH) const {
        const float widgetH = max(1.f, float(bar.barHeight()) - 6.f);
        return 3.f + (widgetH - (2.f * subLineH + 1.f)) / 2.f + subLineH + 1.f;
    }
    // MarqueeLabel.qml ping-pong scrolling: hold 1400ms, linear 18ms/px (min 2000ms).
    float marqueeOffset(const MarqueeState &m, long long now) const {
        if (!m.active || m.overflow <= 0.5f || reduce)
            return 0.f;
        const float hold = marqueeHold;
        const float leg = max(2000.f, m.overflow * 18.f);
        const float cycle = 2.f * (hold + leg);
        float age = fmodf(max(0.f, float(now - m.start) * 0.001f), cycle);
        if (age < hold)
            return 0.f;
        age -= hold;
        if (age < leg)
            return m.overflow * (age / leg);
        age -= leg;
        if (age < hold)
            return m.overflow;
        age -= hold;
        return m.overflow * (1.f - age / leg);
    }
    bool marqueeKeyActive(const char *key) const {
        auto it = marquees.find(key);
        return it != marquees.end() && (it->second.sweeping || it->second.pendingSweep);
    }
    bool slotHasSweep(const string &slotKey) const {
        if (slotKey == "active-window")
            return marqueeKeyActive("active-title") || marqueeKeyActive("active-caption");
        if (slotKey == "media")
            return marqueeKeyActive("media-primary") || marqueeKeyActive("media-secondary");
        if (slotKey == "bluetooth")
            return marqueeKeyActive("bt-device");
        if (slotKey == "notifications")
            return marqueeKeyActive("notice-latest");
        if (slotKey == "volume")
            return marqueeKeyActive("volume-sink");
        return false;
    }
    bool sampleMarqueeGlyphs(MarqueeState &m, long long nowMicros, bool &anyEnterVisible, bool &allEntersComplete) const {
        anyEnterVisible = false;
        allEntersComplete = !m.enters.empty();
        const float ageMs = max(0.f, float(nowMicros - m.sweepStart) * 0.001f);
        bool alive = false;
        for (auto &g : m.ghosts) {
            if (g.role == GlyphRole::ScanGhost) {
                if (ageMs < g.delayMs) {
                    g.curY = g.startY;
                    g.curOp = g.startOp;
                    alive = true;
                } else {
                    const float t = unit((ageMs - g.delayMs) / kGhostFallMs);
                    g.curY = g.startY + g.fallDist * easeInQuad(t);
                    g.curOp = g.startOp * (1.f - t);
                    if (t < 1.f)
                        alive = true;
                }
            } else if (g.role == GlyphRole::FastEnterExit) {
                if (ageMs < kFastEnterMs) {
                    const float t = unit(ageMs / kFastEnterMs);
                    g.curY = g.startY;
                    g.curOp = g.startOp + (1.f - g.startOp) * easeOutQuad(t);
                    alive = true;
                } else {
                    const float t = unit((ageMs - kFastEnterMs) / kFastExitMs);
                    g.curY = g.startY + g.fallDist * easeInQuad(t);
                    g.curOp = 1.f - t;
                    if (t < 1.f)
                        alive = true;
                }
            } else {
                const float t = unit(ageMs / kFastExitNowMs);
                g.curY = g.startY + g.fallDist * easeInQuad(t);
                g.curOp = g.startOp * (1.f - t);
                if (t < 1.f)
                    alive = true;
            }
        }
        const float baseDelay = m.enterDelayMs > 0.f ? m.enterDelayMs : kScanGapMs;
        for (auto &e : m.enters) {
            const float started = baseDelay + e.delayMs;
            e.curY = 0.f;
            if (ageMs < started) {
                e.curOp = 0.f;
                allEntersComplete = false;
                alive = true;
            } else {
                const float t = unit((ageMs - started) / kScanRevealMs);
                e.curOp = t;
                if (e.curOp > 0.01f)
                    anyEnterVisible = true;
                if (t < 1.f) {
                    allEntersComplete = false;
                    alive = true;
                }
            }
        }
        return alive;
    }
    void interruptMarqueeSweep(MarqueeState &m, const string &nextText, float prevSlotW, long long nowMicros) {
        bool anyEnterVisible = false;
        bool allEntersComplete = false;
        sampleMarqueeGlyphs(m, nowMicros, anyEnterVisible, allEntersComplete);
        // Incoming title already finished revealing: exit normally from it.
        if (allEntersComplete) {
            m.prevText = m.text;
            m.prevScrollX = 0.f;
            m.prevSlotW = prevSlotW;
            m.pendingMode = SweepMode::Scan;
            m.enterDelayMs = 0.f;
            m.keepSweepClock = false;
            m.ghosts.clear();
            m.enters.clear();
            m.ghostSpan = 0.f;
            m.text = nextText;
            m.pendingSweep = true;
            m.sweeping = false;
            return;
        }
        // Still inside the retiring phase before the queued replacement started entering:
        // escalate FastEnterThenExit -> FastExit, or keep an already-running FastExit untouched.
        if (m.sweepMode != SweepMode::Scan && !anyEnterVisible) {
            if (m.sweepMode == SweepMode::FastEnterThenExit) {
                float span = 0.f;
                vector<MarqueeGlyph> kept;
                kept.reserve(m.ghosts.size());
                for (auto &g : m.ghosts) {
                    if (g.curOp <= 0.01f)
                        continue;
                    g.role = GlyphRole::FastExitOnly;
                    g.startOp = g.curOp;
                    g.startY = g.curY;
                    g.fallDist = max(0.f, m.sweepFallDist - g.curY);
                    g.delayMs = 0.f;
                    g.node = nullptr;
                    span = max(span, g.x + g.w);
                    kept.push_back(std::move(g));
                }
                m.ghosts = std::move(kept);
                m.ghostSpan = span;
                m.keepSweepClock = false;
            } else {
                m.keepSweepClock = true;
            }
            m.enters.clear();
            m.prevText = m.text;
            m.prevScrollX = 0.f;
            m.prevSlotW = prevSlotW;
            m.pendingMode = SweepMode::FastExit;
            m.enterDelayMs = kFastExitNowMs;
            m.text = nextText;
            m.pendingSweep = true;
            m.sweeping = false;
            return;
        }
        // Current incoming title is partially visible: quickly finish entering the whole line,
        // then drop/fade it out as a whole line before starting the next title. If no enter char
        // is visible yet (still in the initial blank gap), skip flashing it and just fast-exit
        // the outgoing ghosts before entering the next title.
        vector<MarqueeGlyph> nextGhosts;
        nextGhosts.reserve(m.ghosts.size() + (anyEnterVisible ? m.enters.size() : 0));
        float span = 0.f;
        for (auto &g : m.ghosts) {
            if (g.curOp <= 0.01f)
                continue;
            g.role = GlyphRole::FastExitOnly;
            g.startOp = g.curOp;
            g.startY = g.curY;
            g.fallDist = max(0.f, m.sweepFallDist - g.curY);
            g.delayMs = 0.f;
            g.node = nullptr;
            span = max(span, g.x + g.w);
            nextGhosts.push_back(std::move(g));
        }
        if (anyEnterVisible) {
            for (auto &e : m.enters) {
                e.role = GlyphRole::FastEnterExit;
                e.startOp = e.curOp;
                e.startY = 0.f;
                e.curY = 0.f;
                e.fallDist = m.sweepFallDist;
                e.delayMs = 0.f;
                e.node = nullptr;
                span = max(span, e.x + e.w);
                nextGhosts.push_back(std::move(e));
            }
            m.pendingMode = SweepMode::FastEnterThenExit;
            m.enterDelayMs = kFastEnterMs + kFastExitMs;
        } else {
            m.pendingMode = SweepMode::FastExit;
            m.enterDelayMs = kFastExitNowMs;
        }
        m.ghosts = std::move(nextGhosts);
        m.ghostSpan = span;
        m.enters.clear();
        m.prevText = m.text;
        m.prevScrollX = 0.f;
        m.prevSlotW = prevSlotW;
        m.keepSweepClock = false;
        m.text = nextText;
        m.pendingSweep = true;
        m.sweeping = false;
    }
    Label *mountMarquee(const string &key, const string &value, float x, float slotW, float size, Color color,
                        FontWeight weight, bool uiFont, bool subtitle) {
        auto &m = marquees[key];
        const bool hadText = !m.text.empty();
        const bool changed = (m.text != value);
        const float prevSlotW = m.lastSlotW;
        if (changed && hadText && !reduce) {
            if (m.pendingSweep) {
                // Supersede an unrendered target without flashing it or losing the outgoing text.
                m.text = value;
            } else if (m.sweeping) {
                interruptMarqueeSweep(m, value, prevSlotW, micros());
            } else {
                m.prevText = m.text;
                m.prevScrollX = m.lastOffset;
                m.prevSlotW = prevSlotW;
                m.pendingMode = SweepMode::Scan;
                m.enterDelayMs = 0.f;
                m.keepSweepClock = false;
                m.ghostSpan = max(slotW, prevSlotW);
                m.pendingSweep = true;
                m.sweeping = false;
                m.ghosts.clear();
                m.enters.clear();
                m.text = value;
            }
        } else if (changed) {
            m.clearSweep();
            m.text = value;
        }
        // Keep outgoing ghosts in a sibling host sized to the wider previous slot so shrinking
        // active-window titles are wiped smoothly by the slot clip alongside Media instead of
        // disappearing on frame 0 at the new shorter text width.
        auto *ghostHost = child<Node>(*content);
        const float ghostW = max(1.f, max(slotW, m.ghostSpan));
        place(*ghostHost, round(x), 0.f, ghostW, float(bar.barHeight()));
        ghostHost->setClipChildren(true);
        ghostHost->setHitTestVisible(false);
        auto *clip = child<Node>(*content);
        const float lineH = max(1.f, ceil(size * 1.45f));
        place(*clip, round(x), 0.f, max(1.f, slotW), float(bar.barHeight()));
        clip->setClipChildren(true);
        clip->setHitTestVisible(false);
        auto *l = label(*clip, value, size, color, weight);
        // Lock single-line box height & baseline to font metrics so marquee scrolling
        // never bobs vertically when glyphs or fallback fonts enter the visible span.
        l->setBaselineMode(LabelBaselineMode::TextFixedHeight);
        if (uiFont)
            applyUiFont(l);
        if (subtitle)
            applySubtitleStyle(l);
        if (changed && !reduce && (m.pendingSweep || m.sweeping))
            l->setOpacity(0.f);
        m.label = l;
        m.clip = clip;
        m.ghostHost = ghostHost;
        m.baseX = round(x);
        m.lastSlotW = slotW;
        m.size = size;
        m.color = color;
        m.weight = weight;
        m.uiFont = uiFont;
        m.subtitle = subtitle;
        m.baseY = round(mid - lineH / 2.f);
        if (reduce) {
            m.overflow = 0.f;
            m.active = false;
            m.clearSweep();
            l->setMaxWidth(max(1.f, slotW));
        } else {
            l->setMaxWidth(100000.f);
        }
        if (changed) {
            m.start = micros();
            m.lastOffset = 0.f;
        }
        if (m.sweeping || m.pendingSweep)
            l->setOpacity(0.f);
        return l;
    }
    void buildMarqueeSweep(MarqueeState &m, float slotW, Renderer &cr) {
        constexpr int maxChars = 96;
        TextFont font;
        font.weight = m.weight;
        font.family = m.uiFont ? (config.uiFontFamily.empty() ? string{} : config.uiFontFamily) : monoFamily();
        auto buildOffsets = [](const vector<string> &chars, vector<size_t> &offsets) {
            offsets.clear();
            offsets.reserve(chars.size() + 1);
            size_t pos = 0;
            offsets.push_back(0);
            for (const auto &ch : chars) {
                pos += ch.size();
                offsets.push_back(pos);
            }
        };
        // Shape each full string ONCE via Pango cursor stops so every glyph sits
        // at its exact fractional subpixel coordinate (matching m.label with zero
        // ceil()-quantization spacing drift and zero handback jitter).
        auto newChars = splitUtf8Chars(m.text);
        vector<size_t> newByteOffsets;
        vector<float> newStops;
        buildOffsets(newChars, newByteOffsets);
        cr.measureTextCursorStops(m.text, m.size, newByteOffsets, newStops, font);
        const float newW = newStops.empty() ? 0.f : newStops.back();
        const float span = max(1.f, min(newW, slotW));
        if (m.pendingMode == SweepMode::Scan) {
            auto oldChars = splitUtf8Chars(m.prevText);
            vector<size_t> oldByteOffsets;
            vector<float> oldStops;
            buildOffsets(oldChars, oldByteOffsets);
            cr.measureTextCursorStops(m.prevText, m.size, oldByteOffsets, oldStops, font);
            const float oldW = oldStops.empty() ? 0.f : oldStops.back();
            const float oldSlotW = m.prevSlotW > 0.f ? m.prevSlotW : slotW;
            const float viewRight = min(oldW, oldSlotW);
            const float fallSpan = max(1.f, max(span, viewRight));
            const float maxScroll = max(0.f, oldW - viewRight);
            const float scrollX = clamp(m.prevScrollX, 0.f, maxScroll);
            m.sweepFallDist = max(12.f, ceil(m.size * 1.35f));
            m.ghosts.clear();
            m.ghostSpan = 0.f;
            int created = 0;
            for (size_t i = 0; i < oldChars.size() && i + 1 < oldStops.size() && created < maxChars; ++i) {
                const float x0 = oldStops[i] - scrollX;
                const float x1 = oldStops[i + 1] - scrollX;
                if (viewRight > 0.f && (x1 <= 0.f || x0 >= viewRight))
                    continue;
                const float delay = x0 <= fallSpan
                                        ? round(kScanSweepMs * clamp(x0 / fallSpan, 0.f, 1.f))
                                        : round(kScanSweepMs + kFallTailMs * (x0 - fallSpan) /
                                                                   max(1.f, max(slotW, oldSlotW) - fallSpan));
                m.ghostSpan = max(m.ghostSpan, x1);
                m.ghosts.push_back(
                    {oldChars[i], x0, max(1.f, x1 - x0), delay, m.sweepFallDist, GlyphRole::ScanGhost, 1.f, 0.f, 1.f,
                     0.f, nullptr});
                ++created;
            }
            m.sweepStart = micros();
            m.sweepMode = SweepMode::Scan;
            m.enterDelayMs = 0.f;
        } else {
            if (!m.keepSweepClock)
                m.sweepStart = micros();
            m.sweepMode = m.pendingMode;
            m.keepSweepClock = false;
        }
        m.enters.clear();
        int created = 0;
        for (size_t i = 0; i < newChars.size() && i + 1 < newStops.size() && created < maxChars; ++i) {
            const float x0 = newStops[i];
            const float x1 = newStops[i + 1];
            if (x0 >= slotW)
                break;
            const float delay = round(kScanSweepMs * clamp(x0 / span, 0.f, 1.f));
            m.enters.push_back(
                {newChars[i], x0, max(1.f, x1 - x0), delay, 0.f, GlyphRole::ScanGhost, 0.f, 0.f, 0.f, 0.f, nullptr});
            ++created;
        }
        if (m.ghostHost)
            place(*m.ghostHost, m.baseX, 0.f, max(1.f, max(slotW, m.ghostSpan)), float(bar.barHeight()));
        m.pendingSweep = false;
        m.sweeping = !m.ghosts.empty() || !m.enters.empty();
    }
    void applyMarqueeGlyphNodes(MarqueeState &m) {
        for (auto &g : m.ghosts) {
            if (!g.node)
                continue;
            g.node->setPosition(g.x, m.baseY + g.curY);
            g.node->setOpacity(g.curOp);
        }
        for (auto &e : m.enters) {
            if (!e.node)
                continue;
            e.node->setPosition(e.x, m.baseY);
            e.node->setOpacity(e.curOp);
        }
    }
    void mountMarqueeSweepNodes(MarqueeState &m, Renderer &cr) {
        if (!m.clip || !m.sweeping)
            return;
        Node *ghostParent = m.ghostHost ? m.ghostHost : m.clip;
        auto makeGlyph = [&](Node &parent, MarqueeGlyph &g) {
            auto *gl = label(parent, g.ch, m.size, m.color, m.weight);
            gl->setBaselineMode(LabelBaselineMode::TextFixedHeight);
            if (m.uiFont)
                applyUiFont(gl);
            else
                gl->setFontFamily(monoFamily());
            if (m.subtitle)
                applySubtitleStyle(gl);
            // Measure immediately so Noctalia initializes m_baselineOffset; otherwise
            // the glyph paints with its baseline at m.baseY (~13px too high).
            gl->measure(cr);
            gl->setPosition(g.x, m.baseY + g.curY);
            gl->setOpacity(g.curOp);
            g.node = gl;
        };
        bool anyVis = false, allDone = false;
        sampleMarqueeGlyphs(m, micros(), anyVis, allDone);
        for (auto &g : m.ghosts)
            makeGlyph(*ghostParent, g);
        for (auto &e : m.enters)
            makeGlyph(*m.clip, e);
        if (m.label)
            m.label->setOpacity(0.f);
    }
    bool advanceMarqueeSweep(MarqueeState &m, long long nowMicros) {
        if (!m.sweeping)
            return false;
        bool anyVis = false, allDone = false;
        const bool alive = sampleMarqueeGlyphs(m, nowMicros, anyVis, allDone);
        applyMarqueeGlyphNodes(m);
        if (!alive) {
            if (m.ghostHost) {
                for (auto &g : m.ghosts)
                    if (g.node)
                        m.ghostHost->removeChild(g.node);
            } else if (m.clip) {
                for (auto &g : m.ghosts)
                    if (g.node)
                        m.clip->removeChild(g.node);
            }
            if (m.clip) {
                for (auto &e : m.enters)
                    if (e.node)
                        m.clip->removeChild(e.node);
            }
            m.clearSweep();
            m.start = nowMicros;
            return false;
        }
        return true;
    }
    void finalizeMarquee(const string &key, Label *l, float slotW, float y, Renderer &cr) {
        auto it = marquees.find(key);
        if (it == marquees.end() || it->second.label != l)
            return;
        auto &m = it->second;
        l->measure(cr);
        m.baseY = round(y);
        if (reduce) {
            m.overflow = 0.f;
            m.active = false;
            m.clearSweep();
            l->setMaxWidth(max(1.f, slotW));
            l->setPosition(0.f, m.baseY);
            return;
        }
        const float overflow = max(0.f, l->width() - slotW);
        const bool wasActive = m.active;
        m.overflow = overflow;
        m.active = overflow > 0.5f;
        if (m.active && !wasActive)
            m.start = micros();
        if (m.pendingSweep) {
            buildMarqueeSweep(m, slotW, cr);
            mountMarqueeSweepNodes(m, cr);
        } else if (m.sweeping && ((!m.ghosts.empty() && !m.ghosts[0].node) || (!m.enters.empty() && !m.enters[0].node))) {
            mountMarqueeSweepNodes(m, cr);
        }
        if (m.sweeping) {
            l->setOpacity(0.f);
            l->setPosition(0.f, m.baseY);
            m.lastOffset = 0.f;
        } else {
            const float off = marqueeOffset(m, micros());
            m.lastOffset = off;
            l->setOpacity(1.f);
            l->setPosition(-off, m.baseY);
        }
    }

    float measureText(Renderer &r, const string &t, float size, FontWeight weight, const char *family = nullptr) {
        if (!content || t.empty())
            return 0;
        auto *probe = label(*content, t, size, text, weight);
        if (family)
            probe->setFontFamily(family);
        probe->setMaxLines(1);
        probe->measure(r);
        const float w = probe->width();
        auto owned = content->removeChild(probe);
        return w;
    }

    // SettingsService resolved mono family/scale (bar subtitles, clock readouts).
    float mono11() const { return round(11.f * config.monoFontScale); }
    const string &monoFamily() const { return config.monoFontFamily; }
    // UI family/scale for prose widgets (window title, media lines, workspace numbers).
    float uiSize(float base) const { return round(base * config.uiFontScale); }
    const char *uiFamilyArg() const { return config.uiFontFamily.empty() ? nullptr : config.uiFontFamily.c_str(); }
    void applyUiFont(Label *item) const {
        if (!config.uiFontFamily.empty())
            item->setFontFamily(config.uiFontFamily);
    }
    float clockTimeSize() const { return round(16.f * config.monoFontScale); }
    float clockDateSize() const { return round(11.f * config.monoFontScale); }
    float clockDialSize() const { return max(8.f, round(11.f * config.monoFontScale)); }
    Color clockMuted() const {
        return host.controls.hostLook
                   ? host.controls.hostLook->muted
                   : lazer::fallbackLook(light, config.flashGlow && !host.controls.suppressEffects).muted;
    }

    void initClockState() {
        const int vals[6] = {clockHour / 10,   clockHour % 10,   clockMinute / 10,
                             clockMinute % 10, clockSecond / 10, clockSecond % 10};
        for (int i = 0; i < 6; ++i) {
            clockAnim[i].target = vals[i];
            clockAnim[i].from = clockAnim[i].to = clockAnim[i].display = float(vals[i]);
            clockAnim[i].animating = false;
            clockAnim[i].easter = false;
        }
        clockDialCurrent = clockDialTarget = clockDialFrom = float(clockSecond) * 6.f;
        clockDialDurMs = 300;
        clockHandSecond = clockSecond;
        clockDialAnimating = false;
    }

    bool clockEasterActive(long long nowUs = -1) const {
        if (clockEasterTier == clock_easter::Tier::None || clockEasterUntil <= 0)
            return false;
        if (nowUs < 0)
            nowUs = micros();
        return nowUs < clockEasterUntil;
    }

    void fireClockWidgetPulse() {
        for (auto &h : hits) {
            if (h.target.kind == Target::Popup && h.target.control.type == Control::Calendar)
                h.pulse.restart(reduce);
        }
    }

    void triggerClockRollover(clock_easter::Tier tier) {
        if (tier == clock_easter::Tier::None)
            return;
        const long long nowUs = micros();
        const auto spec = clock_easter::specFor(tier);
        clockEasterTier = tier;
        clockEasterStart = nowUs;
        clockEasterUntil = nowUs + static_cast<long long>(spec.celebrationMs) * 1000LL;
        clockEasterFinaleFired = false;
        clockEasterWasActive = true;

        const int vals[6] = {clockHour / 10,   clockHour % 10,   clockMinute / 10,
                             clockMinute % 10, clockSecond / 10, clockSecond % 10};
        for (size_t i = 0; i < clockAnim.size(); ++i) {
            auto &a = clockAnim[i];
            a.target = vals[i];
            if (reduce) {
                a.from = a.to = a.display = float(vals[i]);
                a.animating = false;
                a.easter = false;
            } else {
                a.from = clock_easter::mod10(a.display);
                a.display = a.from;
                a.to = clock_easter::forwardTarget(a.from, vals[i], spec.clockLaps[i]);
                a.start = nowUs + static_cast<long long>(int(i) * spec.clockStaggerMs) * 1000LL;
                a.dur = spec.clockDurMs[i];
                a.animating = true;
                a.easter = true;
            }
        }
        if (!reduce && spec.dialExtraTurns > 0.f) {
            clockDialFrom = clockDialCurrent;
            clockDialTarget = clockDialCurrent + spec.dialExtraTurns * 360.f;
            clockDialStart = nowUs;
            clockDialDurMs = spec.dialDurMs;
            clockDialAnimating = true;
        }
        fireClockWidgetPulse();
        if (!reduce && (tier == clock_easter::Tier::Year || tier == clock_easter::Tier::Month)) {
            const float cx = widgetCenterX("clock");
            if (cx >= 0.f) {
                auto [sw, sh] = bar.outputExtent();
                const float ox = float(config.margin) + cx;
                const float oy = (config.bottom ? float(sh - config.margin - bar.barHeight()) : float(config.margin)) +
                                 float(bar.barHeight()) * 0.5f;
                host.controls.ripple.trigger(bar.outputName(), ox, oy);
            }
        }
        if (!clockShowSeconds && config.clockRolling) {
            clockShowSeconds = true;
            dirty = true;
        }
        bar.requestUpdate();
    }

    // Quick Clock.qml second-hand dial: subtitle-toned ring, accent hand and centre dot.
    void buildClockDial(float dialX, float dialY, float dialSize) {
        auto ring = box(*content, transparent);
        place(*ring, round(dialX), round(dialY), dialSize, dialSize);
        ring->setRadius(dialSize / 2.f);
        ring->setBorder(sub, 1.f);
        clockDialRing = ring;
        const float handH = max(2.f, dialSize / 2.f - 1.f);
        auto hand = box(*content, accentColor);
        place(*hand, round(dialX + (dialSize - 1.f) / 2.f), round(dialY + dialSize / 2.f - handH), 1.f, handH);
        hand->setTransformOrigin(.5f, handH);
        clockDialHand = hand;
        hand->setRotation(clockDialCurrent * kPi / 180.f);
        auto dot = box(*content, accentColor);
        dot->setRadius(1.25f);
        place(*dot, round(dialX + (dialSize - 2.5f) / 2.f), round(dialY + (dialSize - 2.5f) / 2.f), 2.5f, 2.5f);
        clockDialDot = dot;
    }

    void syncClockTargets() {
        const Color mutedColor = clockMuted();
        const int vals[6] = {clockHour / 10,   clockHour % 10,   clockMinute / 10,
                             clockMinute % 10, clockSecond / 10, clockSecond % 10};
        clockLastText = text;
        clockLastMuted = mutedColor;
        for (size_t i = 0; i < clockAnim.size(); ++i) {
            auto &a = clockAnim[i];
            const int target = vals[i];
            if (a.target == target)
                continue;
            if (a.animating && a.easter) {
                const int oldTarget = a.target;
                a.target = target;
                int delta = target - oldTarget;
                if (delta < 0)
                    delta += 10;
                a.to += float(delta);
                continue;
            }
            a.from = clock_easter::mod10(a.display);
            a.display = a.from;
            a.target = target;
            a.to = float(target);
            a.start = micros();
            a.dur = i < 2 ? 2400 : (i < 4 ? 1200 : 300);
            a.animating = !reduce;
            a.easter = false;
            if (reduce)
                a.display = float(target);
        }
        for (size_t i = 0; i < clockDigits.size() && i < clockAnim.size(); ++i) {
            clockDigits[i].colorTarget = clockAnim[i].target;
            for (int k = 0; k < 10; ++k)
                clockDigits[i].strips[k]->setColor(k == clockAnim[i].target ? text : mutedColor);
        }
        if (clockSecond != clockHandSecond) {
            const int delta = (clockSecond - clockHandSecond + 60) % 60;
            clockHandSecond = clockSecond;
            if (delta != 0) {
                if (clockDialAnimating && clockDialDurMs > 300) {
                    clockDialTarget += float(delta) * 6.f;
                } else {
                    clockDialFrom = clockDialCurrent;
                    clockDialTarget += float(delta) * 6.f;
                    clockDialStart = micros();
                    clockDialDurMs = 300;
                    clockDialAnimating = !reduce;
                    if (reduce)
                        clockDialCurrent = clockDialTarget;
                    if (clockDialHand)
                        clockDialHand->setRotation(clockDialCurrent * kPi / 180.f);
                }
            }
        }
    }

    // MotionTokens clock flip pacing: OutCubic over 2400/1200/300 ms per row;
    // rollover Easter egg uses multi-lap OutQuint cascade + modular strip wrap.
    bool advanceClock() {
        bool moving = false;
        const long long nowUs = micros();
        const Color mutedColor = clockMuted();
        const bool paletteChanged = clockLastText != text || clockLastMuted != mutedColor;
        if (paletteChanged) {
            clockLastText = text;
            clockLastMuted = mutedColor;
        }
        const bool celebrating = clockEasterActive(nowUs);
        const float celebMs = celebrating ? float(nowUs - clockEasterStart) / 1000.f : 0.f;
        const auto celebSpec = celebrating ? clock_easter::specFor(clockEasterTier) : clock_easter::Spec{};
        if (celebrating && celebSpec.finaleAtMs > 0 && !clockEasterFinaleFired && celebMs >= float(celebSpec.finaleAtMs)) {
            clockEasterFinaleFired = true;
            fireClockWidgetPulse();
        }
        if (!celebrating && clockEasterWasActive) {
            clockEasterWasActive = false;
            clockEasterTier = clock_easter::Tier::None;
            if (clockDateLabel)
                clockDateLabel->setColor(sub);
            if (clockDialHand)
                clockDialHand->setFill(accentColor);
            if (clockDialDot)
                clockDialDot->setFill(accentColor);
            if (clockDialRing)
                clockDialRing->setBorder(sub, 1.f);
            for (size_t i = 0; i < clockDigits.size() && i < clockAnim.size(); ++i)
                for (int k = 0; k < 10; ++k)
                    clockDigits[i].strips[k]->setColor(k == clockAnim[i].target ? text : mutedColor);
        }
        const Color celebCol =
            celebrating ? clock_easter::celebrationColor(clockEasterTier, accentColor, light, celebMs) : accentColor;
        if (celebrating) {
            moving = true;
            const float fadeOut =
                1.f - unit((celebMs - float(celebSpec.celebrationMs) * 0.72f) /
                           max(1.f, float(celebSpec.celebrationMs) * 0.28f));
            const Color dateCol = blendColor(sub, celebCol, fadeOut * (clockEasterTier == clock_easter::Tier::Year ? 1.f : 0.75f));
            if (clockDateLabel)
                clockDateLabel->setColor(dateCol);
            if (clockDialHand)
                clockDialHand->setFill(celebCol);
            if (clockDialDot)
                clockDialDot->setFill(celebCol);
            if (clockDialRing)
                clockDialRing->setBorder(blendColor(sub, celebCol, fadeOut * 0.85f), 1.f);
        }
        for (size_t i = 0; i < clockAnim.size(); ++i) {
            auto &a = clockAnim[i];
            if (a.animating) {
                if (nowUs < a.start) {
                    moving = true;
                } else {
                    const float t = reduce ? 1.f : unit(float(nowUs - a.start) / (float(max(1LL, a.dur)) * 1000.f));
                    const float u = 1.f - t;
                    const float eased = a.easter ? clock_easter::easeOutQuint(t) : (1.f - u * u * u);
                    a.display = a.from + (a.to - a.from) * eased;
                    if (t >= 1.f) {
                        a.display = float(a.target);
                        a.from = a.to = a.display;
                        a.animating = false;
                        a.easter = false;
                    } else {
                        moving = true;
                    }
                }
            }
            if (i < clockDigits.size()) {
                auto &d = clockDigits[i];
                if (celebrating) {
                    const bool spinning = a.animating && a.easter;
                    const Color hi = spinning ? celebCol : blendColor(text, celebCol, clockEasterTier == clock_easter::Tier::Year ? 0.65f : 0.35f);
                    const Color lo = spinning ? blendColor(mutedColor, celebCol, 0.45f) : mutedColor;
                    for (int k = 0; k < 10; ++k)
                        d.strips[k]->setColor((spinning || k == a.target) ? hi : lo);
                    d.colorTarget = -1;
                } else if (paletteChanged || d.colorTarget != a.target) {
                    for (int k = 0; k < 10; ++k)
                        d.strips[k]->setColor(k == a.target ? text : mutedColor);
                    d.colorTarget = a.target;
                }
                if (d.applied != a.display) {
                    const float phase = clock_easter::mod10(a.display);
                    for (int k = 0; k < 10; ++k) {
                        const float diff = clock_easter::wrapDiff(k, phase);
                        d.strips[k]->setPosition(round((d.cellW - d.stripW[k]) / 2.f),
                                                 (d.cellH - d.labelH) / 2.f + diff * d.cellH);
                    }
                    d.applied = a.display;
                }
            }
        }
        if (clockDialAnimating) {
            const float t = reduce ? 1.f : unit(elapsed(clockDialStart) / float(max(1, clockDialDurMs)));
            const float u = 1.f - t;
            const float eased = clockDialDurMs > 300 ? clock_easter::easeOutQuint(t) : (1.f - u * u * u);
            clockDialCurrent = clockDialFrom + (clockDialTarget - clockDialFrom) * eased;
            if (t >= 1.f) {
                clockDialCurrent = clockDialTarget;
                clockDialDurMs = 300;
                clockDialAnimating = false;
            } else {
                moving = true;
            }
            if (clockDialHand)
                clockDialHand->setRotation(clockDialCurrent * kPi / 180.f);
        }
        return moving;
    }

    const App *app(const Niri::Window &w) const {
        string key = fold(w.appId);
        if (key.ends_with(".desktop"))
            key.resize(key.size() - 8);
        if (key.empty())
            return nullptr;
        if (auto it = apps.find(key); it != apps.end())
            return it->second;
        if (auto dot = key.rfind('.'); dot != string::npos && dot + 1 < key.size()) {
            if (auto it = apps.find(key.substr(dot + 1)); it != apps.end())
                return it->second;
        }
        return nullptr;
    }
    string windowIconPath(const Niri::Window &w) const {
        if (auto a = app(w); a && !a->icon.empty())
            return a->icon;
        if (w.appId.empty())
            return {};
        if (auto path = index.iconPath(w.appId); !path.empty())
            return path;
        string key = fold(w.appId);
        if (key.ends_with(".desktop"))
            key.resize(key.size() - 8);
        if (auto path = index.iconPath(key); !path.empty())
            return path;
        if (auto dot = key.rfind('.'); dot != string::npos && dot + 1 < key.size()) {
            if (auto path = index.iconPath(key.substr(dot + 1)); !path.empty())
                return path;
        }
        return {};
    }
    void icon(Renderer &r, const Niri::Window *win, float x, float size, CrossfadeImage *fade = nullptr) {
        const string newPath = win ? windowIconPath(*win) : "";
        if (fade) {
            if (fade->current != newPath) {
                if (!fade->current.empty() && !newPath.empty() && !reduce) {
                    fade->outgoing = fade->current;
                    fade->t.jump(0.f);
                    fade->t.target(1.f);
                    fade->active = true;
                } else {
                    fade->outgoing.clear();
                    fade->t.jump(1.f);
                    fade->active = false;
                }
                fade->current = newPath;
            }
            if (fade->active && !fade->outgoing.empty()) {
                auto outImg = child<Image>(*content);
                place(*outImg, x, mid - size / 2, size, size);
                outImg->setSourceFile(r, fade->outgoing);
                outImg->setOpacity(1.f - fade->t.current);
                fade->outImg = outImg;
            }
        }
        if (newPath.empty()) {
            svg(*content, r, win ? "window.svg" : "niri.svg", size, win ? sub : text)->setPosition(x, mid - size / 2);
            return;
        }
        auto img = child<Image>(*content);
        place(*img, x, mid - size / 2, size, size);
        img->setSourceFile(r, newPath);
        if (fade && fade->active) {
            img->setOpacity(fade->t.current);
            fade->inImg = img;
        }
        updates.emplace_back([img](Renderer &r) {
            if (img->loadState() == ImageLoadState::Failed && img->sourcePath() != iconRoot() + "/window.svg") {
                img->setForegroundTint(fixedColorSpec(muted));
                img->setSourceFile(r, iconRoot() + "/window.svg");
            }
        });
    }

    vector<const Niri::Window *> windows(uint64_t id) const {
        vector<const Niri::Window *> result;
        for (auto &win : niri.windows)
            if (win.workspace == id)
                result.push_back(&win);
        ranges::sort(result, [](auto a, auto b) { return tie(a->position, a->id) < tie(b->position, b->id); });
        return result;
    }
    struct WsCellMetrics {
        float slot = 22.f, contentW = 22.f, width = 42.f, contentX = 0.f;
    };
    WsCellMetrics wsCellMetrics(Renderer &r, const Niri::Workspace &ws, int icons, float cellX = 0.f) {
        const float widgetH = max(16.f, float(bar.barHeight() > 0 ? bar.barHeight() : config.height) - 6.f);
        const float textW = measureText(r, to_string(ws.index), uiSize(12), FontWeight::Bold, uiFamilyArg());
        const float slot = max(22.f, ceil(textW) + 12.f);
        const float contentW = icons > 0 ? slot + float(icons) * 25.f : slot;
        const float w = max(widgetH, contentW + 18.f);
        const float contentX = cellX + (w - contentW) / 2.f;
        return {slot, contentW, w, contentX};
    }
    float workspaceWidth(Renderer &r) {
        float w = 0;
        for (auto ws : spaces) {
            const int icons = int(windows(ws->id).size());
            w += wsCellMetrics(r, *ws, icons).width;
        }
        return w + 6.f * max(0, int(spaces.size()) - 1);
    }
    void nudgeWorkspaceScroll(int dir) {
        if (!wsOverflow)
            return;
        const float vpW = max(1.f, wsAllocatedW);
        const float maxScroll = max(0.f, wsStripW - vpW);
        const float step = max(80.f, round(vpW * 0.5f));
        const float next = clamp(wsScrollTarget + float(dir) * step, 0.f, maxScroll);
        wsManualScrollDelta = next - wsActiveScrollTarget;
        wsScrollTarget = next;
        wsScrollX.target(wsScrollTarget);
        bar.requestUpdate();
    }
    void drawSpaces(Renderer &r, Node &viewportNode, float vpW, float h, const Color &fadeBg) {
        // Keep the full workspace strip inside a clipped scrolling viewport.
        // On overflow, prioritize keeping the active workspace and most recently
        // focused window content visible, with edge gradient cues for navigation.
        wsViewportNode = &viewportNode;
        wsAllocatedW = max(1.f, vpW);
        wsStripW = workspaceWidth(r);
        wsScrollInner = child<Node>(viewportNode);
        place(*wsScrollInner, -round(wsScrollX.current), 0.f, max(wsStripW, wsAllocatedW), h);
        wsScrollInner->setClipChildren(false);
        wsLeftCueHitIdx = wsRightCueHitIdx = string::npos;

        const int nSpaces = int(spaces.size());
        if (!nSpaces) {
            wsOverflow = false;
            wsActiveScrollTarget = wsManualScrollDelta = wsScrollTarget = 0.f;
            wsScrollX.jump(0.f);
            return;
        }
        // Register scroll chevron hits before clipped workspace/window hits so
        // visible edge cues intercept clicks cleanly without hitting hidden items.
        auto addCueHit = [&](uint64_t dirId) -> size_t {
            lazer::Pulse pulse;
            Tween sc;
            sc.jump(1.f);
            hits.push_back({{Target::WsScroll, dirId}, 0.f, 0.f, nullptr, pulse, {}, nullptr, sc, false, 0.f, 0.f,
                            false, 0.f, 0.f});
            return hits.size() - 1;
        };
        wsLeftCueHitIdx = addCueHit(0);
        wsRightCueHitIdx = addCueHit(1);

        struct WsSpan {
            float cellL = 0.f, cellR = 0.f, badgeL = 0.f, badgeR = 0.f;
        };
        struct WinSpan {
            uint64_t id = 0;
            int wsIdx = 0;
            float l = 0.f, r = 0.f;
            uint64_t recency = 0;
            uint64_t wsRecency = 0;
            bool isFocused = false;
            bool isWsActive = false;
        };
        vector<WsSpan> wsSpans(nSpaces);
        vector<WinSpan> winSpans;
        int activeIdx = 0;
        uint64_t curActiveId = 0;
        for (int i = 0; i < nSpaces; ++i) {
            if (spaces[i]->active) {
                activeIdx = i;
                curActiveId = spaces[i]->id;
                break;
            }
        }
        if (!curActiveId)
            curActiveId = spaces[0]->id;

        Node *savedContent = content;
        content = wsScrollInner;
        const bool savedInWs = buildingWsViewport;
        buildingWsViewport = true;

        float sx = 0.f;
        const auto badgeLook = host.controls.hostLook.value_or(
            lazer::fallbackLook(light, config.flashGlow && !host.controls.suppressEffects));
        for (int i = 0; i < nSpaces; ++i) {
            auto &ws = *spaces[i];
            const auto wins = windows(ws.id);
            const int icons = int(wins.size());
            const auto cm = wsCellMetrics(r, ws, icons, sx);
            const float slot = cm.slot;
            const float w = cm.width;
            const float contentX = cm.contentX;
            wsSpans[i] = {sx, sx + w, contentX, contentX + slot};
            if (ws.active) {
                activeFill = box(*content, withAlpha(accentColor, light ? .14f : .11f));
                if (hadActive) {
                    activeX.target(sx);
                    activeWidth.target(w);
                } else {
                    activeX.jump(sx);
                    activeWidth.jump(w);
                }
                place(*activeFill, activeX.current, 5, activeWidth.current, max(16.f, float(config.height) - 10));
            }
            auto [bit, bInserted] = wsBadges.try_emplace(ws.id);
            auto &ba = bit->second;
            ba.seen = true;
            const bool wasActive = ba.active;
            ba.active = ws.active;
            if (bInserted || !hadActive || reduce) {
                ba.opacity.jump(ws.active ? 1.f : 0.f);
                ba.x.jump(contentX);
                ba.cellX.jump(sx);
                ba.cellW.jump(w);
            } else {
                ba.opacity.target(ws.active ? 1.f : 0.f);
                ba.x.target(contentX);
                ba.cellX.target(sx);
                ba.cellW.target(w);
                if (!wasActive && ws.active)
                    ba.pulse.restart(false);
                else if (!ws.active && ba.pulse.start)
                    ba.pulse.cancel();
            }
            const float curCellX = ba.cellX.current;
            const float curCellW = ba.cellW.current;
            const float curBadgeX = ba.x.current;
            Box *cellHover = nullptr;
            if (!ws.active) {
                const float bh = max(16.f, float(config.height) - 10);
                cellHover = box(*content, text);
                place(*cellHover, curCellX, 5, curCellW, bh);
                cellHover->setOpacity(0.f);
            }
            const float numHitW = icons > 0 ? (contentX - sx) + slot + 2.5f : w;
            buttonRect({Target::Workspace, ws.id}, sx, numHitW, false, sx, w);
            Box *activeBox = nullptr;
            if (ba.opacity.current > .01f || ba.opacity.to > .01f) {
                activeBox = box(*content, accentColor);
                place(*activeBox, curBadgeX, mid - 12, slot, 24);
                activeBox->setOpacity(ba.opacity.current);
                if (ws.active)
                    ba.pulse.mount(*content, badgeLook, 0.f, true);
            }
            const Color inactiveDigit = withAlpha(text, .64f);
            const Color activeDigit = readableTextColorForBackground(accentColor);
            const Color digit = blendColor(inactiveDigit, activeDigit, ba.opacity.current);
            auto badge = label(*content, to_string(ws.index), uiSize(12), digit, FontWeight::Bold);
            applyUiFont(badge);
            alignText(r, *badge, curBadgeX + slot / 2.f, mid, true);
            const float badgeHalfW = badge->width() * 0.5f;
            const float badgeY = badge->y();
            wsCells.push_back({ws.id, cellHover, activeBox, badge, curCellX, curCellW, curBadgeX, slot, badgeHalfW,
                               badgeY, ws.active, inactiveDigit, activeDigit, {}});
            bool focusedIconShown = false;
            const uint64_t wsRec = niri.workspaceRecency(ws.id);
            for (int k = 0; k < icons; ++k) {
                auto win = wins[k];
                const float ix = contentX + slot + 5.f + 25.f * k;
                const float winHitStart = k == 0 ? contentX + slot + 2.5f : ix - 2.5f;
                const float winHitEnd = k + 1 == icons ? sx + w : ix + 22.5f;
                buttonRect({Target::Window, win->id}, winHitStart, max(1.f, winHitEnd - winHitStart), false, sx, w);
                winToWs[win->id] = ws.id;
                winSpans.push_back({win->id, i, ix, ix + 20.f, niri.windowRecency(win->id), wsRec,
                                    win->id == activeWindow, win->id == ws.activeWindow});
                auto [it, inserted] = wsIcons.try_emplace(win->id);
                auto &st = it->second;
                st.seen = true;
                st.wsId = ws.id;
                st.appId = win->appId;
                st.iconPath = windowIconPath(*win);
                const bool isIconFocused = win->id == activeWindow;
                const bool isIconHovered = hoveredForLayout.kind == Target::Window && hoveredForLayout.id == win->id;
                const float targetOp = isIconFocused ? 1.f : (isIconHovered ? .92f : .72f);
                if (inserted || reduce) {
                    st.x.jump(ix);
                    if (inserted && !reduce && hadFocus) {
                        st.scale.jump(.65f);
                        st.scale.target(1.f);
                        st.opacity.jump(0.f);
                        st.opacity.target(targetOp);
                    } else {
                        st.scale.jump(1.f);
                        st.opacity.jump(targetOp);
                    }
                } else {
                    st.x.target(ix);
                    st.scale.target(1.f);
                    st.opacity.target(targetOp);
                }
                auto *holder = child<Node>(*content);
                place(*holder, st.x.current, mid - 10, 20, 20);
                holder->setTransformOrigin(10, 10);
                holder->setScale(st.scale.current);
                holder->setOpacity(st.opacity.current);
                holder->setHitTestVisible(false);
                Node *savedInner = content;
                content = holder;
                const float savedMid = mid;
                mid = 10;
                icon(r, win, 0, 20);
                mid = savedMid;
                content = savedInner;
                st.node = holder;
                st.parent = wsScrollInner;
                if (win->id == activeWindow) {
                    focusedIconShown = true;
                    underline = box(*content, accentColor);
                    marker.pulse.mount(*content, badgeLook, 0.f, true);
                    vector<uint64_t> curWsWins;
                    curWsWins.reserve(wins.size());
                    for (auto *w2 : wins)
                        curWsWins.push_back(w2->id);
                    ranges::sort(curWsWins);
                    const bool sameOwner = markerOwnerWinId == win->id;
                    const bool movedWs = sameOwner && markerOwnerWsId != ws.id;
                    const bool swappedSlot = sameOwner && markerOwnerWsId == ws.id && markerOwnerSlot != k &&
                                             curWsWins == markerOwnerWsWins;
                    const bool triggerTrail = !sameOwner || movedWs || swappedSlot;
                    if (triggerTrail) {
                        markerKey = markerSerial++;
                        if (markerSerial < 1)
                            markerSerial = 1;
                        markerUseDest = true;
                    }
                    markerOwnerWinId = win->id;
                    markerOwnerWsId = ws.id;
                    markerOwnerSlot = k;
                    markerOwnerWsWins = std::move(curWsWins);
                    markerTargetWinId = win->id;
                    markerTargetWsId = ws.id;
                    markerTargetRelX = ix - contentX;
                    const float targetX = markerUseDest ? (curBadgeX + markerTargetRelX - 3.f) : (st.x.current - 3.f);
                    marker.target(markerKey, targetX, reduce || !marker.placed);
                }
            }
            if (ws.active && !focusedIconShown) {
                underline = box(*content, accentColor);
                marker.pulse.mount(*content, badgeLook, 0.f, true);
                const bool sameEmptyWs = markerOwnerWinId == 0 && markerOwnerWsId == ws.id;
                if (!sameEmptyWs) {
                    markerKey = markerSerial++;
                    if (markerSerial < 1)
                        markerSerial = 1;
                    markerUseDest = true;
                }
                markerOwnerWinId = 0;
                markerOwnerWsId = ws.id;
                markerOwnerSlot = -1;
                markerOwnerWsWins.clear();
                markerTargetWinId = 0;
                markerTargetWsId = ws.id;
                markerTargetRelX = slot * 0.5f - 10.f;
                const float target = curBadgeX + markerTargetRelX;
                marker.target(markerKey, target - 3.f, reduce || !marker.placed);
            }
            sx += w + 6.f;
        }
        for (auto it = wsBadges.begin(); it != wsBadges.end();) {
            if (!it->second.seen)
                it = wsBadges.erase(it);
            else
                ++it;
        }
        // Move unseen icons to retiring ghosts so closed windows shrink/fade cleanly.
        for (auto it = wsIcons.begin(); it != wsIcons.end();) {
            if (!it->second.seen) {
                if (!reduce && !it->second.iconPath.empty()) {
                    WsIconState ghost = std::move(it->second);
                    if (auto bit = wsBadges.find(ghost.wsId); bit != wsBadges.end())
                        ghost.badgeOffsetX = ghost.x.current - bit->second.x.current;
                    ghost.scale.target(.55f);
                    ghost.opacity.target(0.f);
                    ghost.node = nullptr;
                    ghost.parent = wsScrollInner;
                    retiringWsIcons.push_back(std::move(ghost));
                }
                it = wsIcons.erase(it);
            } else {
                ++it;
            }
        }
        for (auto &g : retiringWsIcons) {
            auto *holder = child<Node>(*content);
            float gx = g.x.current;
            if (auto bit = wsBadges.find(g.wsId); bit != wsBadges.end())
                gx = bit->second.x.current + g.badgeOffsetX;
            place(*holder, gx, mid - 10, 20, 20);
            holder->setTransformOrigin(10, 10);
            holder->setScale(g.scale.current);
            holder->setOpacity(g.opacity.current);
            holder->setHitTestVisible(false);
            auto img = child<Image>(*holder);
            place(*img, 0, 0, 20, 20);
            img->setSourceFile(r, g.iconPath);
            g.node = holder;
            g.parent = wsScrollInner;
        }

        buildingWsViewport = savedInWs;
        content = savedContent;

        // Compute smart sliding-window scroll target prioritizing active workspace
        // and most recently focused window content.
        wsOverflow = wsStripW > wsAllocatedW + 0.5f;
        const float maxScrollX = max(0.f, wsStripW - wsAllocatedW);
        if (!wsOverflow) {
            wsActiveScrollTarget = 0.f;
            wsManualScrollDelta = 0.f;
            wsScrollTarget = 0.f;
        } else {
            const auto &aws = wsSpans[activeIdx];
            const float awsW = aws.cellR - aws.cellL;
            if (awsW <= wsAllocatedW) {
                float spanL = aws.cellL, spanR = aws.cellR;
                vector<const WinSpan *> others;
                for (const auto &wi : winSpans)
                    if (wi.wsIdx != activeIdx)
                        others.push_back(&wi);
                ranges::sort(others, [&](const WinSpan *a, const WinSpan *b) {
                    const int da = abs(a->wsIdx - activeIdx), db = abs(b->wsIdx - activeIdx);
                    if (a->recency != b->recency)
                        return a->recency > b->recency;
                    if (a->isWsActive != b->isWsActive)
                        return a->isWsActive > b->isWsActive;
                    if (a->wsRecency != b->wsRecency)
                        return a->wsRecency > b->wsRecency;
                    if (da != db)
                        return da < db;
                    return a->l < b->l;
                });
                for (const auto *wi : others) {
                    const float wsNextL = min(spanL, wsSpans[wi->wsIdx].cellL);
                    const float wsNextR = max(spanR, wsSpans[wi->wsIdx].cellR);
                    if (wsNextR - wsNextL <= wsAllocatedW) {
                        spanL = wsNextL;
                        spanR = wsNextR;
                        continue;
                    }
                    const float iconNextL = min(spanL, wi->l);
                    const float iconNextR = max(spanR, wi->r);
                    if (iconNextR - iconNextL <= wsAllocatedW) {
                        spanL = iconNextL;
                        spanR = iconNextR;
                    }
                }
                wsActiveScrollTarget = clamp((spanL + spanR - wsAllocatedW) * 0.5f, 0.f, maxScrollX);
            } else {
                vector<const WinSpan *> local;
                for (const auto &wi : winSpans)
                    if (wi.wsIdx == activeIdx)
                        local.push_back(&wi);
                if (!local.empty()) {
                    auto bestIt = ranges::max_element(local, [](const WinSpan *a, const WinSpan *b) {
                        if (a->isFocused != b->isFocused)
                            return a->isFocused < b->isFocused;
                        if (a->isWsActive != b->isWsActive)
                            return a->isWsActive < b->isWsActive;
                        if (a->recency != b->recency)
                            return a->recency < b->recency;
                        return a->l > b->l;
                    });
                    const WinSpan *anchor = *bestIt;
                    float spanL = max(aws.cellL, anchor->l - 4.f);
                    float spanR = min(aws.cellR, anchor->r + 4.f);
                    const float badgeL = max(aws.cellL, aws.badgeL - 4.f);
                    const float badgeR = min(aws.cellR, aws.badgeR + 2.f);
                    if (max(spanR, badgeR) - min(spanL, badgeL) <= wsAllocatedW) {
                        spanL = min(spanL, badgeL);
                        spanR = max(spanR, badgeR);
                    }
                    ranges::sort(local, [&](const WinSpan *a, const WinSpan *b) {
                        if (a->recency != b->recency)
                            return a->recency > b->recency;
                        return fabsf(a->l - anchor->l) < fabsf(b->l - anchor->l);
                    });
                    for (const auto *wi : local) {
                        const float nextL = min(spanL, max(aws.cellL, wi->l - 2.f));
                        const float nextR = max(spanR, min(aws.cellR, wi->r + 2.f));
                        if (nextR - nextL <= wsAllocatedW) {
                            spanL = nextL;
                            spanR = nextR;
                        }
                    }
                    wsActiveScrollTarget = clamp((spanL + spanR - wsAllocatedW) * 0.5f, aws.cellL,
                                                 max(aws.cellL, aws.cellR - wsAllocatedW));
                } else {
                    wsActiveScrollTarget = clamp(aws.cellL, 0.f, maxScrollX);
                }
            }
            if (curActiveId != wsLastActiveId || activeWindow != wsLastFocusedWinId)
                wsManualScrollDelta = 0.f;
            wsScrollTarget = clamp(wsActiveScrollTarget + wsManualScrollDelta, 0.f, maxScrollX);
        }
        const bool firstScroll = !wsScrollReady;
        wsLastActiveId = curActiveId;
        wsLastFocusedWinId = activeWindow;
        if (firstScroll || reduce) {
            wsScrollX.jump(wsScrollTarget);
            wsScrollReady = true;
        } else {
            wsScrollX.target(wsScrollTarget);
        }
        wsScrollInner->setPosition(-round(wsScrollX.current), 0.f);

        // Edge gradient fade + clickable chevrons (mirrors Workspaces.qml).
        const float cueW = wsAllocatedW < 96.f ? 12.f : 18.f;
        const float chevSz = wsAllocatedW < 96.f ? 10.f : 12.f;
        auto mountCue = [&](bool isLeft, Node *&cueNode, RectNode *&grad, Image *&chev) {
            cueNode = child<Node>(viewportNode);
            cueNode->setZIndex(20);
            cueNode->setHitTestVisible(false);
            place(*cueNode, isLeft ? 0.f : max(0.f, wsAllocatedW - cueW), 0.f, cueW, h);
            grad = child<RectNode>(*cueNode);
            grad->setHitTestVisible(false);
            place(*grad, 0.f, 0.f, cueW, h);
            RoundedRectStyle st{};
            st.fillMode = FillMode::LinearGradient;
            st.gradientDirection = GradientDirection::Horizontal;
            const Color cMid = withAlpha(fadeBg, fadeBg.a * 0.82f);
            const Color cClear = withAlpha(fadeBg, 0.f);
            st.gradientStops = isLeft ? array<GradientStop, 4>{{{0.f, fadeBg}, {0.55f, cMid}, {1.f, cClear}, {1.f, cClear}}}
                                      : array<GradientStop, 4>{{{0.f, cClear}, {0.45f, cMid}, {1.f, fadeBg}, {1.f, fadeBg}}};
            grad->setStyle(st);
            chev = svg(*cueNode, r, isLeft ? "chevron-left.svg" : "chevron-right.svg", chevSz, sub);
            chev->setPosition(round(isLeft ? 1.f : max(0.f, cueW - chevSz - 1.f)), round(mid - chevSz * 0.5f));
            const bool show = wsOverflow && (isLeft ? wsScrollX.current > 1.f : wsScrollX.current < maxScrollX - 1.f);
            if (firstScroll || reduce)
                (isLeft ? wsLeftCueT : wsRightCueT).jump(show ? 1.f : 0.f);
            else
                (isLeft ? wsLeftCueT : wsRightCueT).target(show ? 1.f : 0.f);
            cueNode->setOpacity((isLeft ? wsLeftCueT : wsRightCueT).current);
            cueNode->setVisible((isLeft ? wsLeftCueT : wsRightCueT).current > 0.01f);
        };
        mountCue(true, wsLeftCueNode, wsLeftCueGrad, wsLeftChevron);
        mountCue(false, wsRightCueNode, wsRightCueGrad, wsRightChevron);
        const float initVpX = wsSlotMotion ? wsSlotMotion->x.current : viewportNode.x();
        const float initVpW = wsSlotMotion ? max(1.f, wsSlotMotion->w.current) : wsAllocatedW;
        const float initScroll = wsScrollX.current;
        for (auto &h : hits) {
            if (!h.inWsViewport)
                continue;
            const float l = max(initVpX, initVpX + h.wsLocalX - initScroll);
            const float ri = min(initVpX + initVpW, initVpX + h.wsLocalX + h.wsLocalW - initScroll);
            h.x = l;
            h.width = max(0.f, ri - l);
        }
    }

    struct ActiveText {
        const Niri::Window *win = nullptr;
        const App *app = nullptr;
        string title, caption;
    };
    ActiveText activeText() const {
        ActiveText out;
        auto it = ranges::find(niri.windows, activeWindow, &Niri::Window::id);
        out.win = it == niri.windows.end() ? nullptr : &*it;
        out.app = out.win ? app(*out.win) : nullptr;
        if (out.win) {
            out.title = out.win->title;
            if (out.title.empty())
                out.title = out.app ? out.app->title : out.win->appId;
            string id = out.win->appId;
            if (id.empty())
                id = out.app ? out.app->title : "";
            auto dot = id.rfind('.');
            out.caption = dot == string::npos ? id : id.substr(dot + 1);
            if (out.caption.empty())
                out.caption = out.app ? out.app->title : id;
        } else {
            out.title = niri.connected ? config.activeDesktopLabel : "Afloat";
            out.caption = niri.connected ? "Niri" : "Native";
        }
        return out;
    }

    struct TrayView {
        bool drawer = false;
        vector<const Tray::Item *> pinned;
    };
    TrayView trayView() const {
        TrayView view;
        auto *tray = host.controls.tray.get();
        if (!tray)
            return view;
        size_t unpinned = 0;
        for (const auto &item : tray->items) {
            auto key = trayPinKey(item);
            const bool isPinned =
                !key.empty() && ranges::find(config.pinnedTrayKeys, key) != config.pinnedTrayKeys.end();
            if (isPinned)
                view.pinned.push_back(&item);
            else
                ++unpinned;
        }
        view.drawer = unpinned > 0;
        return view;
    }

    int brightnessPercent() const {
        const auto &b = host.controls.devices.brightness;
        return b.known && b.percent >= 0 ? b.percent : status.brightness;
    }
    int batteryPercent() const {
        const auto &b = host.controls.devices.battery;
        return b.known && b.ready ? b.percent : status.battery;
    }
    bool batteryCharging() const {
        const auto &b = host.controls.devices.battery;
        return b.known ? b.charging : status.charging;
    }
    bool batteryFull() const {
        const auto &b = host.controls.devices.battery;
        return b.known && b.full;
    }
    bool batteryPlugged() const {
        const auto &b = host.controls.devices.battery;
        return b.known && b.pluggedIn;
    }
    bool batteryLow() const {
        const auto &b = host.controls.devices.battery;
        if (b.known)
            return b.low || b.critical;
        const int p = batteryPercent();
        return p >= 0 && p <= 20 && !batteryCharging() && !batteryPlugged();
    }
    bool batteryCritical() const {
        const auto &b = host.controls.devices.battery;
        if (b.known)
            return b.critical;
        return batteryPercent() >= 0 && batteryPercent() <= 10;
    }
    int batteryTimeSec() const {
        const auto &b = host.controls.devices.battery;
        return b.known ? b.timeSec : 0;
    }
    string batteryPrimaryText() const {
        const auto &b = host.controls.devices.battery;
        const bool ready = b.known ? b.ready : batteryPercent() >= 0;
        return ready ? percent(batteryPercent()) : "--%";
    }
    string batterySecondaryText() const {
        const auto &b = host.controls.devices.battery;
        const bool ready = b.known ? b.ready : batteryPercent() >= 0;
        if (!ready)
            return "--";
        if (batteryCharging())
            return batteryTimeSec() > 0 ? "+" + durationCompact(batteryTimeSec()) : "CHG";
        if (batteryFull())
            return "FULL";
        if (batteryPlugged())
            return "AC";
        return batteryTimeSec() > 0 ? durationCompact(batteryTimeSec()) : "BAT";
    }
    string networkGlyph() const {
        const auto &n = host.controls.devices.network;
        if (n.known)
            return n.ethernetConnected ? "ethernet" : n.wifiConnected ? "wifi" : "wifi-off";
        return status.network;
    }
    struct NoticeSummary {
        int unread = 0;
        bool dnd = false;
        string app, text;
        bool readoutShown() const { return unread > 0 && (!app.empty() || !text.empty()); }
    };
    static string collapseSpaces(string_view raw) {
        string out;
        out.reserve(raw.size());
        bool ws = true;
        for (unsigned char c : raw) {
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                if (!ws) {
                    out.push_back(' ');
                    ws = true;
                }
            } else {
                out.push_back(char(c));
                ws = false;
            }
        }
        while (!out.empty() && out.back() == ' ')
            out.pop_back();
        return out;
    }
    NoticeSummary noticeSummary() const {
        NoticeSummary out;
        if (!host.controls.notices)
            return out;
        const auto &n = *host.controls.notices;
        out.dnd = (config.managed && !host.controls.remoteNotices) ? host.controls.remoteDnd : n.dnd;
        const Notices::Entry *newest = nullptr;
        for (const auto &entry : n.history) {
            if (!entry.unread)
                continue;
            ++out.unread;
            if (!newest || entry.timestamp >= newest->timestamp)
                newest = &entry;
        }
        if (config.managed && !host.controls.remoteNotices && host.controls.remoteUnread && out.unread == 0)
            out.unread = 1;
        if (newest) {
            out.app = collapseSpaces(newest->app);
            string s = collapseSpaces(newest->summary);
            string b = collapseSpaces(newest->body);
            if (!s.empty() && !b.empty() && fold(s) != fold(b))
                out.text = s + " · " + b;
            else
                out.text = !s.empty() ? s : b;
            // Match Notifications.qml: cap by UTF-8 characters (not bytes) so
            // multi-byte CJK text never leaves a dangling lead byte for Pango.
            size_t chars = 0, cut = out.text.size();
            for (size_t i = 0; i < out.text.size();) {
                if (chars == 119)
                    cut = i;
                unsigned char ch = static_cast<unsigned char>(out.text[i]);
                size_t len = (ch & 0x80) == 0 ? 1 : (ch & 0xE0) == 0xC0 ? 2 : (ch & 0xF0) == 0xE0 ? 3 : (ch & 0xF8) == 0xF0 ? 4 : 1;
                i += min(len, out.text.size() - i);
                ++chars;
            }
            if (chars > 120) {
                out.text.resize(cut);
                out.text += "…";
            }
        }
        return out;
    }
    struct BluetoothReadout {
        bool available = false;
        bool on = false;
        bool showText = false;
        int connectedCount = 0;
        int charge = -1;
        int signalPct = -1;
        float signalFrac = 0.f;
        string primaryText;
        string deviceLabel;
    };
    BluetoothReadout bluetoothReadout() const {
        BluetoothReadout out;
        const auto &c = host.controls;
        const auto &bt = c.devices.bluetooth;
        out.available = bt.known ? bt.available : c.bluetoothState > 0;
        out.on = bt.known ? (bt.available && bt.enabled) : c.bluetoothState == 2;
        if (bt.known) {
            const DeviceState::BtDevice *firstConn = nullptr;
            const DeviceState::BtDevice *batteryDev = nullptr;
            const DeviceState::BtDevice *rssiDev = nullptr;
            for (const auto &device : bt.devices) {
                if (!device.connected)
                    continue;
                ++out.connectedCount;
                if (!firstConn)
                    firstConn = &device;
                if (!batteryDev && device.battery >= 0)
                    batteryDev = &device;
                if (!rssiDev && device.rssi > -1000 && device.rssi < 0)
                    rssiDev = &device;
            }
            if (batteryDev)
                out.charge = batteryDev->battery;
            if (out.on) {
                if (rssiDev) {
                    out.signalFrac = clamp((float(rssiDev->rssi) + 100.f) / 60.f, 0.f, 1.f);
                    out.signalPct = clamp(int(lround(out.signalFrac * 100.f)), 0, 100);
                } else {
                    out.signalFrac = 1.f;
                }
            }
            const auto *labelDev = batteryDev ? batteryDev : firstConn;
            if (labelDev)
                out.deviceLabel = !labelDev->name.empty() ? labelDev->name
                                                          : (!labelDev->alias.empty() ? labelDev->alias : labelDev->address);
        } else {
            out.charge = out.on ? c.bluetoothCharge : -1;
            out.signalFrac = out.on ? clamp(c.bluetoothSignal / 100.f, 0.f, 1.f) : 0.f;
            if (out.on && c.bluetoothSignal >= 0)
                out.signalPct = clamp(c.bluetoothSignal, 0, 100);
        }
        if (out.charge >= 0)
            out.primaryText = percent(out.charge);
        else if (out.signalPct >= 0)
            out.primaryText = percent(out.signalPct);
        else if (out.connectedCount > 0)
            out.primaryText = to_string(out.connectedCount);
        out.showText = out.on && (!out.deviceLabel.empty() || out.charge >= 0);
        return out;
    }
    const BarSettings::InstanceStyle *slotStyle(string_view instanceKey) const {
        return config.instanceStyle(instanceKey);
    }
    bool showBrightnessText(string_view instanceKey = {}) const {
        const auto *st = slotStyle(instanceKey);
        const string &mode = st ? st->brightnessReadout : config.brightnessReadout;
        if (mode == "off")
            return false;
        if (mode == "transient")
            return brightnessReadoutUntil > 0 && micros() < brightnessReadoutUntil;
        return true;
    }
    string volumeSinkLabel() const {
        auto d = host.controls.sink();
        if (!d)
            return {};
        return !d->title.empty() ? d->title : d->name;
    }
    bool showVolumeText(string_view instanceKey = {}) const {
        const auto *st = slotStyle(instanceKey);
        const string &mode = st ? st->volumeReadout : config.volumeReadout;
        if (mode == "off" || volumeSinkLabel().empty())
            return false;
        if (mode == "transient")
            return volumeReadoutUntil > 0 && micros() < volumeReadoutUntil;
        return true;
    }
    float volumeReadoutWidth(Renderer &r) {
        auto d = host.controls.sink();
        const int pct = d ? max(0, min(100, d->volume)) : 0;
        const float percentW = measureText(r, percent(pct), mono11(), FontWeight::Bold, monoFamily().c_str());
        const auto sinkName = volumeSinkLabel();
        const float sinkW = measureText(r, sinkName, mono11(), kMonoSubtitleWeight, monoFamily().c_str());
        return max(percentW, min(sinkW, max(46.f, percentW)));
    }
    string brightnessDeviceLabel() const {
        const auto &b = host.controls.devices.brightness;
        if (!b.device.empty()) {
            auto slash = b.device.rfind('/');
            return slash == string::npos ? b.device : b.device.substr(slash + 1);
        }
        return {};
    }
    float rateColumnWidth(Renderer &r) {
        return ceil(6.f + 8.f + measureText(r, "0.00M", mono11(), kMonoSubtitleWeight, monoFamily().c_str()));
    }
    float batteryTextWidth(Renderer &r) {
        return max(measureText(r, batteryPrimaryText(), mono11(), FontWeight::Bold, monoFamily().c_str()),
                   measureText(r, batterySecondaryText(), mono11(), kMonoSubtitleWeight, monoFamily().c_str()));
    }
    float brightnessReadoutWidth(Renderer &r) {
        const float percentW = measureText(r, percent(brightnessPercent()), mono11(), FontWeight::Bold, monoFamily().c_str());
        const auto device = brightnessDeviceLabel();
        const float deviceW = measureText(r, device, mono11(), kMonoSubtitleWeight, monoFamily().c_str());
        return max(percentW, min(deviceW, max(46.f, percentW)));
    }
    float mediaTextWidth(Renderer &r) {
        const auto view = host.controls.mediaView();
        const bool lyric = !view.lyric.empty();
        string primary, secondary;
        if (lyric) {
            primary = view.lyric;
            secondary = !view.artist.empty() && !view.title.empty() ? view.artist + " - " + view.title
                                                                    : (!view.artist.empty() ? view.artist : view.identity);
        } else if (view.has) {
            primary = view.title.empty() ? view.identity : view.title;
            secondary = view.artist.empty() ? view.identity : view.artist;
        }
        auto *probePrimary = label(*content, primary, uiSize(12), text, FontWeight::Bold);
        applyUiFont(probePrimary);
        probePrimary->setMaxLines(1);
        probePrimary->measure(r);
        float w = probePrimary->width();
        auto owned = content->removeChild(probePrimary);
        if (!secondary.empty()) {
            w = max(w, measureText(r, secondary, uiSize(11), kSubtitleWeight, uiFamilyArg()));
        }
        return min(300.f, w);
    }
    bool hasMedia() const {
        return host.controls.mediaView().has;
    }

    float ideal(Renderer &r, const string &id, string_view instanceKey = {}) {
        const auto *st = slotStyle(instanceKey);
        const float h = float(config.height);
        if (id == "settings" || id == "screenshot")
            return 42;
        if (id == "bluetooth" && (config.managed || host.controls.devices.bluetooth.known)) {
            const auto bt = bluetoothReadout();
            if (!bt.showText)
                return 42;
            const float primaryW = bt.primaryText.empty()
                                       ? 0.f
                                       : measureText(r, bt.primaryText, mono11(), FontWeight::Bold, monoFamily().c_str());
            const float maxLineW = max(46.f, primaryW);
            const float secondW = bt.deviceLabel.empty()
                                      ? 0.f
                                      : min(maxLineW, measureText(r, bt.deviceLabel, mono11(), kMonoSubtitleWeight,
                                                                  monoFamily().c_str()));
            const float textW = max(primaryW, secondW);
            return max(42.f, 24 + 5 + 2.5f + (bt.charge >= 0 ? 5 + 2.5f : 0.f) + 5 + textW + 10);
        }
        if (id == "notifications") {
            const auto ns = noticeSummary();
            if (!ns.readoutShown())
                return 42;
            const string countStr = to_string(ns.unread);
            float primaryW = measureText(r, countStr, mono11(), FontWeight::Bold, monoFamily().c_str());
            if (!ns.app.empty()) {
                primaryW += measureText(r, " · ", mono11(), kMonoSubtitleWeight, monoFamily().c_str());
                primaryW += min(56.f, measureText(r, ns.app, mono11(), kMonoSubtitleWeight, monoFamily().c_str()));
            }
            const float maxLineW = max(56.f, primaryW);
            const float secondaryW =
                ns.text.empty() ? 0.f
                                : min(maxLineW, measureText(r, ns.text, mono11(), kMonoSubtitleWeight, monoFamily().c_str()));
            return max(42.f, 5.f + 24.f + 5.f + max(primaryW, secondaryW) + 10.f);
        }
        if (id == "media" && hasMedia()) {
            const float coverSize = max(26.f, h - 6 - 8);
            const float textW = mediaTextWidth(r);
            const int minW = st ? st->mediaMinWidth : config.mediaMinWidth;
            return max(float(minW), coverSize + 8 + 3 + 8 + textW + 20);
        }
        if (id == "volume") {
            if (showVolumeText(instanceKey))
                return max(42.f, 24 + 5 + 2.5f + 5 + volumeReadoutWidth(r) + 10);
            return 42;
        }
        if (id == "tray") {
            auto view = trayView();
            if (!view.drawer && view.pinned.empty())
                return 0;
            float w = view.drawer ? 42.f : 0.f;
            if (!view.pinned.empty())
                w += max(0.f, float(view.pinned.size()) * 44.f - 2.f);
            return w;
        }
        if (id == "workspaces")
            return workspaceWidth(r);
        if (id == "active-window") {
            auto at = activeText();
            const float titleW = measureText(r, at.title, uiSize(12), FontWeight::Bold, uiFamilyArg());
            const float captionW = measureText(r, at.caption, uiSize(11), kSubtitleWeight, uiFamilyArg());
            const float textW = max(titleW, captionW);
            const float content = (config.showActiveIcon ? 24.f + 8.f : 0.f) + textW;
            return min(content + 10.f, float(clamp(config.activeMaxWidth, 120, 480)));
        }
        if (id == "launcher")
            return 36;
        if (id == "divider")
            return 4;
        if (id == "clock") {
            clockTime = clockTime.empty() ? "--:--" : clockTime;
            date = date.empty() ? "----.--.--" : date;
            const float timeSize = clockTimeSize();
            const float dateSize = clockDateSize();
            float timeW = 0;
            if (config.clockRolling) {
                const float cellW = ceil(measureText(r, "8", timeSize, FontWeight::Bold, monoFamily().c_str()));
                const float sepW = measureText(r, ":", timeSize, FontWeight::Bold, monoFamily().c_str());
                timeW = 4 * cellW + sepW + (clockShowSeconds ? sepW + 2 * cellW : 0.f);
            } else {
                timeW = measureText(r, clockTime, timeSize, FontWeight::Bold, monoFamily().c_str());
            }
            float dateW = 0;
            if (config.showDate) {
                dateW = measureText(r, date, dateSize, kMonoSubtitleWeight, monoFamily().c_str());
                if (clockShowSeconds)
                    dateW += clockDialSize() + 4.f;
            }
            return max(timeW, dateW) + 10;
        }
        if (id == "brightness" && (brightnessPercent() >= 0 || host.controls.devices.brightness.known)) {
            float w = 42;
            if (showBrightnessText(instanceKey))
                w = max(42.f, 24 + 5 + 2.5f + 5 + brightnessReadoutWidth(r) + 10);
            return w;
        }
        if (id == "battery" && (batteryPercent() >= 0 || host.controls.devices.battery.known))
            return 24 + 7 + 3 + 7 + batteryTextWidth(r) + 10;
        if (id == "network" && ((st ? st->showTraffic : config.networkShowTraffic) || !networkGlyph().empty())) {
            if (st ? st->showTraffic : config.networkShowTraffic)
                return 24 + 8 + 3 + 8 + rateColumnWidth(r) + 10;
            return 42;
        }
        return 0;
    }

    void draw(Renderer &r, const Slot &slot, float x) {
        auto &id = slot.key;
        float w = slot.width;
        if (id == "clock")
            button({Target::Popup, 0, {Control::Calendar, id}}, x, w);
        else if (id == "brightness")
            button({Target::Popup, 0, {Control::Brightness, id}}, x, w);
        else if (id == "battery")
            button({Target::Popup, 0, {Control::Battery, id}}, x, w);
        else if (id == "network")
            button({Target::Popup, 0, {Control::Network, id}}, x, w);
        if (id == "settings") {
            button({Target::Popup, 0, {Control::Settings}}, x, w);
            auto gear = svg(*content, r, "settings.svg", 24, text);
            gear->setPosition(x + 9, mid - 12);
            gear->setOpacity(.85f);
        } else if (id == "screenshot") {
            button({Target::Popup, 0, {Control::Screenshot}}, x, w);
            auto shot = svg(*content, r, "screenshot.svg", 22, text);
            shot->setPosition(x + 10, mid - 11);
            shot->setOpacity(.88f);
        } else if (id == "bluetooth") {
            // Bluetooth.qml: adapter glyph, signal track, optional device battery + two-line readout with marquee.
            const auto bt = bluetoothReadout();
            const float primaryW = bt.primaryText.empty()
                                       ? 0.f
                                       : measureText(r, bt.primaryText, mono11(), FontWeight::Bold, monoFamily().c_str());
            const float maxLineW = max(46.f, primaryW);
            const float secondW = bt.deviceLabel.empty()
                                      ? 0.f
                                      : min(maxLineW, measureText(r, bt.deviceLabel, mono11(), kMonoSubtitleWeight,
                                                                  monoFamily().c_str()));
            const float textW = bt.showText ? max(primaryW, secondW) : 0.f;
            const float contentW = 24 + 5 + 2.5f + (bt.charge >= 0 ? 5 + 2.5f : 0.f) + (bt.showText ? 5 + textW : 0.f);
            const float left = x + (w - contentW) / 2;
            button({Target::Popup, 0, {Control::Bluetooth}}, x, w);
            auto icon = svg(*content, r, "../../bar/icons/bluetooth.svg", 24, text);
            icon->setPosition(left, mid - 12);
            icon->setOpacity(!bt.available ? .3f : (bt.on ? .92f : .42f));
            const float signalTrackX = left + 24 + 5;
            place(*box(*content, withAlpha(text, .16f), 1.25f), signalTrackX, mid - 10, 2.5f, 20);
            if (bt.signalFrac > 0)
                place(*box(*content, accentColor, 1.25f), signalTrackX, mid + 10 - 20 * bt.signalFrac, 2.5f,
                      20 * bt.signalFrac);
            float textX = signalTrackX + 2.5f + 5;
            if (bt.charge >= 0) {
                const float batteryTrackX = signalTrackX + 2.5f + 5;
                place(*box(*content, withAlpha(text, .16f), 1.25f), batteryTrackX, mid - 10, 2.5f, 20);
                const float fill = clamp(bt.charge / 100.f, 0.f, 1.f);
                if (fill > 0)
                    place(*box(*content, bt.charge <= 20 ? errorTone() : powerTone(), 1.25f), batteryTrackX,
                          mid + 10 - 20 * fill, 2.5f, 20 * fill);
                textX = batteryTrackX + 2.5f + 5;
            }
            if (bt.showText) {
                const Color primaryInk =
                    bt.charge >= 0 ? (bt.charge <= 20 ? errorTone() : powerTone()) : accentColor;
                Label *primary = nullptr;
                if (!bt.primaryText.empty()) {
                    primary = label(*content, bt.primaryText, mono11(), primaryInk, FontWeight::Bold);
                    primary->setFontFamily(monoFamily());
                }
                Label *secondary = nullptr;
                if (!bt.deviceLabel.empty()) {
                    secondary = mountMarquee("bt-device", bt.deviceLabel, textX, maxLineW, mono11(), sub,
                                             kMonoSubtitleWeight, false, true);
                    secondary->setFontFamily(monoFamily());
                }
                updates.emplace_back([=, this](Renderer &cr) {
                    if (primary)
                        primary->measure(cr);
                    if (secondary) {
                        secondary->measure(cr);
                        const float subH = ceil(secondary->height());
                        const float secondTop = secondLineBandTop(subH);
                        if (primary)
                            primary->setPosition(round(textX), round(secondTop - 1.f - primary->height()));
                        finalizeMarquee("bt-device", secondary, maxLineW, secondTop, cr);
                    } else if (primary) {
                        primary->setPosition(round(textX), round(mid - primary->height() / 2.f));
                    }
                });
            }
        } else if (id == "notifications") {
            const auto ns = noticeSummary();
            button({Target::Popup, 0, {Control::Center}}, x, w);
            const bool quiet = ns.dnd;
            const bool showDot = ns.unread > 0 && !quiet && !ns.readoutShown();
            const Color bellInk = quiet ? (config.managed || (host.controls.notices && host.controls.notices->connected) ? text : sub) : text;
            if (!ns.readoutShown()) {
                const float contentW = showDot ? 24 + 5 + 5.5f : 24;
                const float left = x + (w - contentW) / 2;
                auto bell = svg(*content, r, "bell.svg", 24, bellInk);
                bell->setPosition(left, mid - 12);
                bell->setOpacity(quiet ? .4f : .92f);
                if (showDot)
                    place(*box(*content, accentColor), left + 24 + 5, mid - 2.75f, 5.5f, 5.5f);
            } else {
                const float left = x + 5.f;
                auto bell = svg(*content, r, "bell.svg", 24, bellInk);
                bell->setPosition(left, mid - 12);
                bell->setOpacity(quiet ? .4f : .92f);
                const float textX = left + 24.f + 5.f;
                const string countStr = to_string(ns.unread);
                const Color countColor = quiet ? sub : accentColor;
                const Color appColor = quiet ? sub : text;
                auto countLbl = label(*content, countStr, mono11(), countColor, FontWeight::Bold);
                countLbl->setFontFamily(monoFamily());
                countLbl->setBaselineMode(LabelBaselineMode::TextFixedHeight);
                Label *sepLbl = nullptr;
                Label *appLbl = nullptr;
                if (!ns.app.empty()) {
                    sepLbl = label(*content, " · ", mono11(), appColor, kMonoSubtitleWeight);
                    sepLbl->setFontFamily(monoFamily());
                    sepLbl->setBaselineMode(LabelBaselineMode::TextFixedHeight);
                    appLbl = label(*content, ns.app, mono11(), appColor, kMonoSubtitleWeight);
                    appLbl->setFontFamily(monoFamily());
                    appLbl->setBaselineMode(LabelBaselineMode::TextFixedHeight);
                    appLbl->setMaxWidth(56.f);
                }
                const float maxLineW = max(56.f, x + w - 10.f - textX);
                Label *bodyLbl = nullptr;
                if (!ns.text.empty()) {
                    bodyLbl = mountMarquee("notice-latest", ns.text, textX, maxLineW, mono11(), sub,
                                           kMonoSubtitleWeight, false, true);
                    bodyLbl->setFontFamily(monoFamily());
                }
                updates.emplace_back([=, this](Renderer &cr) {
                    countLbl->measure(cr);
                    if (sepLbl)
                        sepLbl->measure(cr);
                    if (appLbl)
                        appLbl->measure(cr);
                    const float lineH = ceil(countLbl->height());
                    const float secondTop = secondLineBandTop(lineH);
                    const float top = secondTop - 1.f - lineH;
                    float cx = round(textX);
                    countLbl->setPosition(cx, round(top));
                    cx += countLbl->width();
                    if (sepLbl && appLbl) {
                        sepLbl->setPosition(round(cx), round(top));
                        cx += sepLbl->width();
                        appLbl->setPosition(round(cx), round(top));
                    }
                    if (bodyLbl)
                        finalizeMarquee("notice-latest", bodyLbl, maxLineW, secondTop, cr);
                });
            }
        } else if (id == "media") {
            const auto view = host.controls.mediaView();
            if (!view.has)
                return;
            const bool playing = view.playing;
            const string &art = view.art;
            const string &title = view.title;
            const string &identity = view.identity;
            const bool lyric = !view.lyric.empty();
            const string &artist = view.artist;
            button({Target::Popup, 0, {Control::Music}}, x, w);
            const float coverSize = max(26.f, float(config.height) - 6 - 8);
            const float coverX = x + 8, coverY = mid - coverSize / 2;
            const float progressX = coverX + coverSize + 8;
            const float textX = progressX + 3 + 8;
            const float textW = max(1.f, x + w - 12 - textX);
            mediaBandOffsetX = textX - x;
            mediaBandRightPad = 12.f;
            const bool slotSpectrum = slotStyle(slot.instanceKey) ? slotStyle(slot.instanceKey)->showAudioSpectrum
                                                                : config.showAudioSpectrum;
            if (host.controls.spectrum && slotSpectrum && !host.controls.suppressSpectrum) {
                spectrumView.mount(*content);
                if (auto *band = spectrumView.rootNode()) {
                    float slotW = w;
                    for (const auto *sm : activeMotions)
                        if (sm && sm->key == "media") {
                            slotW = sm->w.current;
                            break;
                        }
                    const float liveBandW = max(1.f, slotW - mediaBandOffsetX - mediaBandRightPad);
                    place(*band, textX, 3, liveBandW, max(0.f, float(config.height) - 6));
                }
            }
            if (!mediaCoverFade.initialized) {
                mediaCoverFade.initialized = true;
                mediaCoverFade.current = art;
                mediaCoverFade.outgoing.clear();
                mediaCoverFade.outPlaceholder = false;
                mediaCoverFade.waitingReady = false;
                mediaCoverFade.t.jump(1.f);
                mediaCoverFade.active = false;
            } else if (mediaCoverFade.current != art) {
                if (!reduce) {
                    const bool hadCover = !mediaCoverFade.current.empty();
                    const bool hasNewCover = !art.empty();
                    mediaCoverFade.outgoing = hadCover ? mediaCoverFade.current : string{};
                    mediaCoverFade.outPlaceholder = !hadCover;
                    mediaCoverFade.waitingReady = hasNewCover;
                    mediaCoverFade.t.jump(0.f);
                    if (!hasNewCover)
                        mediaCoverFade.t.target(1.f);
                    mediaCoverFade.active = hadCover || hasNewCover;
                } else {
                    mediaCoverFade.outgoing.clear();
                    mediaCoverFade.outPlaceholder = false;
                    mediaCoverFade.waitingReady = false;
                    mediaCoverFade.t.jump(1.f);
                    mediaCoverFade.active = false;
                }
                mediaCoverFade.current = art;
            }
            const bool needMusicGlyph =
                art.empty() || (mediaCoverFade.active && (mediaCoverFade.outPlaceholder || mediaCoverFade.waitingReady));
            if (needMusicGlyph) {
                auto music = svg(*content, r, "music.svg", 24, text);
                music->setPosition(coverX + (coverSize - 24) / 2, mid - 12);
                const float baseOp = playing ? .95f : .5f;
                mediaCoverFade.placeholderBaseOp = baseOp;
                if (mediaCoverFade.active) {
                    music->setOpacity(art.empty() ? baseOp * mediaCoverFade.t.current
                                                  : baseOp * (1.f - mediaCoverFade.t.current));
                    mediaCoverFade.placeholder = music;
                } else {
                    music->setOpacity(baseOp);
                }
            }
            if (mediaCoverFade.active && !mediaCoverFade.outgoing.empty()) {
                auto prevCover = child<Image>(*content);
                place(*prevCover, coverX, coverY, coverSize, coverSize);
                prevCover->setFit(ImageFit::Cover);
                prevCover->setRadius(4.f);
                prevCover->setSourceFile(r, mediaCoverFade.outgoing);
                prevCover->setOpacity(1.f - mediaCoverFade.t.current);
                mediaCoverFade.outImg = prevCover;
            }
            if (!art.empty()) {
                auto cover = child<Image>(*content);
                place(*cover, coverX, coverY, coverSize, coverSize);
                cover->setFit(ImageFit::Cover);
                cover->setRadius(4.f);
                cover->setAsyncReadyCallback([this]() { bar.requestUpdate(); });
                cover->setSourceFile(r, art);
                if (mediaCoverFade.active) {
                    cover->setOpacity(mediaCoverFade.waitingReady ? 0.f : mediaCoverFade.t.current);
                    mediaCoverFade.inImg = cover;
                }
            }
            const float trackH = coverSize;
            const float trackTop = mid - trackH * .5f;
            progressTrack = box(*content, withAlpha(text, .14f), 1.5f);
            place(*progressTrack, progressX, trackTop, 3, trackH);
            progressTrack->setHitTestVisible(false);
            progressBeatWash = box(*content, text, 1.5f);
            progressBeatWash->setHitTestVisible(false);
            place(*progressBeatWash, progressX, trackTop, 3, trackH);
            progressBeatWash->setVisible(false);
            progressGlow = child<RectNode>(*content);
            progressGlow->setHitTestVisible(false);
            progressGlow->setVisible(false);
            progressFill = box(*content, accentColor, 1.5f);
            progressFill->setHitTestVisible(false);
            place(*progressFill, progressX, trackTop + trackH, 3, 0);
            progressFill->setVisible(false);
            progressTick = box(*content, text, 1.5f);
            progressTick->setHitTestVisible(false);
            place(*progressTick, progressX, trackTop + trackH, 3, 0);
            progressTick->setVisible(false);
            string primaryText = lyric ? view.lyric : (title.empty() ? identity : title);
            string secondaryText = lyric
                                       ? (!artist.empty() && !title.empty() ? artist + " - " + title
                                                                            : (!artist.empty() ? artist : identity))
                                       : (artist.empty() ? identity : artist);
            auto primary = mountMarquee("media-primary", primaryText, textX, textW, uiSize(12), text,
                                        FontWeight::Bold, true, false);
            Label *secondary = nullptr;
            if (!secondaryText.empty()) {
                secondary = mountMarquee("media-secondary", secondaryText, textX, textW, uiSize(11), sub,
                                         kSubtitleWeight, true, true);
            }
            updates.emplace_back([=, this](Renderer &cr) {
                primary->measure(cr);
                if (secondary)
                    secondary->measure(cr);
                if (secondary && !secondaryText.empty()) {
                    const float subH = ceil(secondary->height());
                    const float secondTop = secondLineBandTop(subH);
                    finalizeMarquee("media-primary", primary, textW, secondTop - 1.f - primary->height(), cr);
                    finalizeMarquee("media-secondary", secondary, textW, secondTop, cr);
                } else {
                    finalizeMarquee("media-primary", primary, textW, mid - primary->height() / 2, cr);
                    if (secondary)
                        secondary->setVisible(false);
                }
            });
        } else if (id == "volume") {
            auto d = host.controls.sink();
            const bool showText = showVolumeText(slot.instanceKey);
            const float readoutW = showText ? volumeReadoutWidth(r) : 0.f;
            const float contentW = 24 + 5 + 2.5f + (showText ? 5 + readoutW : 0.f);
            const float left = x + (w - contentW) / 2;
            button({Target::Popup, 0, {Control::Volume}}, x, w);
            svg(*content, r, d && !d->muted ? "../../bar/icons/volume.svg" : "../../bar/icons/volume-muted.svg", 24,
                d ? text : sub)
                ->setPosition(left, mid - 12);
            const float trackX = left + 24 + 5;
            place(*box(*content, withAlpha(text, .16f), 1.25f), trackX, mid - 10, 2.5f, 20);
            float level = d && !d->muted ? 20 * unit(d->volume / 100.f) : 0;
            if (level > 0)
                place(*box(*content, accentColor, 1.25f), trackX, mid + 10 - level, 2.5f, level);
            if (showText && d) {
                const float textX = trackX + 2.5f + 5;
                const int pct = max(0, min(100, d->volume));
                const float maxLineW =
                    max(46.f, measureText(r, percent(pct), mono11(), FontWeight::Bold, monoFamily().c_str()));
                auto primary = label(*content, percent(pct), mono11(), d->muted ? sub : text, FontWeight::Bold);
                primary->setFontFamily(monoFamily());
                const auto sinkName = volumeSinkLabel();
                Label *secondary = nullptr;
                if (!sinkName.empty()) {
                    secondary = mountMarquee("volume-sink", sinkName, textX, maxLineW, mono11(), sub,
                                             kMonoSubtitleWeight, false, true);
                    secondary->setFontFamily(monoFamily());
                }
                updates.emplace_back([=, this](Renderer &cr) {
                    primary->measure(cr);
                    if (secondary) {
                        secondary->measure(cr);
                        const float subH = ceil(secondary->height());
                        const float secondTop = secondLineBandTop(subH);
                        primary->setPosition(round(textX), round(secondTop - 1.f - primary->height()));
                        finalizeMarquee("volume-sink", secondary, maxLineW, secondTop, cr);
                    } else {
                        primary->setPosition(round(textX), round(mid - primary->height() / 2));
                    }
                });
            }
        } else if (id == "tray") {
            auto view = trayView();
            const bool showDrawer = slot.trayShowDrawer || view.drawer || slot.trayShownPinned < int(view.pinned.size());
            const int maxPinned = slot.trayTotalPinned > 0 ? clamp(slot.trayShownPinned, 0, int(view.pinned.size()))
                                                           : int(view.pinned.size());
            const float limit = x + w + 0.5f;
            float cx = x;
            if (showDrawer && w > 0.f) {
                const float dw = min(42.f, max(0.f, w));
                button({Target::Popup, 0, {Control::Drawer}}, cx, dw);
                auto chevron = svg(*content, r, config.bottom ? "chevron-up.svg" : "chevron-down.svg", 24, text);
                chevron->setPosition(round(cx + (dw - 24.f) / 2.f), mid - 12);
                chevron->setOpacity(.85f);
                cx += dw;
            }
            for (int pi = 0; pi < maxPinned; ++pi) {
                auto *item = view.pinned[pi];
                if (cx + 42.f > limit)
                    break;
                button({Target::Popup, 0, {Control::Item, item->key}}, cx, 42);
                auto image = child<Image>(*content);
                image->setFit(ImageFit::Contain);
                place(*image, cx + 9, mid - 12, 24, 24);
                if (!item->rgba.empty()) {
                    image->setSourceRaw(r, item->rgba.data(), item->rgba.size(), item->width, item->height,
                                        item->width * 4, PixmapFormat::RGBA);
                } else {
                    const string path = !item->resolvedIcon.empty() ? item->resolvedIcon : index.iconPath(item->iconName);
                    if (path.empty() || path.contains("-symbolic."))
                        image->setForegroundTint(fixedColorSpec(text));
                    image->setAsyncReadyCallback([this]() { bar.requestUpdate(); });
                    image->setSourceFile(r, path.empty() ? iconRoot() + "/apps.svg" : path, {.targetSize = 24});
                    updates.emplace_back([image, tint = text](Renderer &cr) {
                        if (image->loadState() == ImageLoadState::Failed &&
                            image->sourcePath() != iconRoot() + "/apps.svg") {
                            image->setForegroundTint(fixedColorSpec(tint));
                            image->setSourceFile(cr, iconRoot() + "/apps.svg", {.targetSize = 24});
                        }
                    });
                }
                cx += 44;
            }
        } else if (id == "workspaces") {
            // Workspaces mount via drawSpaces() inside their viewport node in layout().
        } else if (id == "launcher") {
            button({Target::Launcher}, x, w);
            auto search = svg(*content, r, "search.svg", 24, text);
            search->setPosition(x + 6, mid - 12);
            search->setOpacity(.85f);
        } else if (id == "divider") {
            const auto src = dividerSwatchSource(slot.dividerColor);
            const auto look = host.controls.hostLook.value_or(
                lazer::fallbackLook(light, config.flashGlow && !host.controls.suppressEffects));
            Color color = lazer::dividerSwatchColor(src, look, sub);
            if (color.a <= 0.f)
                color = text;
            color.a = clamp(slot.dividerAlpha, 0.05f, 1.0f);
            place(*box(*content, color, .75f), x + (w - 1.5f) / 2, mid - 11, 1.5f, 22);
        } else if (id == "active-window") {
            auto at = activeText();
            if (config.showActiveIcon)
                icon(r, at.win, x + 5, 24, &activeIconFade);
            const float textX = x + (config.showActiveIcon ? 5 + 24 + 8 : 5);
            const float textW = max(1.f, x + w - 5 - textX);
            const string titleValue = at.title.empty() ? at.caption : at.title;
            auto titleLabel = mountMarquee("active-title", titleValue, textX, textW, uiSize(12), text,
                                           FontWeight::Bold, true, false);
            auto captionLabel = mountMarquee("active-caption", at.caption, textX, textW, uiSize(11), sub,
                                             kSubtitleWeight, true, true);
            updates.emplace_back([=, this](Renderer &cr) {
                titleLabel->measure(cr);
                captionLabel->measure(cr);
                const float subH = ceil(captionLabel->height());
                const float secondTop = secondLineBandTop(subH);
                finalizeMarquee("active-title", titleLabel, textW, secondTop - 1.f - titleLabel->height(), cr);
                finalizeMarquee("active-caption", captionLabel, textW, secondTop, cr);
            });
        } else if (id == "clock") {
            const string family = monoFamily();
            const float timeSize = clockTimeSize();
            const float dateSize = clockDateSize();
            const float dialSize = clockDialSize();
            const float widgetH = max(1.f, float(bar.barHeight()) - 6.f);
            const float right = x + w - 5.f;
            if (config.clockRolling) {
                const float cellW = ceil(measureText(r, "8", timeSize, FontWeight::Bold, family.c_str()));
                const float sepW = measureText(r, ":", timeSize, FontWeight::Bold, family.c_str());
                const float cellH = round(timeSize * 1.35f);
                const bool showSec = clockShowSeconds;
                Label *dateLabel = nullptr;
                float dateW = 0, dateH = 0, dateRowH = 0;
                if (config.showDate) {
                    dateLabel = label(*content, date, dateSize, sub, kMonoSubtitleWeight);
                    clockDateLabel = dateLabel;
                    dateLabel->setFontFamily(family);
                    applySubtitleStyle(dateLabel);
                    dateLabel->setMaxWidth(max(1.f, right - (x + 5.f)));
                    dateLabel->measure(r);
                    dateW = dateLabel->width();
                    dateH = dateLabel->height();
                    // Quick dateRow height: max(ceil(FontMetrics.height), dateLabel height).
                    dateRowH = max(ceil(dateH), dateH);
                }
                const float timeRowTop =
                    dateLabel ? 3.f + (widgetH - cellH - dateRowH) / 2.f : 3.f + (widgetH - cellH) / 2.f;
                const float dateRowTop =
                    dateLabel ? 3.f + (widgetH - (2.f * dateRowH + 1.f)) / 2.f + dateRowH + 1.f : 3.f;
                const float clipH = dateLabel ? min(cellH, max(12.f, floor(dateRowTop - timeRowTop))) : cellH;
                const float rowW = 4.f * cellW + sepW + (showSec ? sepW + 2.f * cellW : 0.f);
                const float rowX = round(right - rowW);
                float cellX[6];
                cellX[0] = rowX;
                cellX[1] = rowX + cellW;
                cellX[2] = rowX + 2.f * cellW + sepW;
                cellX[3] = cellX[2] + cellW;
                cellX[4] = cellX[3] + cellW + sepW;
                cellX[5] = cellX[4] + cellW;
                const int count = showSec ? 6 : 4;
                const Color mutedColor = clockMuted();
                clockLastText = text;
                clockLastMuted = mutedColor;
                clockDigits.clear();
                clockDigits.reserve(count);
                for (int i = 0; i < count; ++i) {
                    const auto &a = clockAnim[i];
                    ClockDigit d;
                    d.colorTarget = a.target;
                    d.applied = a.display;
                    d.cellW = cellW;
                    d.cellH = clipH;
                    d.clip = child<Node>(*content);
                    place(*d.clip, cellX[i], timeRowTop, cellW, clipH);
                    d.clip->setClipChildren(true);
                    d.clip->setHitTestVisible(false);
                    for (int k = 0; k < 10; ++k) {
                        auto *strip =
                            label(*d.clip, to_string(k), timeSize, k == a.target ? text : mutedColor, FontWeight::Bold);
                        strip->setFontFamily(family);
                        strip->measure(r);
                        d.strips[k] = strip;
                        d.stripW[k] = strip->width();
                    }
                    d.labelH = d.strips[0]->height();
                    const float phase = clock_easter::mod10(a.display);
                    for (int k = 0; k < 10; ++k) {
                        const float diff = clock_easter::wrapDiff(k, phase);
                        d.strips[k]->setPosition(round((cellW - d.stripW[k]) / 2.f),
                                                 (clipH - d.labelH) / 2.f + diff * clipH);
                    }
                    clockDigits.push_back(std::move(d));
                }
                auto addColon = [&](float colonX) {
                    auto *colon = label(*content, ":", timeSize, text, FontWeight::Bold);
                    colon->setFontFamily(family);
                    colon->measure(r);
                    colon->setPosition(round(colonX + (sepW - colon->width()) / 2.f),
                                       round(timeRowTop + (clipH - colon->height()) / 2.f));
                };
                addColon(cellX[1] + cellW);
                if (showSec)
                    addColon(cellX[3] + cellW);
                if (dateLabel) {
                    const float dialSlotW = showSec ? dialSize + 4.f : 0.f;
                    const float dateRowW = dateW + dialSlotW;
                    const float dateRowX = round(right - dateRowW);
                    if (showSec)
                        buildClockDial(dateRowX, dateRowTop + (dateRowH - dialSize) / 2.f, dialSize);
                    dateLabel->setPosition(round(right - dateLabel->width()),
                                           round(dateRowTop + (dateRowH - dateH) / 2.f));
                }
            } else {
                // Static fallback for exotic Qt formats (Quick timeLabel path).
                auto top = label(*content, "", timeSize, text, FontWeight::Bold);
                top->setFontFamily(family);
                top->setMaxWidth(w);
                Label *bottom = nullptr;
                float dateRowH = 0, dateRowTop = 0;
                if (config.showDate) {
                    bottom = label(*content, "", dateSize, sub, kMonoSubtitleWeight);
                    bottom->setFontFamily(family);
                    applySubtitleStyle(bottom);
                    bottom->setMaxWidth(w);
                    auto probe = label(*content, date, dateSize, sub, kMonoSubtitleWeight);
                    probe->setFontFamily(family);
                    probe->measure(r);
                    const float probeH = probe->height();
                    content->removeChild(probe);
                    dateRowH = max(ceil(probeH), probeH);
                    dateRowTop = 3.f + (widgetH - (2.f * dateRowH + 1.f)) / 2.f + dateRowH + 1.f;
                    if (clockShowSeconds) {
                        const float dateW = measureText(r, date, dateSize, kMonoSubtitleWeight, family.c_str());
                        buildClockDial(round(right - dateW - (dialSize + 4.f)),
                                       dateRowTop + (dateRowH - dialSize) / 2.f, dialSize);
                    }
                }
                updates.emplace_back([=, this](Renderer &cr) {
                    const float cellH = round(timeSize * 1.35f);
                    top->setText(clockTime);
                    top->measure(cr);
                    const float widgetNow = max(1.f, float(bar.barHeight()) - 6.f);
                    const float timeRowTop =
                        bottom ? 3.f + (widgetNow - max(cellH, top->height()) - dateRowH) / 2.f
                               : 3.f + (widgetNow - max(cellH, top->height())) / 2.f;
                    top->setPosition(round(right - top->width()),
                                     round(timeRowTop + (cellH - top->height()) / 2.f));
                    if (bottom) {
                        bottom->setText(date);
                        bottom->measure(cr);
                        const float labelH = bottom->height();
                        bottom->setPosition(round(right - bottom->width()),
                                            round(dateRowTop + (dateRowH - labelH) / 2.f));
                    }
                });
            }
        } else if (id == "network") {
            const auto &net = host.controls.devices.network;
            const auto glyphName = networkGlyph();
            const bool eth = net.known ? net.ethernetConnected : glyphName == "ethernet";
            const bool wifiConnected = net.known ? net.wifiConnected : glyphName == "wifi";
            const bool wifiEnabled = net.known ? net.wifiEnabled : true;
            const bool connecting = net.known && net.connecting;
            const bool linkUp = eth || wifiConnected;
            const float signal = net.known ? float(net.signal) : (linkUp ? 100.f : 0.f);
            const float fillFraction = eth ? 1.f : (connecting ? 1.f : wifiConnected ? clamp(signal / 100.f, 0.f, 1.f) : 0.f);
            const string iconFile = eth ? "../../bar/icons/network-wired.svg" : "../../bar/icons/wifi.svg";
            const float iconOpacity = (!wifiEnabled && !eth) ? .35f : (linkUp ? .92f : .6f);
            const bool showTraffic = slotStyle(slot.instanceKey) ? slotStyle(slot.instanceKey)->showTraffic
                                                                 : config.networkShowTraffic;
            if (showTraffic) {
                const float left = x + 5;
                const float trackX = left + 24 + 8;
                const float colX = trackX + 3 + 8;
                const float colW = rateColumnWidth(r);
                auto netIcon = svg(*content, r, iconFile, 24, text);
                netIcon->setPosition(left, mid - 12);
                netIcon->setOpacity(iconOpacity);
                place(*box(*content, withAlpha(text, .16f), 1.5f), trackX, mid - 12, 3, 24);
                if (fillFraction > 0)
                    place(*box(*content, connecting && !eth ? clockMuted() : accentColor, 1.5f), trackX,
                          mid + 12 - 24 * fillFraction, 3, 24 * fillFraction);
                const double upSpeed = linkUp ? status.txRate : 0;
                const double downSpeed = linkUp ? status.rxRate : 0;
                auto drawRate = [&](bool up, double speed, float rowCenter) {
                    const string textValue = speedText(speed);
                    const Color arrowColor = speed <= 0 ? clockMuted()
                                             : speed < 1e6 ? sub
                                             : speed < 1e7 ? accentColor
                                                           : errorTone();
                    const Color ink = speed > 0 ? sub : clockMuted();
                    // Quick's inline SVG: polygon spanning 80% width (6.4px) and
                    // 61% height (4.9px) inside the 8px slot, aspect-fitted.
                    const int px = 8;
                    const float halfBase = 3.2f, topPad = 1.55f, triH = 4.9f;
                    vector<uint8_t> rgba(size_t(px) * size_t(px) * 4, 0);
                    for (int py = 0; py < px; ++py) {
                        for (int pxi = 0; pxi < px; ++pxi) {
                            int hits = 0;
                            for (int sy = 0; sy < 4; ++sy) {
                                const float y = py + (sy + .5f) * .25f;
                                const float t = (y - topPad) / triH;
                                for (int sx = 0; sx < 4; ++sx) {
                                    const float x = pxi + (sx + .5f) * .25f;
                                    const float dx = fabsf(x - 4.f);
                                    const float limit = std::clamp(up ? t : (1.f - t), 0.f, 1.f);
                                    if (t >= 0.f && t <= 1.f && dx <= halfBase * limit)
                                        ++hits;
                                }
                            }
                            const size_t idx = (size_t(py) * px + pxi) * 4;
                            rgba[idx] = uint8_t(lround(arrowColor.r * 255));
                            rgba[idx + 1] = uint8_t(lround(arrowColor.g * 255));
                            rgba[idx + 2] = uint8_t(lround(arrowColor.b * 255));
                            rgba[idx + 3] = uint8_t((hits * 255 * arrowColor.a + 8) / 16);
                        }
                    }
                    auto arrow = child<Image>(*content);
                    place(*arrow, round(colX), round(rowCenter - px / 2.f), px, px);
                    arrow->setSourceRaw(r, rgba.data(), rgba.size(), px, px, px * 4, PixmapFormat::RGBA);
                    auto value = label(*content, textValue, mono11(), ink, kMonoSubtitleWeight);
                    value->setFontFamily(monoFamily());
                    applySubtitleStyle(value);
                    value->measure(r);
                    value->setPosition(round(colX + colW - value->width()), round(rowCenter - value->height() / 2));
                };
                // Both rate rows sit on the shared two-line band, centred in the widget height.
                float rowH = 0;
                if (auto *probe = label(*content, "Ag", mono11(), sub, kMonoSubtitleWeight)) {
                    probe->setFontFamily(monoFamily());
                    probe->measure(r);
                    rowH = probe->height();
                    auto owned = content->removeChild(probe);
                }
                rowH = max(8.f, rowH);
                const float blockTop = 3 + (max(1.f, float(config.height)) - 6 - (2 * rowH + 1)) / 2;
                const float upCenter = blockTop + rowH / 2;
                const float downCenter = blockTop + rowH + 1 + rowH / 2;
                drawRate(true, upSpeed, upCenter);
                drawRate(false, downSpeed, downCenter);
            } else {
                const float centerX = x + w / 2;
                auto netIcon = svg(*content, r, iconFile, 24, text);
                netIcon->setPosition(centerX - 12, mid - 12);
                netIcon->setOpacity(iconOpacity);
                const float trackW = max(1.f, float(config.height) - 6 - 16);
                place(*box(*content, withAlpha(text, .14f), 1.5f), centerX - trackW / 2, mid + 15, trackW, 3);
                if (fillFraction > 0)
                    place(*box(*content, connecting && !eth ? clockMuted() : accentColor, 1.5f), centerX - trackW / 2,
                          mid + 15, trackW * fillFraction, 3);
            }
        } else if (id == "brightness") {
            const bool showText = showBrightnessText(slot.instanceKey);
            const float readoutW = showText ? brightnessReadoutWidth(r) : 0.f;
            const float contentW = 24 + 5 + 2.5f + (showText ? 5 + readoutW : 0.f);
            const float left = x + (w - contentW) / 2;
            auto sunIcon = svg(*content, r, "../../bar/icons/brightness.svg", 24, text);
            sunIcon->setPosition(left, mid - 12);
            sunIcon->setOpacity(.92f);
            const float trackX = left + 24 + 5;
            place(*box(*content, withAlpha(text, .16f), 1.25f), trackX, mid - 10, 2.5f, 20);
            const float level = 20 * unit(max(0, brightnessPercent()) / 100.f);
            if (level > 0)
                place(*box(*content, secondaryTone(), 1.25f), trackX, mid + 10 - level, 2.5f, level);
            if (showText) {
                const float textX = trackX + 2.5f + 5;
                auto primary = label(*content, percent(brightnessPercent()), mono11(), text, FontWeight::Bold);
                primary->setFontFamily(monoFamily());
                const auto device = brightnessDeviceLabel();
                auto secondary = label(*content, device, mono11(), sub, kMonoSubtitleWeight);
                secondary->setFontFamily(monoFamily());
                applySubtitleStyle(secondary);
                secondary->setMaxWidth(max(46.f, measureText(r, percent(brightnessPercent()), mono11(), FontWeight::Bold,
                                                              monoFamily().c_str())));
                updates.emplace_back([=, this](Renderer &cr) {
                    primary->measure(cr);
                    if (device.empty()) {
                        primary->setPosition(round(textX), round(mid - primary->height() / 2));
                        secondary->setVisible(false);
                    } else {
                        secondary->measure(cr);
                        const float subH = ceil(secondary->height());
                        const float secondTop = secondLineBandTop(subH);
                        primary->setPosition(round(textX), round(secondTop - 1.f - primary->height()));
                        secondary->setPosition(round(textX), round(secondTop));
                    }
                });
            }
        } else if (id == "battery") {
            const auto &bat = host.controls.devices.battery;
            const bool ready = bat.known ? bat.ready : batteryPercent() >= 0;
            const int pct = batteryPercent();
            const bool charging = batteryCharging();
            const bool plugged = batteryPlugged();
            const bool low = batteryLow();
            const bool critical = batteryCritical();
            const int bucket = !ready || pct < 0 ? 0 : (pct < 12.5 ? 0 : pct < 37.5 ? 25 : pct < 62.5 ? 50 : pct < 87.5 ? 75 : 100);
            const string iconFile = "../../bar/icons/battery-" + to_string(bucket) + ".svg";
            const string primaryText = batteryPrimaryText();
            const string secondaryText = batterySecondaryText();
            const float primaryW = measureText(r, primaryText, mono11(), FontWeight::Bold, monoFamily().c_str());
            const float secondW = measureText(r, secondaryText, mono11(), kMonoSubtitleWeight, monoFamily().c_str());
            const float textW = max(primaryW, secondW);
            const float contentW = 24 + 7 + 3 + 7 + textW;
            const float left = x + (w - contentW) / 2;
            auto batteryIcon = svg(*content, r, iconFile, 24, text);
            batteryIcon->setPosition(left, mid - 12);
            batteryIcon->setOpacity(ready ? .92f : .35f);
            const float trackX = left + 24 + 7;
            place(*box(*content, withAlpha(text, .16f), 1.5f), trackX, mid - 12, 3, 24);
            const float fill = ready ? clamp(pct / 100.f, 0.f, 1.f) : 0.f;
            const Color stateColor = (charging || plugged) ? powerTone() : ((low || critical) ? errorTone() : accentColor);
            if (fill > 0)
                place(*box(*content, stateColor, 1.5f), trackX, mid + 12 - 24 * fill, 3, 24 * fill);
            const float textX = trackX + 3 + 7;
            const Color primaryColor = (charging || plugged) ? powerTone() : ((low || critical) ? errorTone() : text);
            auto primary = label(*content, primaryText, mono11(), primaryColor, FontWeight::Bold);
            primary->setFontFamily(monoFamily());
            auto secondary = label(*content, secondaryText, mono11(), sub, kMonoSubtitleWeight);
            secondary->setFontFamily(monoFamily());
            applySubtitleStyle(secondary);
            const bool showBolt = charging || plugged;
            Image *bolt = nullptr;
            if (showBolt) {
                bolt = svg(*content, r, "../../bar/icons/power-bolt.svg", 9, powerTone());
            }
            updates.emplace_back([=, this](Renderer &cr) {
                primary->measure(cr);
                secondary->measure(cr);
                const float subH = ceil(secondary->height());
                const float secondTop = secondLineBandTop(subH);
                const float top = secondTop - 1.f - primary->height();
                primary->setPosition(round(textX), round(top));
                if (bolt) {
                    place(*bolt, round(textX + primary->width() + 2), round(top + primary->height() / 2 - 4), 9, 9);
                    bolt->setVisible(showBolt);
                }
                secondary->setPosition(round(textX), round(secondTop));
            });
        }
    }

    void layout(Renderer &r) {
        dirty = false;
        spectrumView.reset();
        for (auto &[k, m] : marquees)
            m.reset();
        activeMotions.clear();
        for (auto &[k, sm] : slotMotions) {
            sm.seen = false;
            sm.clip = sm.inner = nullptr;
        }
        for (auto &[id, st] : wsIcons) {
            st.seen = false;
            st.node = nullptr;
        }
        for (auto &[id, ba] : wsBadges) {
            ba.seen = false;
            ba.pulse.bleed = nullptr;
            ba.pulse.wash = nullptr;
        }
        for (auto &g : retiringWsIcons)
            g.node = nullptr;
        activeIconFade.reset();
        mediaCoverFade.reset();
        hoveredForLayout = hit();
        progressTrack = progressBeatWash = progressFill = progressTick = nullptr;
        progressGlow = nullptr;
        progressColorsSet = progressGlowSet = false;
        auto previous = std::move(hits);
        auto previousWs = std::move(wsCells);
        hits.clear();
        wsCells.clear();
        winToWs.clear();
        slotBounds.clear();
        dragFadeTargets.clear();
        for (int i = 0; i < 3; ++i) {
            sectionBounds[i] = {};
            widgetCenters[i].clear();
        }
        editOverlay = nullptr;
        for (auto *&z : dockZones)
            z = nullptr;
        dropCaret = nullptr;
        updates.clear();
        clockDigits.clear();
        clockDialHand = nullptr;
        clockDialRing = nullptr;
        clockDialDot = nullptr;
        clockDateLabel = nullptr;
        spaces.clear();
        activeFill = underline = nullptr;
        markerTargetWinId = markerTargetWsId = 0;
        markerTargetRelX = 0.f;
        barFillNode = nullptr;
        rippleNode = nullptr;
        wsViewportNode = wsScrollInner = wsLeftCueNode = wsRightCueNode = nullptr;
        wsLeftCueGrad = wsRightCueGrad = nullptr;
        wsLeftChevron = wsRightChevron = nullptr;
        wsSlotMotion = nullptr;
        wsLeftCueHitIdx = wsRightCueHitIdx = string::npos;
        wsOverflow = false;
        if (content)
            root.removeChild(content);
        if (edgeHint)
            root.removeChild(edgeHint);
        if (bezel)
            root.removeChild(bezel);
        bezel = nullptr;
        root.setClipChildren(true);
        content = child<Node>(root);
        content->setClipChildren(false);
        const float w = bar.width();
        const float surfH = float(bar.height());
        const float h = float(bar.barHeight());
        const float freeExtent = float(bar.freeEdgeExtent());
        mid = round(h / 2);
        root.setSize(w, surfH);
        content->setSize(w, h);
        content->setPosition(0.f, float(bar.outerGlowOffsetY()));
        if (host.controls.themeAdapt && host.controls.hostLook) {
            text = host.controls.hostLook->ink;
            sub = subtitleTone();
            accentColor = host.controls.hostLook->accent;
            inactiveColor = host.controls.hostLook->inactive;
        }
        const Color surface = host.controls.themeAdapt && host.controls.themeSurface
                                  ? *host.controls.themeSurface
                                  : (light ? barLight : barDark);
        auto bg = surface;
        bg.a = config.opacity;
        barBgColor = bg;
        barFillNode = child<BarFillNode>(*content);
        barFillNode->setHitTestVisible(false);
        barFillNode->setBackdropProvider(bar.wallpaperBackdropProvider());
        place(*barFillNode, 0.f, config.bottom ? -freeExtent : 0.f, w, h + freeExtent);
        rippleNode = child<RippleNode>(*content);
        place(*rippleNode, 0.f, config.bottom ? -freeExtent : 0.f, w, h + freeExtent);
        rippleNode->setHitTestVisible(false);
        rippleNode->setVisible(false);
        edgeHint = box(root, surface, 0);
        place(*edgeHint, 0, config.bottom ? max(0.f, surfH - float(FullscreenReveal::stripHeight)) : 0.f, w,
              min(float(FullscreenReveal::stripHeight), h));
        edgeHint->setOpacity(bar.reveal.hintOpacity);
        auto focused = ranges::find(niri.workspaces, true, &Niri::Workspace::focused);
        const auto &outName = bar.outputName();
        const bool matchOutput = !outName.empty() && ranges::any_of(niri.workspaces, [&](const auto &ws) {
            return ws.output == outName;
        });
        auto activeWs = niri.workspaces.end();
        for (auto it = niri.workspaces.begin(); it != niri.workspaces.end(); ++it) {
            if (matchOutput ? (it->output == outName)
                            : (focused == niri.workspaces.end() || focused->output == it->output)) {
                spaces.push_back(&*it);
                if (it->active)
                    activeWs = it;
            }
        }
        // An exclusive layer takes keyboard focus, not the desktop window's place.
        auto win = ranges::find(niri.windows, true, &Niri::Window::focused);
        const bool winOnThisOutput =
            win != niri.windows.end() && activeWs != niri.workspaces.end() && win->workspace == activeWs->id;
        activeWindow = winOnThisOutput                ? win->id
                       : activeWs != niri.workspaces.end() ? activeWs->activeWindow
                       : win != niri.windows.end() && !matchOutput ? win->id
                                                                   : 0;
        const bool editing = host.layoutMode;
        const auto tv = trayView();
        float wsSoftFloor = 0.f, wsHardFloor = 0.f;
        if (!spaces.empty()) {
            const Niri::Workspace *aws = spaces.front();
            for (auto *ws : spaces)
                if (ws->active) {
                    aws = ws;
                    break;
                }
            wsHardFloor = wsCellMetrics(r, *aws, 0).width;
            wsSoftFloor = windows(aws->id).empty() ? wsHardFloor : wsCellMetrics(r, *aws, 1).width;
        }
        Group groups[3];
        unordered_map<string, unsigned> occurrences;
        for (int i = 0; i < 3; ++i) {
            auto &g = groups[i];
            int idx = 0;
            for (auto &key : config.sections[i]) {
                int currentIdx = idx++;
                auto occurrence = occurrences[key]++;
                string instKey = currentIdx >= 0 && size_t(currentIdx) < config.instanceKeys[i].size()
                                     ? config.instanceKeys[i][currentIdx]
                                     : (key + ":" + to_string(occurrence));
                float width = ideal(r, key, instKey);
                if (!width || (!editing && key == "divider" && !g.empty() && g.back().key == key))
                    continue;
                float alpha = 0.14f;
                string colName = "default";
                if (i >= 0 && i < 3 && currentIdx >= 0 && size_t(currentIdx) < config.dividerAlphas[i].size())
                    alpha = config.dividerAlphas[i][currentIdx];
                if (i >= 0 && i < 3 && currentIdx >= 0 && size_t(currentIdx) < config.dividerColors[i].size())
                    colName = config.dividerColors[i][currentIdx];
                Slot slot{key, std::move(instKey), width, occurrence, i, currentIdx, alpha, std::move(colName)};
                if (slot.key == "tray") {
                    slot.trayHasUnpinned = tv.drawer;
                    slot.trayShowDrawer = tv.drawer;
                    slot.trayTotalPinned = int(tv.pinned.size());
                    slot.trayShownPinned = int(tv.pinned.size());
                } else if (slot.key == "workspaces") {
                    slot.wsSoftFloor = min(width, wsSoftFloor);
                    slot.wsHardFloor = min(width, wsHardFloor);
                }
                g.push_back(std::move(slot));
            }
        }
        constexpr float kLeftPad = 15.f, kRightPad = 18.f, kSectionGap = 16.f;
        bool overflowed[3]{};
        auto sectionSpan = [&](int i) {
            return groups[i].empty() ? 0.f : (spanWidth(groups[i]) + (overflowed[i] ? 42.f : 0.f));
        };
        auto gapCost = [&]() {
            const bool hasL = !groups[0].empty(), hasC = !groups[1].empty(), hasR = !groups[2].empty();
            if (hasC)
                return (hasL ? kSectionGap : 0.f) + (hasR ? kSectionGap : 0.f);
            return (hasL && hasR) ? kSectionGap : 0.f;
        };
        auto deficit = [&]() {
            return max(0.f, kLeftPad + kRightPad + gapCost() + sectionSpan(0) + sectionSpan(1) + sectionSpan(2) - w);
        };
        if (!editing) {
            // Priority order when horizontal space is tight:
            // 1. Push the center region away from the crowded side (zero shrinkage).
            // 2. Shorten workspaces first (scrolling window prioritizes active ws + recent wins).
            // 3. Fold pinned tray icons one by one into the tray drawer.
            // 4. Fallback: further shrink workspaces/active-window/media, then drop widgets.
            for (auto &g : groups) {
                for (auto &slot : g) {
                    if (slot.key != "workspaces")
                        continue;
                    const float cut = min(deficit(), max(0.f, slot.width - slot.wsSoftFloor));
                    slot.width -= cut;
                }
            }
            bool foldedTray = true;
            while (deficit() > 0.f && foldedTray) {
                foldedTray = false;
                for (auto &g : groups) {
                    for (auto &slot : g) {
                        if (slot.key != "tray" || slot.trayShownPinned <= 0)
                            continue;
                        --slot.trayShownPinned;
                        slot.trayShowDrawer = slot.trayHasUnpinned || slot.trayShownPinned < slot.trayTotalPinned;
                        slot.width = (slot.trayShowDrawer ? 42.f : 0.f) +
                                     (slot.trayShownPinned > 0 ? float(slot.trayShownPinned) * 44.f - 2.f : 0.f);
                        foldedTray = true;
                        break;
                    }
                    if (deficit() <= 0.f)
                        break;
                }
            }
            if (deficit() > 0.f) {
                for (auto &g : groups) {
                    for (auto &slot : g) {
                        if (slot.key == "workspaces")
                            slot.width = max(min(slot.width, slot.wsHardFloor), slot.width - deficit());
                    }
                }
            }
            for (auto name : {"active-window", "media"}) {
                const float floorW = string_view(name) == "media" ? 100.f : 40.f;
                for (auto &g : groups) {
                    for (auto &slot : g) {
                        if (slot.key == name && deficit() > 0.f)
                            slot.width = max(min(slot.width, floorW), slot.width - deficit());
                    }
                }
            }
            for (auto name : {"brightness", "network", "battery", "bluetooth", "divider", "active-window",
                              "media", "clock", "volume", "launcher", "workspaces", "tray"}) {
                while (deficit() > 0.f) {
                    int dropSec = -1;
                    float bestSpan = -1.f;
                    for (int i = 0; i < 3; ++i) {
                        if (ranges::find(groups[i], name, &Slot::key) == groups[i].end())
                            continue;
                        const float s = sectionSpan(i);
                        if (s > bestSpan) {
                            bestSpan = s;
                            dropSec = i;
                        }
                    }
                    if (dropSec < 0)
                        break;
                    auto &dg = groups[dropSec];
                    auto it = ranges::find(dg, name, &Slot::key);
                    if (it->key != "divider")
                        overflowed[dropSec] = true;
                    dg.erase(it);
                    trimDividers(dg, dropSec == 1);
                }
            }
            for (int i = 0; i < 3; ++i)
                if (overflowed[i])
                    trimDividers(groups[i], i == 1);
        }
        // Sync elided pinned tray icons to Controls so they remain accessible in the drawer.
        vector<string> elidedKeys;
        if (!editing && !tv.pinned.empty()) {
            const Slot *traySlot = nullptr;
            for (const auto &g : groups) {
                for (const auto &slot : g) {
                    if (slot.key == "tray") {
                        traySlot = &slot;
                        break;
                    }
                }
                if (traySlot)
                    break;
            }
            const int keptPinned = traySlot ? clamp(traySlot->trayShownPinned, 0, int(tv.pinned.size())) : 0;
            for (int k = keptPinned; k < int(tv.pinned.size()); ++k)
                elidedKeys.push_back(tv.pinned[k]->key);
        }
        host.controls.setElidedTrayKeys(bar.targetOutput(), std::move(elidedKeys));

        const float lSpan = sectionSpan(0);
        const float cSpan = sectionSpan(1);
        const float rSpan = sectionSpan(2);
        const bool hasL = !groups[0].empty(), hasC = !groups[1].empty(), hasR = !groups[2].empty();
        float start[3]{kLeftPad, 0.f, w - kRightPad - rSpan};
        if (hasC) {
            const float minCX = kLeftPad + (hasL ? lSpan + kSectionGap : 0.f);
            const float maxCX = w - kRightPad - (hasR ? rSpan + kSectionGap : 0.f) - cSpan;
            start[1] = minCX <= maxCX ? round(clamp((w - cSpan) * 0.5f, minCX, maxCX))
                                      : round((minCX + maxCX) * 0.5f);
        }
        {
            float wsVpTrace = 0.f;
            int trayShownTrace = int(tv.pinned.size());
            for (const auto &g : groups) {
                for (const auto &slot : g) {
                    if (slot.key == "workspaces")
                        wsVpTrace = slot.width;
                    else if (slot.key == "tray")
                        trayShownTrace = slot.trayShownPinned;
                }
            }
            char fbuf[192];
            snprintf(fbuf, sizeof(fbuf), "w=%.0f x=%.0f/%.0f/%.0f span=%.0f/%.0f/%.0f ws=%.0f/%.0f tray=%d/%zu ov=%d%d%d",
                     w, start[0], start[1], start[2], lSpan, cSpan, rSpan, wsVpTrace, workspaceWidth(r),
                     trayShownTrace, tv.pinned.size(), overflowed[0], overflowed[1], overflowed[2]);
            if (lastFitTrace != fbuf) {
                lastFitTrace = fbuf;
                trace("bar_fit", "%s", fbuf);
            }
        }
        auto drawOverflow = [&](float ox) {
            auto mark = label(*content, "…", uiSize(24), text, FontWeight::Normal);
            applyUiFont(mark);
            alignText(r, *mark, ox + 21.f, mid, true);
        };
        for (int i = 0; i < 3; ++i) {
            float x = start[i];
            if (i == 2 && overflowed[2]) {
                drawOverflow(x);
                x += 42.f;
            }
            const float zoneStart = x;
            for (auto &slot : groups[i]) {
                instance = slot.instance;
                slotBounds.push_back({slot.key, slot.instanceKey, slot.section, slot.index, x, slot.width});
                widgetCenters[i].push_back({slot.instanceKey, x, x + slot.width, x + slot.width * 0.5f});
                const string mkey = to_string(slot.section) + ":" + slot.key + ":" + to_string(slot.instance);
                const bool firstSeen = (slotMotions.find(mkey) == slotMotions.end());
                auto &sm = slotMotions[mkey];
                sm.seen = true;
                sm.targetX = x;
                sm.targetW = slot.width;
                if (firstSeen || reduce) {
                    sm.x.jump(x);
                    sm.w.jump(slot.width);
                } else {
                    sm.x.target(x);
                    sm.w.target(slot.width);
                }
                if (slot.key == "workspaces") {
                    auto *wsWrap = child<Node>(*content);
                    const bool morphing = fabsf(sm.w.current - sm.targetW) > .5f || fabsf(sm.x.current - sm.targetX) > .5f;
                    sm.key = slot.key;
                    sm.clipElastic = true;
                    place(*wsWrap, round(sm.x.current), 0.f, max(1.f, round(sm.w.current)), h);
                    sm.clip = wsWrap;
                    sm.inner = nullptr;
                    activeMotions.push_back(&sm);
                    wsSlotMotion = &sm;
                    drawSpaces(r, *wsWrap, slot.width, h, bg);
                    wsWrap->setClipChildren(wsOverflow || morphing);
                    dragFadeTargets.push_back({slot.instanceKey, wsWrap});
                } else {
                    auto *slotClip = child<Node>(*content);
                    const bool clipElastic = (slot.key == "media" || slot.key == "active-window" ||
                                              slot.key == "brightness" || slot.key == "volume" ||
                                              slot.key == "notifications" || slot.key == "bluetooth");
                    const bool morphing = fabsf(sm.w.current - sm.targetW) > .5f || fabsf(sm.x.current - sm.targetX) > .5f;
                    sm.key = slot.key;
                    sm.clipElastic = clipElastic;
                    place(*slotClip, round(sm.x.current), 0.f, max(1.f, round(sm.w.current)), h);
                    slotClip->setTransformOrigin(max(1.f, round(sm.w.current)) / 2.f, h / 2.f);
                    slotClip->setClipChildren(clipElastic && (morphing || slotHasSweep(slot.key)));
                    auto *slotInner = child<Node>(*slotClip);
                    slotInner->setPosition(-round(x), 0.f);
                    sm.clip = slotClip;
                    sm.inner = slotInner;
                    activeMotions.push_back(&sm);
                    Node *savedContent = content;
                    content = slotInner;
                    currentSlotNode = slotClip;
                    currentSlotIconHover = (slot.key == "launcher" || slot.key == "settings" || slot.key == "screenshot");
                    draw(r, slot, x);
                    slotClip->setClipChildren(clipElastic && (morphing || slotHasSweep(slot.key)));
                    currentSlotNode = nullptr;
                    currentSlotIconHover = false;
                    content = savedContent;
                    dragFadeTargets.push_back({slot.instanceKey, slotClip});
                }
                x += slot.width + 6;
            }
            if (!groups[i].empty()) {
                sectionBounds[i] = {zoneStart, x - 6.f, true};
            } else {
                const float emptyLeft = i == 0 ? 15.f : (i == 1 ? round(w * 0.5f - 24.f) : max(0.f, w - 66.f));
                sectionBounds[i] = {emptyLeft, emptyLeft + 48.f, false};
            }
            if ((i == 0 || i == 1) && overflowed[i])
                drawOverflow(x);
        }
        // Edit-mode dockzone outlines and 3px drop caret (BarContent.qml:1063-1098).
        if (editing || editOpacity.current > 0.001f) {
            editOverlay = child<Node>(*content);
            editOverlay->setHitTestVisible(false);
            editOverlay->setZIndex(40);
            place(*editOverlay, 0.f, 0.f, w, h);
            for (int i = 0; i < 3; ++i) {
                const auto &sb = sectionBounds[i];
                auto *zone = box(*editOverlay, transparent, 0.f);
                zone->setBorder(withAlpha(text, 0.22f), 1.f);
                zone->setHitTestVisible(false);
                place(*zone, round(sb.left - 6.f), 4.f, max(12.f, round(sb.right - sb.left + 12.f)), max(1.f, h - 8.f));
                zone->setOpacity(editOpacity.current);
                dockZones[i] = zone;
            }
            const Color caretColor = lazer::dividerSwatchColor(
                "osuGreen",
                host.controls.hostLook.value_or(
                    lazer::fallbackLook(light, config.flashGlow && !host.controls.suppressEffects)),
                sub);
            dropCaret = box(*editOverlay, caretColor, 1.5f);
            dropCaret->setHitTestVisible(false);
            dropCaret->setVisible(false);
            place(*dropCaret, 0.f, 6.f, 3.f, max(1.f, h - 12.f));
        }
        // Drop motions for widgets no longer present so re-appearing widgets snap cleanly.
        for (auto it = slotMotions.begin(); it != slotMotions.end();) {
            if (!it->second.seen)
                it = slotMotions.erase(it);
            else
                ++it;
        }
        // The two outer edge rules belong to BarContent, not to the widgets.
        for (int i : {0, 2})
            if (!groups[i].empty())
                place(*box(*content, accentColor, 1.75f), i ? w - 10.5f : 7.f, 7, 3.5f, h - 14);
        // Shared screen corner bezel (ScreenCornerMask.js barCornerMask): painted on root
        // after content via the same GPU analytic-SDF CornerWedgeNode used by ScreenCorners,
        // so display corners stay locked during fullscreen hide and sit above translucent bar fill.
        if (!config.floating && config.cornerRadius > 0) {
            auto [sw, sh] = bar.outputExtent();
            float limit = min(float(sw > 0 ? sw : int(w)), float(sh > 0 ? sh : 720)) * 0.5f;
            float effR = min(float(config.cornerRadius), limit);
            if (effR > 0.f) {
                const bool top = !config.bottom;
                bezel = child<Node>(root);
                bezel->setSize(w, surfH);
                bezel->setHitTestVisible(false);
                const float boxSize = ceilf(effR);
                const float wy = top ? 0.f : max(0.f, surfH - boxSize);
                auto mountWedge = [&](float wx, bool onLeft) {
                    auto wedge = child<CornerWedgeNode>(*bezel);
                    wedge->setHitTestVisible(false);
                    place(*wedge, wx, wy, boxSize, boxSize);
                    wedge->setParams(effR, onLeft, top, hex("#000000"));
                };
                mountWedge(0.f, true);
                mountWedge(max(0.f, w - boxSize), false);
            }
        }
        for (auto &old : previous) {
            auto it = ranges::find(hits, old.target, &Hit::target);
            if (it == hits.end())
                continue;
            if (old.level.current || old.level.to)
                it->level = old.level;
            if (old.pulse.start)
                it->pulse.start = old.pulse.start;
        }
        for (auto &old : previousWs) {
            auto it = ranges::find(wsCells, old.id, &WsCellState::id);
            if (it != wsCells.end() && (old.level.current || old.level.to))
                it->level = old.level;
        }
        hadActive = activeFill;
        hadFocus = underline;
    }

  public:
    Node root;
    Niri &niri;
    bool dirty = true, moving = false;
    BarScene(Bar &owner, BarHost &shared, Niri &n, AppIndex &idx)
        : bar(owner), host(shared), config(shared.settings), index(idx),
          text(shared.settings.light ? railInk : ink), niri(n) {
        light = shared.settings.light;
        readoutArmedAt = micros() + 800000;
        sub = subtitleTone();
        // Seed the clock so even the first layout (before the first sample tick)
        // has valid time/date geometry.
        g_autoptr(GDateTime) dt = g_date_time_new_now_local();
        clockYear = g_date_time_get_year(dt);
        clockMonth = g_date_time_get_month(dt);
        clockDay = g_date_time_get_day_of_month(dt);
        clockHour = g_date_time_get_hour(dt);
        clockMinute = g_date_time_get_minute(dt);
        clockSecond = g_date_time_get_second(dt);
        initClockState();
        g_autofree auto time = g_date_time_format(dt, config.clockTimeFormat.c_str());
        g_autofree auto day = g_date_time_format(dt, config.clockDateFormat.c_str());
        clockTime = time;
        date = day;
        clockShowSeconds =
            config.clockHasSeconds ||
            (config.clockRolling && !config.clockHasSeconds && (clockMinute == 0 || clockMinute == 59));
    }

    int readoutTimeoutMs(long long nowUs) const {
        long long next = 0;
        if (config.brightnessReadout == "transient" && brightnessReadoutUntil > 0)
            next = brightnessReadoutUntil;
        if (config.volumeReadout == "transient" && volumeReadoutUntil > 0 &&
            (!next || volumeReadoutUntil < next))
            next = volumeReadoutUntil;
        return next ? int(max(0LL, (next - nowUs + 999) / 1000)) : -1;
    }

    void onClockRollover(clock_easter::Tier tier) { triggerClockRollover(tier); }

    void forgetTargets() {
        hits.clear();
        wsCells.clear();
        winToWs.clear();
        pressed = flash = {};
        hadActive = hadFocus = false;
    }

    void clearPointer() {
        pointerX = -1;
        pressed = {};
        layoutDrag = {};
    }

    float widgetCenterX(string_view key) const {
        for (const auto &sb : slotBounds)
            if (sb.key == key && sb.width > 0.f)
                return sb.x + sb.width * 0.5f;
        return -1.f;
    }

    int sectionAtX(float px) const {
        for (int i = 0; i < 3; ++i) {
            if (px >= sectionBounds[i].left - 6.f && px <= sectionBounds[i].right + 6.f)
                return i;
        }
        int best = 1;
        float bestDist = 1e9f;
        for (int i = 0; i < 3; ++i) {
            const float midX = (sectionBounds[i].left + sectionBounds[i].right) * 0.5f;
            const float d = fabsf(px - midX);
            if (d < bestDist) {
                bestDist = d;
                best = i;
            }
        }
        return best;
    }

    void updateLayoutDrag(float pointerPosX) {
        const float cx = max(0.f, pointerPosX);
        const int ghostSec = sectionAtX(cx);
        vector<WidgetCenter> filtered;
        filtered.reserve(widgetCenters[ghostSec].size());
        for (const auto &wc : widgetCenters[ghostSec]) {
            if (wc.instanceKey != layoutDrag.instanceKey)
                filtered.push_back(wc);
        }
        int ghostIdx = int(filtered.size());
        for (size_t i = 0; i < filtered.size(); ++i) {
            if (cx < filtered[i].centerX) {
                ghostIdx = int(i);
                break;
            }
        }
        layoutDrag.visualCenterX = cx;
        layoutDrag.ghostSection = ghostSec;
        layoutDrag.ghostIndex = ghostIdx;
    }

    float dropCaretX() const {
        const int sec = layoutDrag.ghostSection;
        if (sec < 0 || sec >= 3)
            return 0.f;
        vector<WidgetCenter> filtered;
        for (const auto &wc : widgetCenters[sec]) {
            if (wc.instanceKey != layoutDrag.instanceKey)
                filtered.push_back(wc);
        }
        if (filtered.empty())
            return round((sectionBounds[sec].left + sectionBounds[sec].right) * 0.5f - 1.5f);
        if (layoutDrag.ghostIndex <= 0)
            return round(filtered.front().left - 4.5f);
        if (size_t(layoutDrag.ghostIndex) >= filtered.size())
            return round(filtered.back().right + 1.5f);
        const auto &prev = filtered[size_t(layoutDrag.ghostIndex - 1)];
        const auto &next = filtered[size_t(layoutDrag.ghostIndex)];
        return round((prev.right + next.left) * 0.5f - 1.5f);
    }

    void sample(Status next) {
        auto now = g_get_real_time() / G_USEC_PER_SEC;
        g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(now);
        const int year = g_date_time_get_year(dt);
        const int month = g_date_time_get_month(dt);
        const int dayOfMonth = g_date_time_get_day_of_month(dt);
        const int hour = g_date_time_get_hour(dt);
        const int minute = g_date_time_get_minute(dt);
        const int second = g_date_time_get_second(dt);
        // Top-of-hour window: Quick lends the seconds pair during minutes 0/59
        // for rolling HH:mm formats; a format naming seconds always shows them.
        const bool showSeconds =
            config.clockHasSeconds || (config.clockRolling && (minute == 0 || minute == 59)) || clockEasterActive();
        auto stamp = showSeconds ? now : now / 60;
        const long long nowMicros = micros();
        {
            constexpr long long kBurstIdleUs = 1200000;
            constexpr long long kBurstCooldownUs = 1800000;
            constexpr long long kToggleDebounceUs = 450000;
            auto fireRipple = [&](const char *id) {
                if (nowMicros < readoutArmedAt || bar.reduceMotion())
                    return;
                const float cx = widgetCenterX(id);
                if (cx < 0.f)
                    return;
                auto [sw, sh] = bar.outputExtent();
                const float ox = float(config.margin) + cx;
                const float oy = (config.bottom ? float(sh - config.margin - bar.barHeight()) : float(config.margin)) +
                                 float(bar.barHeight()) * 0.5f;
                host.controls.ripple.trigger(bar.outputName(), ox, oy);
            };
            auto noteBurstRipple = [&](const char *id, RippleGate &gate, int cur) {
                if (cur < 0)
                    return;
                if (gate.lastValue < 0) {
                    gate.lastValue = cur;
                    return;
                }
                if (cur == gate.lastValue)
                    return;
                const long long sinceChange = nowMicros - gate.lastChangeUs;
                const long long sinceFire = nowMicros - gate.lastFireUs;
                gate.lastValue = cur;
                gate.lastChangeUs = nowMicros;
                if (gate.lastFireUs == 0 || (sinceChange >= kBurstIdleUs && sinceFire >= kBurstCooldownUs)) {
                    gate.lastFireUs = nowMicros;
                    fireRipple(id);
                }
            };

            auto sinkDev = host.controls.sink();
            if (sinkDev) {
                const int volPct = clamp(sinkDev->volume, 0, 100);
                const bool volMuted = sinkDev->muted;
                if (!rippleMuteInit) {
                    rippleMuteInit = true;
                    lastRippleMuted = volMuted;
                    rippleVol.lastValue = volPct;
                } else if (volMuted != lastRippleMuted) {
                    lastRippleMuted = volMuted;
                    rippleVol.lastValue = volPct;
                    rippleVol.lastChangeUs = nowMicros;
                    if (rippleVol.lastFireUs == 0 || (nowMicros - rippleVol.lastFireUs) >= kToggleDebounceUs) {
                        rippleVol.lastFireUs = nowMicros;
                        fireRipple("volume");
                    }
                } else if (!volMuted) {
                    noteBurstRipple("volume", rippleVol, volPct);
                } else {
                    rippleVol.lastValue = volPct;
                }
            }

            const auto &bd = host.controls.devices.brightness;
            const int brightStep = bd.known && bd.percent >= 0 ? bd.percent : next.brightness;
            noteBurstRipple("brightness", rippleBright, brightStep);

            const auto &bt = host.controls.devices.bluetooth;
            const int btStep = bt.known ? (bt.available ? (bt.enabled ? 1 : 0) : -1)
                                        : (host.controls.bluetoothState > 0 ? (host.controls.bluetoothState == 2 ? 1 : 0)
                                                                            : -1);
            if (btStep >= 0) {
                if (lastRippleBluetooth < 0) {
                    lastRippleBluetooth = btStep;
                } else if (btStep != lastRippleBluetooth) {
                    lastRippleBluetooth = btStep;
                    if (lastRippleBtUs == 0 || (nowMicros - lastRippleBtUs) >= kToggleDebounceUs) {
                        lastRippleBtUs = nowMicros;
                        fireRipple("bluetooth");
                    }
                }
            }

            // Battery: trigger only on AC plug/unplug or notable charge thresholds
            // (<=20% low, <=10% critical, 100% full), never on routine 1% steps.
            const auto &bat = host.controls.devices.battery;
            const bool batReady = bat.known && bat.ready;
            const int batPct = batReady ? bat.percent : next.battery;
            const int acPlugged = batReady ? ((bat.onAcPower || bat.charging || bat.full || bat.pluggedIn) ? 1 : 0)
                                           : (next.battery >= 0 ? (next.charging ? 1 : 0) : -1);
            const int batBand = batPct < 0 ? -1 : (batPct <= 10 ? 2 : (batPct <= 20 ? 1 : (batPct >= 100 ? 3 : 0)));
            bool batTrigger = false;
            if (acPlugged >= 0) {
                if (lastRippleAcPlugged < 0)
                    lastRippleAcPlugged = acPlugged;
                else if (acPlugged != lastRippleAcPlugged) {
                    lastRippleAcPlugged = acPlugged;
                    batTrigger = true;
                }
            }
            if (batBand >= 0) {
                if (lastRippleBatBand < 0) {
                    lastRippleBatBand = batBand;
                } else if (batBand != lastRippleBatBand) {
                    const bool crossedLow = (batBand == 1 && lastRippleBatBand == 0) ||
                                            (batBand == 2 && lastRippleBatBand < 2);
                    const bool reachedFull = (batBand == 3 && lastRippleBatBand < 3);
                    lastRippleBatBand = batBand;
                    if (crossedLow || reachedFull)
                        batTrigger = true;
                }
            }
            if (batTrigger)
                fireRipple("battery");

            // Network: ignore Wi-Fi rescans, signal fluctuations, and transient connecting states.
            // Trigger only when link mode changes or when switching between two Wi-Fi SSIDs.
            const auto &nd = host.controls.devices.network;
            const bool nEth = nd.known ? nd.ethernetConnected : next.network == "ethernet";
            const bool nWifiUp = nd.known ? nd.wifiConnected : next.network == "wifi";
            const bool nConn = nd.known && nd.connecting;
            const int netMode = nEth ? 2
                              : nWifiUp ? 1
                              : (nConn && lastRippleNetMode >= 0) ? lastRippleNetMode
                              : ((nd.known || !next.network.empty()) ? 0 : -1);
            const string curSsid = (nWifiUp && nd.known) ? nd.activeSsid : string{};
            if (netMode >= 0) {
                if (lastRippleNetMode < 0) {
                    lastRippleNetMode = netMode;
                    lastRippleSsid = curSsid;
                } else if (netMode != lastRippleNetMode) {
                    lastRippleNetMode = netMode;
                    lastRippleSsid = curSsid;
                    fireRipple("network");
                } else if (netMode == 1 && !curSsid.empty() && !lastRippleSsid.empty() && curSsid != lastRippleSsid) {
                    lastRippleSsid = curSsid;
                    fireRipple("network");
                } else if (!curSsid.empty()) {
                    lastRippleSsid = curSsid;
                } else if (netMode != 1) {
                    lastRippleSsid.clear();
                }
            }
        }
        const int curBright = brightnessPercent();
        if (lastBrightness >= 0 && curBright >= 0 && curBright != lastBrightness &&
            config.brightnessReadout == "transient" && nowMicros >= readoutArmedAt) {
            brightnessReadoutUntil = nowMicros + 2400000;
            dirty = true;
        }
        lastBrightness = curBright;
        if (brightnessReadoutUntil > 0 && nowMicros >= brightnessReadoutUntil) {
            brightnessReadoutUntil = 0;
            if (config.brightnessReadout == "transient")
                dirty = true;
        }
        {
            auto sinkDev = host.controls.sink();
            const int curVol = sinkDev ? max(0, min(100, sinkDev->volume)) : -1;
            const bool curMuted = sinkDev ? sinkDev->muted : false;
            const string curLabel = volumeSinkLabel();
            const bool volChanged =
                (lastVolumePct >= 0 && curVol >= 0 && (curVol != lastVolumePct || curMuted != lastVolumeMuted)) ||
                (!lastVolumeLabel.empty() && !curLabel.empty() && curLabel != lastVolumeLabel);
            if (volChanged && config.volumeReadout == "transient" && nowMicros >= readoutArmedAt &&
                !curLabel.empty()) {
                volumeReadoutUntil = nowMicros + 2400000;
                dirty = true;
            }
            lastVolumePct = curVol;
            lastVolumeMuted = curMuted;
            lastVolumeLabel = curLabel;
            if (volumeReadoutUntil > 0 && nowMicros >= volumeReadoutUntil) {
                volumeReadoutUntil = 0;
                if (config.volumeReadout == "transient")
                    dirty = true;
            }
        }
        {
            const string bp = batteryPrimaryText(), bs = batterySecondaryText();
            const string upText = speedText(next.txRate), downText = speedText(next.rxRate);
            if (bp != lastBatteryPrimary || bs != lastBatterySecondary || upText != lastUpText ||
                downText != lastDownText) {
                lastBatteryPrimary = bp;
                lastBatterySecondary = bs;
                lastUpText = upText;
                lastDownText = downText;
                dirty = true;
            }
        }
        const uint32_t themeRev = host.controls.themeRevision;
        const uint64_t noticeRev = host.controls.notices ? host.controls.notices->revision : 0;
        if (noticeRev != lastNoticeRev) {
            lastNoticeRev = noticeRev;
            dirty = true;
        }
        if (lastTime == stamp && lastSeconds == showSeconds && status == next && !dirty &&
            themeRev == lastThemeRevision)
            return;
        lastTime = stamp;
        lastSeconds = showSeconds;
        lastThemeRevision = themeRev;
        if (clockShowSeconds != showSeconds) {
            clockShowSeconds = showSeconds;
            dirty = true;
        }
        g_autofree auto time = g_date_time_format(dt, config.clockTimeFormat.c_str());
        g_autofree auto day = g_date_time_format(dt, config.clockDateFormat.c_str());
        bool nextLight = effectiveLight(config, dt, host.systemScheme);
        bool themeOrDay = nextLight != light || date != day;
        dirty |= light != nextLight;
        light = nextLight;
        if (host.controls.themeAdapt && host.controls.hostLook) {
            text = host.controls.hostLook->ink;
            sub = subtitleTone();
            accentColor = host.controls.hostLook->accent;
            inactiveColor = host.controls.hostLook->inactive;
        } else {
            const auto fb = lazer::fallbackLook(light, config.flashGlow && !host.controls.suppressEffects);
            text = fb.ink;
            sub = subtitleTone();
            accentColor = fb.accent;
            inactiveColor = fb.inactive;
        }
        const auto rolloverTier = clock_easter::detectRollover(clockYear, clockMonth, clockDay, year, month, dayOfMonth);
        clockYear = year;
        clockMonth = month;
        clockDay = dayOfMonth;
        const bool digitsChanged = clockHour != hour || clockMinute != minute || clockSecond != second;
        clockTime = time;
        if (date != day)
            dirty = true;
        date = day;
        clockHour = hour;
        clockMinute = minute;
        clockSecond = second;
        // Rolling animation state lives in clockAnim/clockDial* across layout rebuilds,
        // so telemetry/status dirty rebuilds never swallow a second tick.
        if (rolloverTier != clock_easter::Tier::None) {
            if (nowMicros - host.controls.clockRollover.startedUs > 2000000LL) {
                clock_easter::recordTodayRolloverDate();
                host.controls.triggerClockRollover(rolloverTier);
                if (!host.controls.onClockRollover)
                    triggerClockRollover(rolloverTier);
            }
        } else if (digitsChanged) {
            syncClockTargets();
        }
        dirty |= (status.battery < 0) != (next.battery < 0) || (status.brightness < 0) != (next.brightness < 0) ||
                 status.network != next.network || (status.charging != next.charging);
        status = std::move(next);
        host.controls.status = status;
        host.controls.light = light;
        host.controls.refresh(themeOrDay ? Control::None : Control::System);
        bar.requestUpdate();
    }

    void sync() {
        if (revision == niri.revision && indexed == index.revision)
            return;
        revision = niri.revision;
        if (indexed != index.revision) {
            apps.clear();
            host.controls.refresh(Control::Item);
        }
        indexed = index.revision;
        if (indexed && apps.empty()) {
            auto stripDesktop = [](string s) {
                s = fold(s);
                if (s.ends_with(".desktop"))
                    s.resize(s.size() - 8);
                return s;
            };
            for (auto &a : index.apps)
                apps.try_emplace(stripDesktop(a.id), &a);
            for (auto &a : index.apps)
                if (!a.wmClass.empty())
                    apps.try_emplace(fold(a.wmClass), &a);
            for (auto &a : index.apps) {
                const auto id = stripDesktop(a.id);
                if (auto dot = id.rfind('.'); dot != string::npos && dot + 1 < id.size())
                    apps.try_emplace(id.substr(dot + 1), &a);
            }
            for (auto &a : index.apps)
                if (!a.title.empty())
                    apps.try_emplace(fold(a.title), &a);
        }
        auto focus = ranges::find(niri.windows, true, &Niri::Window::focused);
        trace("bar_state", "connected=%d workspaces=%zu windows=%zu focus=%llu", niri.connected, niri.workspaces.size(),
              niri.windows.size(), focus == niri.windows.end() ? 0ull : (unsigned long long)focus->id);
        dirty = true;
        bar.requestUpdate();
    }
    void prepare(Renderer &r) {
        UiPhaseScope scope(UiPhase::Layout);
        reduce = bar.reduceMotion();
        if (lastLayoutMode != host.layoutMode) {
            lastLayoutMode = host.layoutMode;
            if (!host.layoutMode)
                layoutDrag = {};
            dirty = true;
        }
        editOpacity.target(host.layoutMode ? 1.f : 0.f);
        if (dirty)
            layout(r);
        for (auto &fn : updates)
            fn(r);
        moving = bar.reveal.advance(config.opacity, reduce);
        moving |= editOpacity.advance(fast, reduce);
        if (editOverlay) {
            for (int i = 0; i < 3; ++i)
                if (dockZones[i])
                    dockZones[i]->setOpacity(editOpacity.current);
            if (dropCaret) {
                const bool showCaret = host.layoutMode && layoutDrag.active && layoutDrag.ghostSection >= 0;
                dropCaret->setVisible(showCaret);
                if (showCaret)
                    dropCaret->setPosition(dropCaretX(), 6.f);
            }
        }
        for (const auto &[ikey, node] : dragFadeTargets) {
            if (!node)
                continue;
            const bool dimmed = host.layoutMode && layoutDrag.active && ikey == layoutDrag.instanceKey;
            node->setOpacity(dimmed ? 0.3f : 1.f);
        }
        if (content)
            content->setPosition(0, round((1.f - bar.reveal.progress) *
                                          (config.bottom ? float(bar.barHeight()) : -float(bar.barHeight()))) +
                                        float(bar.outerGlowOffsetY()));
        auto [sw, sh] = bar.outputExtent();
        const float barH = float(bar.barHeight());
        const float barW = float(bar.width());
        const float freeExtent = float(bar.freeEdgeExtent());
        const float baseShoulderR =
            (!config.floating && config.cornerRadius > 0) ? min(float(config.cornerRadius), min(barH, barW * 0.5f)) : 0.f;
        BarShoulderOcclusion shoulderOcc{};
        if (baseShoulderR > 0.f) {
            shoulderOcc = bar_shoulder::computeOcclusion(niri, &index, bar.outputName(), float(sw), float(sh), barH,
                                                         baseShoulderR, config.bottom);
            shoulderOcc.left |= niri.overviewOpen || bar.shoulderOverlayOccludedLeft() ||
                                host.controls.isLeftSidebarOpenOn(bar.targetOutput());
            shoulderOcc.right |= niri.overviewOpen || bar.shoulderOverlayOccludedRight() ||
                                 host.controls.isRightSidebarOpenOn(bar.targetOutput());
        }
        const float targetShoulderL = shoulderOcc.left ? 0.f : baseShoulderR;
        const float targetShoulderR = shoulderOcc.right ? 0.f : baseShoulderR;
        if (!shouldersInitialized) {
            shouldersInitialized = true;
            shoulderLeft.jump(targetShoulderL);
            shoulderRight.jump(targetShoulderR);
        } else {
            shoulderLeft.target(targetShoulderL);
            shoulderRight.target(targetShoulderR);
            const float durL = shoulderLeft.to < shoulderLeft.from ? medium : slowMs;
            const float durR = shoulderRight.to < shoulderRight.from ? medium : slowMs;
            moving |= shoulderLeft.advance(durL, reduce, Ease::OutQuint);
            moving |= shoulderRight.advance(durR, reduce, Ease::OutQuint);
        }
        if (fabsf(targetShoulderL - lastShoulderTargetL) > 0.01f ||
            fabsf(targetShoulderR - lastShoulderTargetR) > 0.01f) {
            lastShoulderTargetL = targetShoulderL;
            lastShoulderTargetR = targetShoulderR;
            trace("bar_shoulders", "output=%s base=%.1f left=%.1f right=%.1f occL=%d occR=%d",
                  bar.outputName().c_str(), baseShoulderR, targetShoulderL, targetShoulderR, shoulderOcc.left ? 1 : 0,
                  shoulderOcc.right ? 1 : 0);
        }
        const float revealScale = clamp(bar.reveal.progress, 0.f, 1.f);
        const float renderShoulderL = shoulderLeft.current * revealScale;
        const float renderShoulderR = shoulderRight.current * revealScale;
        if (barFillNode) {
            barFillNode->setParams(barH, renderShoulderL, renderShoulderR, config.bottom, barBgColor);
            const bool allowPassthrough = !config.floating && !bar.reveal.fullscreen && !bar.reveal.owned &&
                                          !niri.overviewOpen && bar.reveal.progress > 0.99f &&
                                          config.opacity < 0.999f &&
                                          (renderShoulderL > 0.01f || renderShoulderR > 0.01f);
            WallpaperBackdropSnapshot backdrop{};
            if (allowPassthrough && bar.wallpaperBackdropProvider())
                backdrop = bar.wallpaperBackdropProvider()();
            const float slideOffsetY = content ? (content->y() - float(bar.outerGlowOffsetY())) : 0.f;
            const float fillScreenX = float(config.margin);
            const float refH = (backdrop.valid && backdrop.screenH > 0.f) ? backdrop.screenH : float(sh);
            const float fillScreenY =
                (config.bottom ? (refH - float(bar.height())) : 0.f) + slideOffsetY;
            barFillNode->setPassthrough(allowPassthrough && backdrop.valid, fillScreenX, fillScreenY, backdrop);
        }
        if (rippleNode) {
            if (bar.reveal.progress <= 0.01f) {
                rippleNode->clear();
            } else {
                const float bleed = float(Bar::kOuterGlowBleed);
                const float ox = float(config.margin);
                const float oy = (config.bottom ? float(sh - config.margin - bar.barHeight()) : float(config.margin)) +
                                 (content ? content->y() - float(bar.outerGlowOffsetY()) : 0.f);
                moving |= rippleNode->sync(host.controls.ripple, bar.outputName(), ox, oy, float(sw), float(sh), 0.f,
                                           light, accentColor, micros(), 1.f, 1.f,
                                           0.f, config.bottom ? freeExtent : 0.f, barW, barH, bleed,
                                           renderShoulderL, renderShoulderR, config.bottom);
            }
        }
        if (edgeHint)
            edgeHint->setOpacity(bar.reveal.hintOpacity);
        auto selected = bar.revealed() ? hit() : Target{};
        const float hoverAlpha = host.controls.hostLook ? host.controls.hostLook->hoverWash.a
                                                        : (light ? 0x14 / 255.f : 0x18 / 255.f);
        for (auto &h : hits) {
            const bool isHovered = h.target == selected;
            const bool isPressed = pressed.kind != Target::None && h.target == pressed;
            h.level.target(isHovered ? 1 : 0);
            moving |= h.level.advance(fast, reduce);
            if (h.hover)
                h.hover->setOpacity(hoverAlpha * h.level.current);
            if (h.scaleNode) {
                const float targetScale = reduce ? 1.f
                                        : isPressed ? (h.iconHoverScale ? .95f : .985f)
                                        : (isHovered && h.iconHoverScale) ? 1.06f
                                                                          : 1.f;
                h.scaleT.target(targetScale);
                moving |= h.scaleT.advance(fast, reduce);
                h.scaleNode->setScale(h.scaleT.current);
            }
            moving |= h.pulse.draw(h.pulseX, 5, h.pulseW, max(16.f, float(config.height) - 10));
        }
        uint64_t hoveredWsId = 0;
        if (selected.kind == Target::Workspace) {
            hoveredWsId = selected.id;
        } else if (selected.kind == Target::Window) {
            if (auto wit = winToWs.find(selected.id); wit != winToWs.end())
                hoveredWsId = wit->second;
        }
        for (auto &cell : wsCells) {
            const bool hoveredCell = hoveredWsId != 0 && cell.id == hoveredWsId;
            cell.level.target(hoveredCell ? 1.f : 0.f);
            moving |= cell.level.advance(fast, reduce);
            float badgeOp = cell.active ? 1.f : 0.f;
            float cellX = cell.cellX, cellW = cell.cellW, badgeX = cell.badgeX;
            bool badgeMoving = false;
            if (auto bit = wsBadges.find(cell.id); bit != wsBadges.end()) {
                auto &ba = bit->second;
                const bool mo = ba.opacity.advance(medium, reduce, Ease::OutQuad);
                const bool mx = ba.x.advance(medium, reduce, Ease::OutQuad);
                const bool mcx = ba.cellX.advance(medium, reduce, Ease::OutQuad);
                const bool mcw = ba.cellW.advance(medium, reduce, Ease::OutQuad);
                moving |= mo || mx || mcx || mcw;
                badgeMoving = mx;
                badgeOp = ba.opacity.current;
                badgeX = mx ? ba.x.current : round(ba.x.current);
                cellX = mcx ? ba.cellX.current : round(ba.cellX.current);
                cellW = mcw ? ba.cellW.current : round(ba.cellW.current);
                if (cell.hover)
                    place(*cell.hover, cellX, 5, cellW, max(16.f, float(config.height) - 10));
                if (cell.activeBox) {
                    place(*cell.activeBox, badgeX, mid - 12.f, cell.badgeSlot, 24.f);
                    cell.activeBox->setOpacity(badgeOp);
                    cell.activeBox->setVisible(badgeOp > .01f);
                }
                if (cell.active && ba.pulse.bleed && ba.pulse.wash)
                    moving |= ba.pulse.draw(badgeX, mid - 12.f, cell.badgeSlot, 24.f, true, light);
            }
            if (cell.hover)
                cell.hover->setOpacity(hoverAlpha * cell.level.current);
            if (cell.badge) {
                const Color offInk = (cell.hover && hoveredCell) ? text : cell.inactiveColor;
                cell.badge->setColor(blendColor(offInk, cell.activeColor, badgeOp));
                const float lx = badgeX + cell.badgeSlot * 0.5f - cell.badgeHalfW;
                cell.badge->setPosition(badgeMoving ? lx : round(lx), cell.badgeY);
            }
        }
        for (auto *fade : {&activeIconFade, &mediaCoverFade}) {
            if (!fade->active)
                continue;
            const bool isMedia = (fade == &mediaCoverFade);
            const bool outFailed = fade->outImg && fade->outImg->loadState() == ImageLoadState::Failed;
            if (outFailed) {
                fade->outImg->setVisible(false);
                if (isMedia && fade->placeholder)
                    fade->placeholder->setVisible(true);
            }
            if (fade->waitingReady) {
                const auto st = fade->inImg ? fade->inImg->loadState() : ImageLoadState::Empty;
                if (st == ImageLoadState::Loading) {
                    if (fade->inImg)
                        fade->inImg->setOpacity(0.f);
                    if (fade->outImg && !outFailed)
                        fade->outImg->setOpacity(1.f);
                    if (fade->placeholder)
                        fade->placeholder->setOpacity((fade->outPlaceholder || outFailed) ? fade->placeholderBaseOp : 0.f);
                    continue;
                }
                if (st == ImageLoadState::Failed) {
                    fade->active = false;
                    fade->waitingReady = false;
                    fade->outgoing.clear();
                    fade->outPlaceholder = false;
                    if (fade->outImg)
                        fade->outImg->setVisible(false);
                    if (fade->inImg)
                        fade->inImg->setVisible(false);
                    if (fade->placeholder)
                        fade->placeholder->setOpacity(fade->placeholderBaseOp);
                    continue;
                }
                fade->waitingReady = false;
                fade->t.jump(0.f);
                fade->t.target(1.f);
            }
            const bool mf = fade->t.advance(medium, reduce, Ease::OutQuad);
            if (fade->outImg && !outFailed)
                fade->outImg->setOpacity(1.f - fade->t.current);
            if (fade->inImg)
                fade->inImg->setOpacity(fade->t.current);
            if (fade->placeholder) {
                const bool showPlaceholder = !fade->inImg || fade->outPlaceholder || outFailed;
                fade->placeholder->setVisible(showPlaceholder);
                if (showPlaceholder)
                    fade->placeholder->setOpacity(fade->placeholderBaseOp *
                                                  (fade->inImg ? (1.f - fade->t.current) : fade->t.current));
            }
            if (!mf) {
                fade->active = false;
                fade->outgoing.clear();
                fade->outPlaceholder = false;
                if (fade->outImg)
                    fade->outImg->setVisible(false);
                if (fade->placeholder && fade->inImg)
                    fade->placeholder->setVisible(false);
            } else {
                moving = true;
            }
        }
        if (activeFill) {
            const bool mActX = activeX.advance(medium, reduce, Ease::OutQuad);
            const bool mActW = activeWidth.advance(medium, reduce, Ease::OutQuad);
            moving |= mActX || mActW;
            place(*activeFill, mActX ? activeX.current : round(activeX.current), 5,
                  mActW ? activeWidth.current : round(activeWidth.current), bar.barHeight() - 10);
        }
        for (auto *sm : activeMotions) {
            if (!sm->clip)
                continue;
            const bool mx = sm->x.advance(medium, reduce, Ease::OutQuad);
            const bool mw = sm->w.advance(medium, reduce, Ease::OutQuad);
            moving |= mx || mw;
            const float sx = mx ? sm->x.current : round(sm->x.current);
            const float sw = mw ? sm->w.current : round(sm->w.current);
            place(*sm->clip, sx, 0.f, max(1.f, sw), float(bar.barHeight()));
            if (!sm->inner) {
                sm->clip->setClipChildren(wsOverflow || mx || mw);
                continue;
            }
            sm->clip->setClipChildren(sm->clipElastic && (mx || mw || slotHasSweep(sm->key)));
            sm->inner->setPosition(-round(sm->targetX), 0.f);
            if (sm->key == "media" && spectrumView.mounted()) {
                if (auto *band = spectrumView.rootNode())
                    band->setSize(max(1.f, sw - mediaBandOffsetX - mediaBandRightPad), band->height());
            }
        }
        if (wsViewportNode && wsScrollInner) {
            // Note: keep clipped hit rects in sync with the animated scroll offset.
            const float curVpX = wsSlotMotion ? wsSlotMotion->x.current : wsViewportNode->x();
            const float curVpW = max(1.f, wsSlotMotion ? wsSlotMotion->w.current : wsAllocatedW);
            const float maxScrollX = max(0.f, wsStripW - curVpW);
            wsScrollTarget = wsOverflow ? clamp(wsActiveScrollTarget + wsManualScrollDelta, 0.f, maxScrollX) : 0.f;
            wsScrollX.target(wsScrollTarget);
            const bool mScroll = wsScrollX.advance(medium, reduce, Ease::OutQuint);
            moving |= mScroll;
            const float curScroll = wsScrollX.current;
            wsScrollInner->setPosition(mScroll ? -curScroll : -round(curScroll), 0.f);
            const float cueW = curVpW < 96.f ? 12.f : 18.f;
            const float chevSz = curVpW < 96.f ? 10.f : 12.f;
            const bool showLeft = wsOverflow && curScroll > 1.f;
            const bool showRight = wsOverflow && curScroll < maxScrollX - 1.f;
            wsLeftCueT.target(showLeft ? 1.f : 0.f);
            wsRightCueT.target(showRight ? 1.f : 0.f);
            moving |= wsLeftCueT.advance(fast, reduce, Ease::OutQuad);
            moving |= wsRightCueT.advance(fast, reduce, Ease::OutQuad);
            if (wsLeftCueNode) {
                place(*wsLeftCueNode, 0.f, 0.f, cueW, float(bar.barHeight()));
                if (wsLeftCueGrad)
                    wsLeftCueGrad->setSize(cueW, float(bar.barHeight()));
                if (wsLeftChevron) {
                    wsLeftChevron->setSize(chevSz, chevSz);
                    wsLeftChevron->setPosition(1.f, round(mid - chevSz * 0.5f));
                }
                wsLeftCueNode->setOpacity(wsLeftCueT.current);
                wsLeftCueNode->setVisible(wsLeftCueT.current > 0.01f);
            }
            if (wsRightCueNode) {
                const float rx = max(0.f, curVpW - cueW);
                place(*wsRightCueNode, rx, 0.f, cueW, float(bar.barHeight()));
                if (wsRightCueGrad)
                    wsRightCueGrad->setSize(cueW, float(bar.barHeight()));
                if (wsRightChevron) {
                    wsRightChevron->setSize(chevSz, chevSz);
                    wsRightChevron->setPosition(round(max(0.f, cueW - chevSz - 1.f)), round(mid - chevSz * 0.5f));
                }
                wsRightCueNode->setOpacity(wsRightCueT.current);
                wsRightCueNode->setVisible(wsRightCueT.current > 0.01f);
            }
            if (wsLeftCueHitIdx != string::npos && wsLeftCueHitIdx < hits.size()) {
                hits[wsLeftCueHitIdx].x = curVpX;
                hits[wsLeftCueHitIdx].width = showLeft ? cueW : 0.f;
                const bool hov = selected.kind == Target::WsScroll && selected.id == 0;
                if (wsLeftChevron)
                    wsLeftChevron->setForegroundTint(fixedColorSpec(hov ? accentColor : sub));
            }
            if (wsRightCueHitIdx != string::npos && wsRightCueHitIdx < hits.size()) {
                hits[wsRightCueHitIdx].x = curVpX + max(0.f, curVpW - cueW);
                hits[wsRightCueHitIdx].width = showRight ? cueW : 0.f;
                const bool hov = selected.kind == Target::WsScroll && selected.id == 1;
                if (wsRightChevron)
                    wsRightChevron->setForegroundTint(fixedColorSpec(hov ? accentColor : sub));
            }
            for (auto &h : hits) {
                if (!h.inWsViewport)
                    continue;
                const float l = max(curVpX, curVpX + h.wsLocalX - curScroll);
                const float ri = min(curVpX + curVpW, curVpX + h.wsLocalX + h.wsLocalW - curScroll);
                h.x = l;
                h.width = max(0.f, ri - l);
            }
        }
        for (auto &[id, st] : wsIcons) {
            if (!st.node)
                continue;
            const float targetOp =
                id == activeWindow ? 1.f : (selected.kind == Target::Window && selected.id == id ? .92f : .72f);
            st.opacity.target(targetOp);
            const bool mx = st.x.advance(medium, reduce, Ease::OutQuad);
            const bool ms = st.scale.advance(medium, reduce, Ease::OutQuad);
            const bool mo = st.opacity.advance(medium, reduce, Ease::OutQuad);
            moving |= mx || ms || mo;
            st.node->setPosition(mx ? st.x.current : round(st.x.current), mid - 10);
            st.node->setScale(st.scale.current);
            st.node->setOpacity(st.opacity.current);
        }
        for (auto it = retiringWsIcons.begin(); it != retiringWsIcons.end();) {
            const bool ms = it->scale.advance(medium, reduce, Ease::OutQuad);
            const bool mo = it->opacity.advance(medium, reduce, Ease::OutQuad);
            if (it->node) {
                float gx = it->x.current;
                bool gMoving = false;
                if (auto bit = wsBadges.find(it->wsId); bit != wsBadges.end()) {
                    gx = bit->second.x.current + it->badgeOffsetX;
                    gMoving = bit->second.x.current != bit->second.x.to;
                }
                it->node->setPosition(gMoving ? gx : round(gx), mid - 10);
                it->node->setScale(it->scale.current);
                it->node->setOpacity(it->opacity.current);
            }
            if (!ms && !mo) {
                if (it->node) {
                    Node *owner = it->parent ? it->parent : content;
                    if (owner)
                        owner->removeChild(it->node);
                }
                it = retiringWsIcons.erase(it);
            } else {
                moving = true;
                ++it;
            }
        }
        const long long nowMicros = micros();
        for (auto &[k, m] : marquees) {
            if (!m.label || reduce)
                continue;
            if (m.sweeping) {
                moving |= advanceMarqueeSweep(m, nowMicros);
                if (m.sweeping)
                    continue;
            }
            if (!m.active)
                continue;
            const float off = marqueeOffset(m, nowMicros);
            m.lastOffset = off;
            m.label->setPosition(-off, m.baseY);
            moving = true;
        }
        if (underline) {
            if (markerTargetWinId) {
                auto bIt = wsBadges.find(markerTargetWsId);
                auto wIt = wsIcons.find(markerTargetWinId);
                if (markerUseDest && bIt != wsBadges.end())
                    marker.target(markerKey, bIt->second.x.current + markerTargetRelX - 3.f, reduce || !marker.placed);
                else if (wIt != wsIcons.end())
                    marker.target(markerKey, wIt->second.x.current - 3.f, reduce || !marker.placed);
            } else if (markerTargetWsId) {
                if (auto bIt = wsBadges.find(markerTargetWsId); bIt != wsBadges.end())
                    marker.target(markerKey, bIt->second.x.current + markerTargetRelX - 3.f, reduce || !marker.placed);
            }
            moving |= marker.paint(*underline, bar.barHeight() - 9, 26, 3, false, light);
            if (!marker.start)
                markerUseDest = false;
        }
        auto &controls = host.controls;
        if (controls.spectrum) {
            auto &sp = *controls.spectrum;
            const auto &lookOpt = host.controls.hostLook;
            const Look effLook =
                lookOpt.value_or(lazer::fallbackLook(light, config.flashGlow && !controls.suppressEffects));
            const Color accentColor = effLook.accent;
            const Color flashWash = effLook.tick;
            const bool glowEnabled =
                !controls.suppressEffects && (lookOpt ? lookOpt->halo.a > 0.f : config.flashGlow);
            const Color surface = controls.themeAdapt && controls.themeSurface
                                      ? *controls.themeSurface
                                      : (light ? barLight : barDark);
            const Color beatTrackWash = lazer::barBeatTrackWash(effLook);
            const Color tickWash = lazer::barTickWash(effLook);
            const bool hasMedia = controls.mediaView().has;
            const bool spectrumEnabled = config.showAudioSpectrum && !controls.suppressSpectrum && hasMedia;
            if (spectrumView.mounted()) {
                if (sp.beatSerial() != spectrumBeat) {
                    spectrumBeat = sp.beatSerial();
                    if (spectrumEnabled)
                        spectrumView.triggerWave(micros(), clamp(float(sp.waveDurationMs()), 240.f, 1200.f));
                }
                SpectrumParams params;
                params.visible = spectrumEnabled;
                params.barColor = light ? withAlpha(accentColor, .54f) : withAlpha(accentColor, .72f);
                params.waveColor = flashWash;
                params.waveStrength = light ? 1.f : .55f;
                params.glowColor = spectrumGlowFor(accentColor, surface, light, glowEnabled);
                params.edgeAlpha = light ? 1.f : .7f;
                const bool needs = spectrumView.update(sp, params);
                moving |= needs || (spectrumEnabled && (!sp.idle() || sp.pulse() > .001f));
            } else {
                spectrumBeat = sp.beatSerial();
            }
            if (progressTrack && progressBeatWash && progressFill && progressTick && progressGlow) {
                const Color fillGlow = spectrumGlowFor(accentColor, surface, light, glowEnabled);
                const Color glowFill = withAlpha(fillGlow, fillGlow.a * lazer::flashGlowEdge(light));
                if (!progressColorsSet || progressAccent != accentColor || progressTrackColor != withAlpha(text, .14f) ||
                    progressBeatColor != beatTrackWash || progressTickColor != tickWash) {
                    progressColorsSet = true;
                    progressAccent = accentColor;
                    progressTrackColor = withAlpha(text, .14f);
                    progressBeatColor = beatTrackWash;
                    progressTickColor = tickWash;
                    progressTrack->setFill(progressTrackColor);
                    progressBeatWash->setFill(beatTrackWash);
                    progressFill->setFill(accentColor);
                    progressTick->setFill(tickWash);
                }
                if (!progressGlowSet || progressGlowFill != glowFill) {
                    progressGlowSet = true;
                    progressGlowFill = glowFill;
                    RoundedRectStyle style{};
                    style.fill = glowFill;
                    style.radius = 1.5f;
                    style.softness = lazer::kIndicatorGlowSpread;
                    style.outerShadow = true;
                    style.linearGlow = true;
                    progressGlow->setStyle(style);
                }
                auto p = controls.player();
                const float progress =
                    p && p->length > 0 ? clamp(float(p->position) / float(p->length), 0.f, 1.f) : 0.f;
                const float trackX = progressTrack->x(), trackTop = progressTrack->y();
                const float trackH = progressTrack->height();
                const float fillH = trackH * progress;
                const float fillY = trackTop + trackH - fillH;
                place(*progressFill, trackX, fillY, 3.f, fillH);
                progressFill->setVisible(fillH > .01f);
                place(*progressGlow, trackX, fillY, 3.f, fillH);
                place(*progressTick, trackX, fillY, 3.f, fillH);
                const float pulse = sp.pulse();
                const float glowOp = reduce ? 0.f : spectrumBeatGlow(pulse);
                const float beatOp = reduce ? 0.f : min(1.f, pulse * .3f * 1.6f);
                const float tickOp = reduce ? 0.f : min(1.f, pulse * .3f * 1.8f * lazer::barTickGain(light));
                progressGlow->setOpacity(glowOp);
                progressGlow->setVisible(glowOp > .01f && fillH > .01f);
                progressBeatWash->setOpacity(beatOp);
                progressBeatWash->setVisible(beatOp > .01f);
                progressTick->setOpacity(tickOp);
                progressTick->setVisible(tickOp > .01f && fillH > .01f);
            }
        }
        moving |= advanceClock();
        bar.requestRedraw();
    }
    void pointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        const float distance = config.bottom ? float(bar.height()) - e.sy : e.sy;
        if (e.type == P::Enter)
            bar.onPointerEnter(distance);
        else if (e.type == P::Motion)
            bar.onPointerMove(distance);
        else if (e.type == P::Leave)
            bar.onPointerLeave();
        if (!bar.revealed()) {
            pointerX = -1;
            pressed = {};
            if (e.type == P::Enter || e.type == P::Motion || e.type == P::Leave)
                host.controls.hover({}, 0, bar.targetOutput());
            bar.requestUpdate();
            return;
        }
        pointerX = e.type == P::Leave ? -1 : e.sx;
        Target t = hit();
        if (e.type == P::Leave) {
            pressed = {};
            if (layoutDrag.active) {
                layoutDrag = {};
                bar.requestUpdate();
            }
        }
        float anchor = pointerX;
        for (auto &h : hits)
            if (h.target == t)
                anchor = h.x + h.width / 2;
        if (!host.layoutMode && (e.type == P::Enter || e.type == P::Motion || e.type == P::Leave))
            host.controls.hover(t.control, anchor, bar.targetOutput());
        if (!host.layoutMode && e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL && t.kind == Target::Popup)
            host.controls.wheel(t.control, e);
        if (e.type == P::Button && e.button == BTN_RIGHT &&
            (host.layoutMode || !(t.kind == Target::Popup && t.control.type == Control::Item))) {
            if (!e.pressed && !host.controls.suppressed) {
                Control ctx{Control::Context};
                bool matched = false;
                for (const auto &sb : slotBounds) {
                    if (pointerX >= sb.x && pointerX < sb.x + sb.width) {
                        ctx.key = sb.key;
                        ctx.instanceKey = sb.instanceKey;
                        ctx.section = sb.section;
                        ctx.index = sb.index;
                        matched = true;
                        break;
                    }
                }
                if (!matched) {
                    ctx.section = sectionAtX(pointerX);
                    ctx.index = -1;
                }
                host.controls.click(ctx, pointerX, BTN_RIGHT, bar.targetOutput());
            }
            layoutDrag = {};
            pressed = {};
        } else if (host.layoutMode && e.type == P::Button && e.button == BTN_LEFT) {
            if (e.pressed) {
                for (const auto &sb : slotBounds) {
                    if (pointerX >= sb.x && pointerX < sb.x + sb.width) {
                        layoutDrag = {};
                        layoutDrag.active = true;
                        layoutDrag.instanceKey = sb.instanceKey;
                        layoutDrag.widgetId = sb.key;
                        layoutDrag.srcSection = sb.section;
                        layoutDrag.srcIndex = sb.index;
                        updateLayoutDrag(pointerX);
                        trace("bar_drag_start", "key=%s section=%d index=%d", sb.instanceKey.c_str(), sb.section,
                              sb.index);
                        break;
                    }
                }
            } else if (layoutDrag.active) {
                updateLayoutDrag(pointerX);
                const string key = layoutDrag.instanceKey;
                const int dstSec = layoutDrag.ghostSection;
                const int dstIdx = layoutDrag.ghostIndex;
                const bool changed = dstSec >= 0 && dstIdx >= 0 &&
                                     (dstSec != layoutDrag.srcSection || dstIdx != layoutDrag.srcIndex);
                trace("bar_drag_end", "key=%s src=%d:%d dst=%d:%d changed=%d", key.c_str(), layoutDrag.srcSection,
                      layoutDrag.srcIndex, dstSec, dstIdx, changed ? 1 : 0);
                layoutDrag = {};
                if (changed && host.onMoveWidget)
                    host.onMoveWidget(key, dstSec, dstIdx);
            }
            pressed = {};
        } else if (host.layoutMode && e.type == P::Motion && layoutDrag.active) {
            updateLayoutDrag(pointerX);
        } else if (e.type == P::Button && (e.button == BTN_LEFT || t.kind == Target::Popup)) {
            if (e.pressed)
                pressed = t;
            else {
                if (pressed == t && !host.controls.suppressed)
                    host.controls.click(t.control, anchor, e.button, bar.targetOutput());
                if (pressed == t && t.kind != Target::None) {
                    flash = t;
                    flashStart = micros();
                    if (t.kind != Target::WsScroll)
                        for (auto &h : hits)
                            if (h.target == t)
                                h.pulse.restart(reduce);
                    if (t.kind == Target::Launcher)
                        bar.toggle = true;
                    if (t.kind == Target::WsScroll)
                        nudgeWorkspaceScroll(t.id ? 1 : -1);
                    if (t.kind == Target::Workspace)
                        niri.focusWorkspace(t.id);
                    if (t.kind == Target::Window)
                        niri.focusWindow(t.id);
                }
                pressed = {};
            }
        }
        if (e.type == P::Axis && wsOverflow &&
            (t.kind == Target::Workspace || t.kind == Target::Window || t.kind == Target::WsScroll) &&
            elapsed(wheel) >= 120) {
            const auto delta = e.axisValue120 ? e.axisValue120 : e.axisValue;
            if (delta && (e.axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL || t.kind == Target::WsScroll)) {
                wheel = micros();
                nudgeWorkspaceScroll(delta > 0 ? 1 : -1);
            }
        }
        if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL &&
            (t.kind == Target::Workspace || t.kind == Target::Window) && elapsed(wheel) >= 120) {
            auto delta = e.axisValue120 ? e.axisValue120 : e.axisValue;
            auto it = ranges::find(niri.workspaces, true, &Niri::Workspace::focused);
            if (it != niri.workspaces.end() && delta) {
                for (auto &ws : niri.workspaces)
                    if (ws.output == it->output && ws.index == it->index + (delta > 0 ? 1 : -1)) {
                        wheel = micros();
                        niri.focusWorkspace(ws.id);
                        break;
                    }
            }
        }
        bar.requestUpdate();
    }
};

BarHost::BarHost(WaylandConnection &w, RenderContext &r, AppIndex &apps, bool managed)
    : settings(BarSettings::load(managed)), controls(w, r, settings, apps) {}

void BarHost::setLayoutMode(bool enabled) {
    if (layoutMode == enabled)
        return;
    layoutMode = enabled;
    trace("bar_layout_mode", "enabled=%d", layoutMode ? 1 : 0);
    if (onLayoutModeChanged)
        onLayoutModeChanged();
}

bool BarHost::hasBluetooth() const {
    return settings.managed && ranges::any_of(settings.sections, [](const auto &items) {
        return ranges::find(items, "bluetooth") != items.end();
    });
}

bool BarHost::updateBluetooth(string_view data) {
    int state, signal, charge;
    auto number = [&](int &value, bool last = false) {
        auto end = data.data() + data.size();
        auto [ptr, ec] = from_chars(data.data(), end, value);
        if (ec != errc{} || (last ? ptr != end : ptr == end || *ptr != ':'))
            return false;
        if (!last)
            data.remove_prefix(ptr - data.data() + 1);
        return true;
    };
    if (!hasBluetooth() || !number(state) || !number(signal) || !number(charge, true) ||
        state < 0 || state > 2 || signal < 0 || signal > 100 || charge < -1 || charge > 100)
        return false;
    controls.bluetoothState = state;
    controls.bluetoothSignal = state == 2 ? signal : 0;
    controls.bluetoothCharge = state == 2 ? charge : -1;
    trace("bluetooth_state", "state=%d signal=%d charge=%d", state, signal, charge);
    return true;
}

bool BarHost::reconfigure(string_view body, bool &moved, bool &sectionsChanged, bool &visualChanged) {
    const bool bluetooth = hasBluetooth();
    const auto oldHeight = settings.height, oldMargin = settings.margin;
    const bool oldBottom = settings.bottom, oldFloating = settings.floating;
    const auto oldCornerRadius = settings.cornerRadius;
    const auto oldOpacity = settings.opacity;
    const bool oldSeconds = settings.seconds, oldShowDate = settings.showDate;
    const bool oldShowActiveIcon = settings.showActiveIcon, oldShowBatteryState = settings.showBatteryState;
    const int oldActiveMaxWidth = settings.activeMaxWidth;
    const auto oldBrightnessReadout = settings.brightnessReadout;
    const auto oldVolumeReadout = settings.volumeReadout;
    const bool oldShowSpectrum = settings.showAudioSpectrum;
    const int oldMediaMinWidth = settings.mediaMinWidth;
    const auto oldClockTimeFormat = settings.clockTimeFormat, oldClockDateFormat = settings.clockDateFormat;
    const bool oldClockRolling = settings.clockRolling, oldClockHasSeconds = settings.clockHasSeconds;
    const auto oldMonoFontFamily = settings.monoFontFamily;
    const float oldMonoFontScale = settings.monoFontScale;
    const auto oldUiFontFamily = settings.uiFontFamily;
    const float oldUiFontScale = settings.uiFontScale;
    const auto oldSections = settings.sections;
    const auto oldInstanceKeys = settings.instanceKeys;
    const auto oldDividerAlphas = settings.dividerAlphas;
    const auto oldDividerColors = settings.dividerColors;
    const auto oldInstanceStyles = settings.instanceStyles;
    const bool oldNetworkTraffic = settings.networkShowTraffic;
    const bool oldTranslated = settings.preferTranslatedLyrics;
    const auto oldDesktopLabel = settings.activeDesktopLabel;
    auto freeExtentFor = [](const BarSettings &s) {
        const int maxShoulder = (!s.floating && s.cornerRadius > 0) ? min(s.cornerRadius, s.height) : 0;
        return Bar::kOuterGlowBleed + max(Bar::kDefaultShoulderAllowance, maxShoulder);
    };
    const int oldFreeExtent = freeExtentFor(settings);
    if (!settings.applyLayout(body))
        return false;
    moved = oldHeight != settings.height || oldBottom != settings.bottom || oldMargin != settings.margin ||
            oldFreeExtent != freeExtentFor(settings);
    sectionsChanged = oldSections != settings.sections || oldInstanceKeys != settings.instanceKeys;
    visualChanged = oldFloating != settings.floating || oldCornerRadius != settings.cornerRadius ||
                    fabs(oldOpacity - settings.opacity) > 0.001f || oldSeconds != settings.seconds ||
                    oldShowDate != settings.showDate || oldShowActiveIcon != settings.showActiveIcon ||
                    oldActiveMaxWidth != settings.activeMaxWidth || oldShowBatteryState != settings.showBatteryState ||
                    oldBrightnessReadout != settings.brightnessReadout ||
                    oldVolumeReadout != settings.volumeReadout ||
                    oldShowSpectrum != settings.showAudioSpectrum || oldMediaMinWidth != settings.mediaMinWidth ||
                    oldDividerAlphas != settings.dividerAlphas || oldDividerColors != settings.dividerColors ||
                    oldInstanceStyles != settings.instanceStyles ||
                    oldNetworkTraffic != settings.networkShowTraffic ||
                    oldTranslated != settings.preferTranslatedLyrics ||
                    oldDesktopLabel != settings.activeDesktopLabel ||
                    oldClockTimeFormat != settings.clockTimeFormat || oldClockDateFormat != settings.clockDateFormat ||
                    oldClockRolling != settings.clockRolling || oldClockHasSeconds != settings.clockHasSeconds ||
                    oldMonoFontFamily != settings.monoFontFamily ||
                    fabs(oldMonoFontScale - settings.monoFontScale) > 0.001f ||
                    oldUiFontFamily != settings.uiFontFamily ||
                    fabs(oldUiFontScale - settings.uiFontScale) > 0.001f;
    if (!moved && !sectionsChanged && !visualChanged)
        return true;
    if (moved || sectionsChanged)
        controls.dismiss(true);
    if (sectionsChanged) {
        controls.syncSources();
        source.configure(settings);
        if (bluetooth != hasBluetooth()) {
            controls.bluetoothState = controls.bluetoothSignal = 0;
            controls.bluetoothCharge = -1;
            puts(hasBluetooth() ? "bluetooth:1" : "bluetooth:0");
            fflush(stdout);
        }
    }
    controls.syncSpectrum();
    trace("bar_layout", "height=%d bottom=%d margin=%d floating=%d corner=%d opacity=%.2f groups=%zu/%zu/%zu",
          settings.height, settings.bottom, settings.margin, settings.floating, settings.cornerRadius, settings.opacity,
          settings.sections[0].size(), settings.sections[1].size(), settings.sections[2].size());
    return true;
}

bool BarHost::applyStandalone(const BarSettings &nextInput, bool &moved, bool &sectionsChanged, bool &visualChanged) {
    BarSettings next = nextInput;
    next.managed = false;
    next.notifications.claimBus = true;
    const auto oldHeight = settings.height, oldMargin = settings.margin;
    const bool oldBottom = settings.bottom, oldFloating = settings.floating;
    const auto oldCornerRadius = settings.cornerRadius;
    const auto oldOpacity = settings.opacity;
    const bool oldSeconds = settings.seconds, oldShowDate = settings.showDate;
    const bool oldShowActiveIcon = settings.showActiveIcon, oldShowBatteryState = settings.showBatteryState;
    const int oldActiveMaxWidth = settings.activeMaxWidth;
    const auto oldBrightnessReadout = settings.brightnessReadout;
    const auto oldVolumeReadout = settings.volumeReadout;
    const bool oldShowSpectrum = settings.showAudioSpectrum;
    const int oldMediaMinWidth = settings.mediaMinWidth;
    const auto oldClockTimeFormat = settings.clockTimeFormat, oldClockDateFormat = settings.clockDateFormat;
    const bool oldClockRolling = settings.clockRolling, oldClockHasSeconds = settings.clockHasSeconds;
    const auto oldMonoFontFamily = settings.monoFontFamily;
    const float oldMonoFontScale = settings.monoFontScale;
    const auto oldUiFontFamily = settings.uiFontFamily;
    const float oldUiFontScale = settings.uiFontScale;
    const auto oldSections = settings.sections;
    const auto oldInstanceKeys = settings.instanceKeys;
    const auto oldDividerAlphas = settings.dividerAlphas;
    const auto oldDividerColors = settings.dividerColors;
    const auto oldInstanceStyles = settings.instanceStyles;
    const bool oldNetworkTraffic = settings.networkShowTraffic;
    const bool oldTranslated = settings.preferTranslatedLyrics;
    const auto oldDesktopLabel = settings.activeDesktopLabel;
    const auto oldNotifications = settings.notifications;
    const auto oldPinnedTrayKeys = settings.pinnedTrayKeys;
    const bool oldRipplePulse = settings.ripplePulse;
    auto freeExtentFor = [](const BarSettings &s) {
        const int maxShoulder = (!s.floating && s.cornerRadius > 0) ? min(s.cornerRadius, s.height) : 0;
        return Bar::kOuterGlowBleed + max(Bar::kDefaultShoulderAllowance, maxShoulder);
    };
    const int oldFreeExtent = freeExtentFor(settings);
    settings = std::move(next);
    moved = oldHeight != settings.height || oldBottom != settings.bottom || oldMargin != settings.margin ||
            oldFreeExtent != freeExtentFor(settings);
    sectionsChanged = oldSections != settings.sections || oldInstanceKeys != settings.instanceKeys;
    visualChanged = oldFloating != settings.floating || oldCornerRadius != settings.cornerRadius ||
                    fabs(oldOpacity - settings.opacity) > 0.001f || oldSeconds != settings.seconds ||
                    oldShowDate != settings.showDate || oldShowActiveIcon != settings.showActiveIcon ||
                    oldActiveMaxWidth != settings.activeMaxWidth || oldShowBatteryState != settings.showBatteryState ||
                    oldBrightnessReadout != settings.brightnessReadout ||
                    oldVolumeReadout != settings.volumeReadout ||
                    oldShowSpectrum != settings.showAudioSpectrum || oldMediaMinWidth != settings.mediaMinWidth ||
                    oldDividerAlphas != settings.dividerAlphas || oldDividerColors != settings.dividerColors ||
                    oldInstanceStyles != settings.instanceStyles ||
                    oldNetworkTraffic != settings.networkShowTraffic ||
                    oldTranslated != settings.preferTranslatedLyrics ||
                    oldDesktopLabel != settings.activeDesktopLabel ||
                    oldClockTimeFormat != settings.clockTimeFormat || oldClockDateFormat != settings.clockDateFormat ||
                    oldClockRolling != settings.clockRolling || oldClockHasSeconds != settings.clockHasSeconds ||
                    oldMonoFontFamily != settings.monoFontFamily ||
                    fabs(oldMonoFontScale - settings.monoFontScale) > 0.001f ||
                    oldUiFontFamily != settings.uiFontFamily ||
                    fabs(oldUiFontScale - settings.uiFontScale) > 0.001f ||
                    oldRipplePulse != settings.ripplePulse ||
                    oldPinnedTrayKeys != settings.pinnedTrayKeys;
    const auto &n = settings.notifications;
    if (oldNotifications.dnd != n.dnd || oldNotifications.maxVisible != n.maxVisible ||
        oldNotifications.timeoutLow != n.timeoutLow || oldNotifications.timeout != n.timeout ||
        oldNotifications.timeoutCritical != n.timeoutCritical) {
        controls.notices->configure(n);
        visualChanged = true;
    }
    if (moved || sectionsChanged) {
        if (moved || !controls.keepContextOpen())
            controls.dismissPopups(false);
        else
            controls.syncContextAfterLayout();
    }
    if (sectionsChanged) {
        controls.syncSources();
        source.configure(settings);
    }
    controls.syncSpectrum();
    if (moved || sectionsChanged || visualChanged) {
        controls.refresh();
        trace("bar_layout", "height=%d bottom=%d margin=%d floating=%d corner=%d opacity=%.2f groups=%zu/%zu/%zu",
              settings.height, settings.bottom, settings.margin, settings.floating, settings.cornerRadius,
              settings.opacity, settings.sections[0].size(), settings.sections[1].size(),
              settings.sections[2].size());
    }
    return true;
}

bool BarHost::tick() {
    if (micros() >= nextSample) {
        latestStatus = source.read();
        nextSample = micros() + 1000000 - g_get_real_time() % 1000000;
    }
    return controls.tick();
}

int BarHost::timeoutMs() const {
    int t = max(0LL, (nextSample - micros() + 999) / 1000), p = controls.timeoutMs();
    return p < 0 ? t : min(t, p);
}

pair<int, int> Bar::outputExtent() const {
    if (targetOutput_) {
        if (const auto *out = m_connection.findOutputByWl(targetOutput_);
            out && out->logicalWidth > 0 && out->logicalHeight > 0)
            return {out->logicalWidth, out->logicalHeight};
    }
    if (!m_connection.outputs().empty()) {
        const auto &o = m_connection.outputs().front();
        if (o.logicalWidth > 0 && o.logicalHeight > 0)
            return {o.logicalWidth, o.logicalHeight};
    }
    return {int(width()), 720};
}

bool Bar::reduceMotion() const {
    return host.controls.hostLook ? host.controls.hostLook->reduce : reducedMotion();
}

void Bar::setOutputName(string name) {
    if (name.empty() || output_ == name)
        return;
    output_ = std::move(name);
    trace("bar_output", "name=%s", output_.c_str());
    scene->dirty = true;
    if (onOutput)
        onOutput();
    requestUpdate();
}

void Bar::logReveal(const char *reason) const {
    trace("bar_reveal",
          "output=%s reason=%s enabled=%d fullscreen=%d owned=%d pinned=%d revealed=%d armed=%d hovered=%d progress=%.3f",
          output_.c_str(), reason, reveal.enabled, reveal.fullscreen, reveal.owned, reveal.pinned, reveal.revealed,
          reveal.armed, reveal.hovered, reveal.progress);
}

void Bar::syncInputRegion(bool force) {
    if (!m_surface || width() == 0 || height() == 0)
        return;
    const RegionKey next{width(), height(), host.settings.bottom, reveal.claimsFullRegion(), reveal.owned, true};
    if (!force && inputRegion == next)
        return;
    inputRegion = next;
    vector<InputRect> rects;
    if (!next.owned) {
        int w = int(next.width);
        int barH = min(int(next.height), host.settings.height);
        int barY = next.bottom ? max(0, int(next.height) - barH) : 0;
        if (next.full) {
            rects.push_back({0, barY, w, barH});
        } else {
            int strip = min(FullscreenReveal::stripHeight, barH);
            rects.push_back({0, next.bottom ? max(0, int(next.height) - strip) : 0, w, strip});
        }
    }
    setInputRegion(rects);
    trace("bar_input_region", "output=%s full=%d owned=%d bottom=%d w=%u h=%u rects=%zu", output_.c_str(), next.full,
          next.owned, next.bottom, next.width, next.height, rects.size());
}

void Bar::handleCollapse(bool collapsed, const char *reason) {
    if (collapsed) {
        if (host.controls.isOpenOn(targetOutput_))
            host.controls.dismiss(true);
        scene->clearPointer();
    }
    syncInputRegion();
    logReveal(reason);
    requestUpdate();
}

void Bar::syncPinned() {
    const bool next = hostPinned || panelPinned || host.layoutMode || host.controls.isOpenOn(targetOutput_);
    if (next == reveal.pinned)
        return;
    const bool collapsed = reveal.setPinned(next, reduceMotion());
    handleCollapse(collapsed, next ? "pin" : "unpin");
}

void Bar::setFullscreenState(bool enabled, bool fullscreen, bool pinnedByHost) {
    const bool reduce = reduceMotion();
    bool changed = false;
    bool collapsed = false;
    if (reveal.enabled != enabled) {
        collapsed |= reveal.setEnabled(enabled, reduce);
        changed = true;
    }
    if (reveal.fullscreen != fullscreen) {
        collapsed |= reveal.setFullscreen(fullscreen, reduce);
        changed = true;
    }
    if (hostPinned != pinnedByHost) {
        hostPinned = pinnedByHost;
        const bool nextPin = hostPinned || panelPinned || host.controls.isOpenOn(targetOutput_);
        if (nextPin != reveal.pinned) {
            collapsed |= reveal.setPinned(nextPin, reduce);
            changed = true;
        }
    }
    if (changed)
        handleCollapse(collapsed, "host");
}

void Bar::setLocalOverlayState(bool panelOpen, bool coverActive) {
    const bool reduce = reduceMotion();
    bool changed = false;
    bool collapsed = false;
    if (reveal.owned != coverActive) {
        collapsed |= reveal.setStanddown(coverActive, reduce);
        changed = true;
    }
    const bool nextPanelPin = panelOpen && !coverActive;
    if (panelPinned != nextPanelPin) {
        panelPinned = nextPanelPin;
        const bool nextPin = hostPinned || panelPinned || host.controls.isOpenOn(targetOutput_);
        if (nextPin != reveal.pinned) {
            collapsed |= reveal.setPinned(nextPin, reduce);
            changed = true;
        }
    }
    if (changed)
        handleCollapse(collapsed, coverActive ? "cover" : nextPanelPin ? "panel_open" : "panel_close");
}

void Bar::setShoulderOverlayOcclusion(bool left, bool right) {
    if (shoulderOverlayLeft == left && shoulderOverlayRight == right)
        return;
    shoulderOverlayLeft = left;
    shoulderOverlayRight = right;
    requestUpdate();
}

void Bar::setExclusiveReleased(bool released) {
    if (exclusiveReleased == released)
        return;
    exclusiveReleased = released;
    if (released) {
        reclaimHold = true;
        if (role && m_surface) {
            zwlr_layer_surface_v1_set_exclusive_zone(role, 0);
            wl_surface_commit(m_surface);
        }
    } else if (reclaimHold && reveal.progress >= 0.999f) {
        reclaimHold = false;
        if (role && m_surface) {
            zwlr_layer_surface_v1_set_exclusive_zone(role, host.settings.height);
            wl_surface_commit(m_surface);
        }
    }
}

void Bar::onPointerEnter(float distance) {
    syncPinned();
    const bool wasRevealed = reveal.revealed;
    const bool wasArmed = reveal.armed;
    reveal.pointerEnter(distance, reduceMotion());
    syncInputRegion();
    if (wasRevealed != reveal.revealed || wasArmed != reveal.armed)
        logReveal("enter");
}

void Bar::onPointerMove(float distance) {
    const bool wasArmed = reveal.armed;
    reveal.pointerMove(distance, reduceMotion());
    if (wasArmed != reveal.armed)
        logReveal("move");
}

void Bar::onPointerLeave() {
    syncPinned();
    const bool wasRevealed = reveal.revealed;
    const bool collapsed = reveal.pointerLeave(reduceMotion());
    if (collapsed) {
        if (host.controls.isOpenOn(targetOutput_))
            host.controls.dismiss(true);
        scene->clearPointer();
    }
    syncInputRegion();
    if (wasRevealed != reveal.revealed || collapsed)
        logReveal("leave");
}

void Bar::onLayoutChanged(bool moved) {
    scene->forgetTargets();
    if (moved) {
        reveal.forgetPointer();
        applyGeometry();
        syncInputRegion(true);
        if (m_surface)
            wl_surface_commit(m_surface);
    }
    syncPinned();
    invalidate();
}

void Bar::invalidate() {
    scene->dirty = true;
    requestUpdate();
}
void Bar::wakeRipple() { requestUpdate(); }
void Bar::triggerClockRollover(clock_easter::Tier tier) {
    if (scene)
        scene->onClockRollover(tier);
}
Bar::Bar(WaylandConnection &w, RenderContext &r, Niri &state, AppIndex &apps, BarHost &shared, wl_output *targetOutput,
         string outputName)
    : Surface(w), host(shared), targetOutput_(targetOutput), output_(std::move(outputName)),
      scene(make_unique<BarScene>(*this, shared, state, apps)) {
    reveal.enabled = host.settings.autoHideFullscreen;
    if (output_.empty() && targetOutput_) {
        if (const auto *out = w.findOutputByWl(targetOutput_); out && !out->connectorName.empty())
            output_ = out->connectorName;
    }
    if (output_.empty() && w.outputs().size() == 1 && !w.outputs().front().connectorName.empty())
        output_ = w.outputs().front().connectorName;
    setRenderContext(&r);
    setSceneRoot(&scene->root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) { scene->prepare(renderTarget().renderer()); });
    setConfigureCallback([this](uint32_t w, uint32_t h) {
        trace("bar_configure", "output=%s width=%u height=%u scale=%.3f bottom=%d margin=%d", output_.c_str(), w, h,
              effectiveBufferScale(), host.settings.bottom, host.settings.margin);
        scene->dirty = true;
        syncInputRegion(true);
        requestUpdate();
    });
    setScaleChangedCallback([this](float scale) {
        trace("bar_scale", "output=%s scale=%.3f", output_.c_str(), scale);
        scene->dirty = true;
        requestUpdate();
    });
    setOutputChangedCallback([this](wl_output *out) {
        if (targetOutput_ && out != targetOutput_)
            return;
        for (const auto &entry : m_connection.outputs()) {
            if (entry.output == out && !entry.connectorName.empty()) {
                setOutputName(entry.connectorName);
                break;
            }
        }
    });
}
bool Bar::initialize() {
    if (!createWlSurface())
        return false;
    role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, targetOutput_,
                                                 ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-bar");
    if (!role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *data, zwlr_layer_surface_v1 *role, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(role, serial);
            static_cast<Bar *>(data)->onConfigure(w, h);
        },
        [](void *data, zwlr_layer_surface_v1 *) { static_cast<Bar *>(data)->finished = true; }};
    zwlr_layer_surface_v1_add_listener(role, &listener, this);
    applyGeometry();
    setRunning(true);
    wl_surface_commit(m_surface);
    return true;
}
void Bar::applyGeometry() {
    if (!role)
        return;
    const auto &settings = host.settings;
    zwlr_layer_surface_v1_set_size(role, 0, settings.height + freeEdgeExtent());
    zwlr_layer_surface_v1_set_anchor(
        role, ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
                  (settings.bottom ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP));
    zwlr_layer_surface_v1_set_keyboard_interactivity(role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_set_exclusive_zone(role, (exclusiveReleased || reclaimHold) ? 0 : settings.height);
    int m = settings.margin;
    zwlr_layer_surface_v1_set_margin(role, settings.bottom ? 0 : m, m, settings.bottom ? m : 0, m);
}
Bar::~Bar() {
    setSceneRoot(nullptr);
    scene.reset();
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (role)
        zwlr_layer_surface_v1_destroy(role);
}
void Bar::onFrameCallbackDone() {
    if (!presented) {
        presented = true;
        trace("bar_frame_callback", "output=%s", output_.c_str());
    }
    if (scene->moving)
        requestUpdate();
}
void Bar::pointer(const PointerEvent &e) { scene->pointer(e); }
void Bar::tick() {
    scene->sample(host.latestStatus);
    syncPinned();
    const bool leftSide = host.controls.isLeftSidebarOpenOn(targetOutput_);
    const bool rightSide = host.controls.isRightSidebarOpenOn(targetOutput_);
    if (leftSide != lastLeftSidebarOpen || rightSide != lastRightSidebarOpen) {
        lastLeftSidebarOpen = leftSide;
        lastRightSidebarOpen = rightSide;
        requestUpdate();
    }
    if (reveal.tickIdle(micros(), reduceMotion()))
        handleCollapse(true, "idle");
    if (!exclusiveReleased && reclaimHold && reveal.progress >= 0.999f) {
        reclaimHold = false;
        if (role && m_surface) {
            zwlr_layer_surface_v1_set_exclusive_zone(role, host.settings.height);
            wl_surface_commit(m_surface);
        }
    }
    scene->sync();
}
int Bar::timeoutMs() const {
    const long long nowUs = micros();
    const int revMs = reveal.timeoutMs(nowUs);
    const int rdMs = scene->readoutTimeoutMs(nowUs);
    if (revMs < 0)
        return rdMs;
    if (rdMs < 0)
        return revMs;
    return min(revMs, rdMs);
}
