#pragma once

#include "palette.h"
#include "style.h"
#include <algorithm>
#include <array>
#include <cmath>

// Pure lock-screen theme snapshot, WCAG 3:1 clock ink solver, and staggered
// motion math mirroring modules/lock/LockSurfaceLogic.js + LazerTheme.qml.
namespace lock_theme {

struct Hsl {
    float h = 0.f;
    float s = 0.f;
    float l = 0.f;
};

inline Hsl rgbToHsl(Color c) {
    const float r = std::clamp(c.r, 0.f, 1.f);
    const float g = std::clamp(c.g, 0.f, 1.f);
    const float b = std::clamp(c.b, 0.f, 1.f);
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    const float l = (mx + mn) * 0.5f;
    const float d = mx - mn;
    if (d <= 1e-6f)
        return {0.f, 0.f, l};
    const float s = l > 0.5f ? d / std::max(1e-6f, 2.f - mx - mn) : d / std::max(1e-6f, mx + mn);
    float h = 0.f;
    if (mx == r)
        h = (g - b) / d + (g < b ? 6.f : 0.f);
    else if (mx == g)
        h = (b - r) / d + 2.f;
    else
        h = (r - g) / d + 4.f;
    h /= 6.f;
    return {h, std::clamp(s, 0.f, 1.f), std::clamp(l, 0.f, 1.f)};
}

inline Color hsla(float h, float s, float l, float a = 1.f) {
    h = std::fmod(std::fmod(h, 1.f) + 1.f, 1.f);
    s = std::clamp(s, 0.f, 1.f);
    l = std::clamp(l, 0.f, 1.f);
    if (s <= 1e-6f)
        return rgba(l, l, l, a);
    const float q = l < 0.5f ? l * (1.f + s) : l + s - l * s;
    const float p = 2.f * l - q;
    auto hue2rgb = [](float p0, float q0, float t) {
        if (t < 0.f)
            t += 1.f;
        if (t > 1.f)
            t -= 1.f;
        if (t < 1.f / 6.f)
            return p0 + (q0 - p0) * 6.f * t;
        if (t < 0.5f)
            return q0;
        if (t < 2.f / 3.f)
            return p0 + (q0 - p0) * (2.f / 3.f - t) * 6.f;
        return p0;
    };
    return rgba(hue2rgb(p, q, h + 1.f / 3.f), hue2rgb(p, q, h), hue2rgb(p, q, h - 1.f / 3.f), a);
}

inline Color mix(Color a, Color b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    return rgba(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}

inline float linearChannel(float v) {
    v = std::clamp(v, 0.f, 1.f);
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

inline float wcagLuminance(Color c) {
    return 0.2126f * linearChannel(c.r) + 0.7152f * linearChannel(c.g) + 0.0722f * linearChannel(c.b);
}

inline float contrastRatio(float l1, float l2) {
    return (std::max(l1, l2) + 0.05f) / (std::min(l1, l2) + 0.05f);
}

inline bool isNear(Color a, float r, float g, float b) {
    return std::fabs(a.r - r) <= 0.015f && std::fabs(a.g - g) <= 0.015f && std::fabs(a.b - b) <= 0.015f;
}

inline Color resolveAccent(Color candidate, bool hasCandidate) {
    const Color fallback = rgba(1.f, 0.4f, 0.667f, 1.f); // #FF66AA
    if (!hasCandidate || candidate.a < 0.5f)
        return fallback;
    if (candidate.r + candidate.g + candidate.b <= 0.02f)
        return fallback;
    // Reject built-in violet fallbacks (#765BFF and #C8BFFF).
    if (isNear(candidate, 0.463f, 0.357f, 1.f) || isNear(candidate, 0.784f, 0.749f, 1.f))
        return fallback;
    return rgba(candidate.r, candidate.g, candidate.b, 1.f);
}

inline std::pair<float, float> inkHueSaturation(Color accent) {
    if (accent.a < 0.5f)
        return {0.93f, 0.65f};
    const Hsl hsl = rgbToHsl(accent);
    if (hsl.s < 0.08f)
        return {0.93f, 0.65f};
    return {hsl.h, std::clamp(hsl.s, 0.42f, 0.86f)};
}

inline Color readableThemeColor(Color accent, bool light) {
    const auto [h, s] = inkHueSaturation(accent);
    return hsla(h, s, light ? 0.28f : 0.76f, 1.f);
}

inline Color readableTextColor(Color accent, bool light) {
    const auto [h, s] = inkHueSaturation(accent);
    return hsla(h, s, light ? 0.16f : 0.90f, 1.f);
}

// WCAG 3:1 solver mirroring LockSurfaceLogic.js::clockThemeColor.
inline Color clockThemeColor(Color accent, float backgroundLuminance, bool lightScheme) {
    constexpr float kTarget = 3.0f;
    constexpr float kSatBoost = 1.5f;
    constexpr float kLightSoft = 0.74f, kLightExtreme = 0.99f;
    constexpr float kDarkSoft = 0.32f, kDarkExtreme = 0.01f;

    const auto [h, baseS] = inkHueSaturation(accent);
    const float sat = std::min(1.f, baseS * kSatBoost);

    if (!(backgroundLuminance >= 0.f && backgroundLuminance <= 1.f)) {
        // Cold cache fallback: polarity from color scheme, soft band lightness.
        return hsla(h, sat, lightScheme ? kDarkSoft : kLightSoft, 1.f);
    }

    const float region = linearChannel(backgroundLuminance);
    const float bright = contrastRatio(wcagLuminance(hsla(h, sat, kLightExtreme, 1.f)), region);
    const float deep = contrastRatio(wcagLuminance(hsla(h, sat, kDarkExtreme, 1.f)), region);
    const bool useDark = deep > bright;
    const float soft = useDark ? kDarkSoft : kLightSoft;
    const float extreme = useDark ? kDarkExtreme : kLightExtreme;

    auto score = [&](float l) { return contrastRatio(wcagLuminance(hsla(h, sat, l, 1.f)), region); };
    if (score(soft) >= kTarget)
        return hsla(h, sat, soft, 1.f);
    if (score(extreme) < kTarget)
        return hsla(h, sat, extreme, 1.f);
    float lo = soft;
    float hi = extreme;
    for (int i = 0; i < 16; ++i) {
        const float mid = (lo + hi) * 0.5f;
        if (score(mid) >= kTarget)
            hi = mid;
        else
            lo = mid;
    }
    return hsla(h, sat, hi, 1.f);
}

inline Color sourceOver(Color fg, Color bg) {
    const float a = std::clamp(fg.a, 0.f, 1.f);
    const float outA = a + bg.a * (1.f - a);
    if (outA <= 1e-6f)
        return lazer::transparent;
    return rgba((fg.r * a + bg.r * bg.a * (1.f - a)) / outA,
                (fg.g * a + bg.g * bg.a * (1.f - a)) / outA,
                (fg.b * a + bg.b * bg.a * (1.f - a)) / outA, outA);
}

inline Color modeSurface(Color candidate, bool hasCandidate, bool light, Color fallback) {
    if (!hasCandidate || candidate.a < 0.5f)
        return fallback;
    const float l = rgbToHsl(candidate).l;
    if (light ? (l < 0.5f) : (l > 0.5f))
        return fallback;
    return rgba(candidate.r, candidate.g, candidate.b, 1.f);
}

inline Color glowFor(Color base, Color surface, bool light, bool flashGlowEnabled) {
    if (!flashGlowEnabled)
        return lazer::transparent;
    const Color white = hex("#FFFFFF");
    const Color lit = mix(base, white, light ? 0.95f : 0.65f);
    if (surface.a <= 0.001f)
        return lit;
    return mix(surface, lit, light ? 0.92f : 0.85f);
}

struct Snapshot {
    bool light = false;
    bool flashGlow = true;
    Color accent{};
    Color surface{};
    Color control{};
    Color active{};
    Color hover{};
    Color label{};
    Color muted{};
    Color pink{};
    Color focus{};
    Color divider{};
    Color icon{};
    Color sessionText{};
    Color text{};
    Color clock{};
    Color errorFlash{};
    Color notificationFlash{};
    std::array<Color, 4> curtains{};

    float flashGlowEdge() const { return light ? 1.0f : 0.7f; }
    Color glow(Color base, Color surf) const { return glowFor(base, surf, light, flashGlow); }
    void refreshClock(float luminance) { clock = clockThemeColor(accent, luminance, light); }
};

inline Snapshot buildSnapshot(bool light, bool adapt, bool flashGlow, const NativePalette &p,
                              float clockLuminance = -1.f) {
    Snapshot s;
    s.light = light;
    s.flashGlow = flashGlow;
    const bool adapted = adapt && p.valid;
    const Color white = hex("#FFFFFF");
    const Color black = rgba(0.f, 0.f, 0.f, 1.f);

    const Color accentLive = adapted ? p.primary : hex("#765BFF");
    s.accent = resolveAccent(accentLive, adapted);

    const Color surfaceFallback = light ? hex("#F2F0F5") : hex("#18171C");
    const Color controlFallback = light ? hex("#EEEAF1") : hex("#25222E");
    s.surface = modeSurface(p.surface, adapted, light, surfaceFallback);
    s.control = modeSurface(light ? p.surface : p.surfaceContainerLow, adapted, light, controlFallback);

    const Color barIcon = light ? (adapted ? p.onSurface : hex("#1D1B20")) : white;
    const Color hoverOverlay = light ? withAlpha(barIcon, 0x14 / 255.f) : withAlpha(white, 0x18 / 255.f);
    s.hover = sourceOver(hoverOverlay, s.control);
    Color activeOverlay{};
    if (adapted) {
        activeOverlay = light ? withAlpha(p.primaryContainer, 0x99 / 255.f) : withAlpha(p.tertiary, 0x24 / 255.f);
    } else {
        activeOverlay = light ? s.control : withAlpha(hex("#00FFA2"), 0x24 / 255.f);
    }
    s.active = sourceOver(activeOverlay, s.control);
    s.label = adapted ? p.onSurface : (light ? hex("#1D1B20") : hex("#E6E1E5"));
    s.muted = light ? hex("#5F5A66") : (adapted ? p.onSurfaceVariant : hex("#B8B4BC"));
    const Color osuPink = adapted ? p.primary : hex("#FF66AA");
    s.pink = adapted ? osuPink : s.accent;
    s.focus = adapted ? osuPink : (light ? s.accent : hex("#FFF2F8"));
    s.divider = adapted ? withAlpha(p.outline, 0.28f) : (light ? hex("#C9C4CE") : hex("#2E2C32"));

    s.icon = readableThemeColor(s.accent, light);
    s.sessionText = s.icon;
    s.text = readableTextColor(s.accent, light);
    s.clock = clockThemeColor(s.accent, clockLuminance, light);

    const Color errColor = adapted ? p.error : hex("#DA4D27");
    s.errorFlash = mix(white, errColor, 0.5f);
    s.notificationFlash = mix(white, accentLive, 0.5f);

    s.curtains[0] = adapted ? mix(osuPink, white, 0.30f) : hex("#F492B8");
    s.curtains[1] = adapted ? mix(osuPink, white, 0.12f) : hex("#E56E97");
    s.curtains[2] = adapted ? mix(osuPink, black, 0.25f) : hex("#AC3F63");
    s.curtains[3] = adapted ? mix(osuPink, black, 0.45f) : hex("#75293F");
    return s;
}

// Staggered rise/fall curves matching LockSurfaceLogic.js (span=720, curve=520, step=100).
// Blocks: 0 = clock, 1 = authControl, 2 = actionBar; bottom-to-top stagger in both directions.
inline float contentSlot(float linearT, int blockIndex, bool rising) {
    constexpr float kSpan = 720.f;
    constexpr float kCurve = 520.f;
    constexpr float kStep = 100.f;
    const float delay = float(2 - blockIndex) * kStep;
    const float local = std::clamp((lazer::unit(linearT) * kSpan - delay) / kCurve, 0.f, 1.f);
    if (rising) {
        const float inv = 1.f - local;
        return 1.f - inv * inv * inv;
    }
    return local * local;
}

inline float travelBelow(float surfaceH, float blockBottom, float blockH) {
    return std::max(0.f, surfaceH - blockBottom) + blockH;
}

// Failure horizontal shake: 0 -> -6 (100ms) -> +6 (100ms) -> -3 (70ms) -> 0 (100ms), OutQuint each.
inline float failureShakeOffset(float ageMs) {
    if (ageMs <= 0.f || ageMs >= 370.f)
        return 0.f;
    if (ageMs < 100.f)
        return std::lerp(0.f, -6.f, lazer::ease(ageMs / 100.f));
    if (ageMs < 200.f)
        return std::lerp(-6.f, 6.f, lazer::ease((ageMs - 100.f) / 100.f));
    if (ageMs < 270.f)
        return std::lerp(6.f, -3.f, lazer::ease((ageMs - 200.f) / 70.f));
    return std::lerp(-3.f, 0.f, lazer::ease((ageMs - 270.f) / 100.f));
}

} // namespace lock_theme
