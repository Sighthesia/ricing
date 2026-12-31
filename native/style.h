#pragma once
#include "panel.h"
#include "render/render_context.h"
#include "ui/controls/box.h"
#include "ui/controls/image.h"
#include "ui/controls/label.h"
#include <algorithm>
#include <cmath>

// MotionTokens.qml + LazerTheme.qml. Keep component geometry in the scene.
namespace lazer {
constexpr float titleSize = 14, subtitleSize = 11, travel = 160;
constexpr float cardRadius = 6.f, choiceRadius = 5.f;
constexpr float sectionHeaderH = 48.f, sectionHeaderIconSize = 16.f, sectionHeaderInset = 16.f,
                sectionHeaderTitleSize = 16.f, sectionGap = 4.f,
                sectionHeaderTitleX = sectionHeaderInset + sectionHeaderIconSize + 8.f;
constexpr auto barDark = hex("#18171C"), barLight = hex("#F2F0F5");
inline bool &runtimeReducedMotionRef() {
    static bool flag = false;
    return flag;
}
inline void setReducedMotion(bool enabled) { runtimeReducedMotionRef() = enabled; }
inline bool reducedMotion() {
    return runtimeReducedMotionRef() || g_strcmp0(g_getenv("AFLOAT_REDUCED_MOTION"), "1") == 0;
}
constexpr float enter = 800, backdropEnter = 600, leave = 500, instant = 70, fast = 100, slowMs = 240,
                scrollMs = 300, page = 320, settingsSlide = 600, barFillSettle = 220;
constexpr float notificationEntrySlide = 500, notificationEntryFade = 200, notificationFlingFade = 600,
                notificationSpringBack = 800, entryFlashDuration = 2000, glowSweep = 950;
// Shared toss-up then parabolic gravity drop (mirrors Niri window-close ~125ms apex).
constexpr float flingGravity = 0.006f;                        // px/ms^2
constexpr float flingPeakMs = 125.f;                          // ms to upward apex (~47px hop)
constexpr float flingInitialVy = -flingGravity * flingPeakMs; // -0.75 px/ms
inline float flingDropY(float ageMs, float vy0 = flingInitialVy, float g = flingGravity) {
    return vy0 * ageMs + 0.5f * g * ageMs * ageMs;
}
constexpr float windowListFall = 200, windowListReveal = 140, marqueeHold = 1400;
constexpr auto ink = hex("#FFFFFF"), muted = hex("#B8B4BC"), accent = hex("#765BFF"), railInk = hex("#131217");
constexpr auto card = hex("#221F2B"), selectedFill = hex("#765BFF40"), inactive = hex("#8A8795");
constexpr auto transparent = rgba(0, 0, 0, 0);
constexpr float kClickFlashMs = 800.f, kEntryFlashMs = 2000.f;
inline float unit(float x) { return std::clamp(x, 0.f, 1.f); }
inline float ease(float t) { return 1 - powf(1 - unit(t), 5); }
inline float easeOutQuad(float t) {
    t = unit(t);
    return t * (2.f - t);
}
inline float easeInQuad(float t) {
    t = unit(t);
    return t * t;
}
inline float easeInOutQuad(float t) {
    t = unit(t);
    return t < .5f ? 2.f * t * t : 1.f - powf(-2.f * t + 2.f, 2) / 2.f;
}
inline float easeOutCubic(float t) { return 1.f - powf(1.f - unit(t), 3); }
inline float easeOutQuart(float t) { return 1.f - powf(1.f - unit(t), 4); }
inline float easeOutSine(float t) { return sinf(unit(t) * 1.57079632679f); }
inline float easeInSine(float t) { return 1.f - cosf(unit(t) * 1.57079632679f); }

enum class Ease { OutQuint, OutQuad, InQuad, InOutQuad, OutCubic, OutQuart, OutSine, InSine };
inline float applyEase(Ease kind, float t) {
    switch (kind) {
    case Ease::OutQuint: return ease(t);
    case Ease::OutQuad: return easeOutQuad(t);
    case Ease::InQuad: return easeInQuad(t);
    case Ease::InOutQuad: return easeInOutQuad(t);
    case Ease::OutCubic: return easeOutCubic(t);
    case Ease::OutQuart: return easeOutQuart(t);
    case Ease::OutSine: return easeOutSine(t);
    case Ease::InSine: return easeInSine(t);
    }
    return ease(t);
}
inline float elapsed(long long start) { return (micros() - start) * 0.001f; }
inline Color blendColor(Color a, Color b, float t) {
    t = unit(t);
    return rgba(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}
// Match Qt's QColor::lighter(factor * 100) / QColor::darker(factor * 100) in HSV
// so highlights desaturate cleanly instead of clipping channels in linear RGB.
inline Color qtLighter(const Color &c, float factor) {
    if (factor <= 0.f)
        return c;
    float h = 0.f, s = 0.f, v = 0.f;
    rgbToHsv(c, h, s, v);
    v *= factor;
    if (v > 1.f) {
        s = std::max(0.f, s - (v - 1.f));
        v = 1.f;
    }
    return hsv(h, std::clamp(s, 0.f, 1.f), std::clamp(v, 0.f, 1.f), c.a);
}
inline Color qtDarker(const Color &c, float factor) {
    if (factor <= 0.f)
        return c;
    float h = 0.f, s = 0.f, v = 0.f;
    rgbToHsv(c, h, s, v);
    return hsv(h, std::clamp(s, 0.f, 1.f), std::clamp(v / factor, 0.f, 1.f), c.a);
}

template <typename T> T *child(Node &parent) { return static_cast<T *>(parent.addChild(std::make_unique<T>())); }
inline void place(Node &item, float x, float y, float w, float h) {
    item.setPosition(x, y);
    item.setSize(std::max(w, 0.f), std::max(h, 0.f));
}
inline Box *box(Node &parent, Color color, float radius = 0) {
    auto b = child<Box>(parent);
    b->setFlatStyle();
    b->setRadius(radius);
    b->setFill(color);
    return b;
}
inline Label *label(Node &parent, std::string_view text, float size, Color color,
                    FontWeight weight = FontWeight::Normal) {
    auto l = child<Label>(parent);
    l->setFontSize(size);
    l->setFontWeight(weight);
    l->setText(text);
    l->setColor(color);
    l->setMaxLines(1);
    l->setHitTestVisible(false);
    return l;
}
inline void alignText(Renderer &r, Label &l, float x, float centerY, bool centerX = false) {
    l.measure(r);
    l.setPosition(std::round(x - (centerX ? l.width() / 2 : 0)), std::round(centerY - l.height() / 2));
}
inline Image *svg(Node &parent, Renderer &r, std::string name, float size, Color tint) {
    auto image = child<Image>(parent);
    image->setSize(size, size);
    image->setForegroundTint(fixedColorSpec(tint));
    image->setSourceFile(r, iconRoot() + "/" + name, {.targetSize = int(std::ceil(size))});
    return image;
}
inline Image *barSvg(Node &parent, Renderer &r, std::string name, float size, Color tint) {
    auto image = child<Image>(parent);
    image->setSize(size, size);
    image->setForegroundTint(fixedColorSpec(tint));
    image->setSourceFile(r, resources::barIcons() + "/" + name, {.targetSize = int(std::ceil(size))});
    return image;
}
inline Image *sidebarSvg(Node &parent, Renderer &r, std::string_view rel, float size, Color tint) {
    if (rel.starts_with("../bar/icons/"))
        return barSvg(parent, r, std::string(rel.substr(13)), size, tint);
    if (rel.starts_with("icons/"))
        return svg(parent, r, std::string(rel.substr(6)), size, tint);
    return svg(parent, r, std::string(rel), size, tint);
}

struct Tween {
    float current = 0, from = 0, to = 0;
    long long start = 0;
    void jump(float value) { current = from = to = value; }
    void target(float value) {
        if (to == value)
            return;
        from = current;
        to = value;
        start = micros();
    }
    bool advance(float duration, bool reduce, Ease kind = Ease::OutQuint) {
        if (current == to)
            return false;
        float t = reduce || duration <= 0.f ? 1.f : unit(elapsed(start) / duration);
        current = std::lerp(from, to, applyEase(kind, t));
        return t < 1;
    }
    bool advanceInOut(float duration, bool reduce) { return advance(duration, reduce, Ease::InOutQuad); }
};

struct SpringSpec {
    float dampingRatio = 0.77f;
    float stiffness = 250.f;
    float epsilon = 0.0005f;
};

// Harmonic spring presets matching Niri's unified spring physics (v0=0 curved
// launch with immediate acceleration, velvety overshoot, 0.1px harmonic settle).
constexpr SpringSpec springPop{0.77f, 250.f, 0.0005f};        // floating popups & overlays (~243ms arrival, +2.3%)
constexpr SpringSpec springWindowOpen{0.73f, 215.f, 0.0001f}; // Niri window-open Squash & Stretch (+3.5% breathing)
constexpr SpringSpec springToast{0.77f, 280.f, 0.0005f};      // notification card entry (~230ms arrival, +2.3%)
constexpr SpringSpec springCrisp{0.78f, 340.f, 0.0005f};      // launcher selection & toast stack reflow (~210ms, +2.0%)
constexpr SpringSpec springDrag{0.72f, 260.f, 0.0005f};       // interactive drag release spring-back

// Niri afloat-lazer window-open Option B: out-of-phase X/Y squash & stretch
// around bottom-biased pivot (0.5, 0.80).
inline std::pair<float, float> windowOpenScale(float geo, float cp, float scale0 = 0.36f) {
    const float clamped = unit(cp);
    const float base = std::max(0.01f, std::lerp(scale0, 1.f, geo));
    const float mid = std::sin(clamped * 3.14159265f);
    const float over = std::max(0.f, geo - 1.f);
    const float sx = std::max(0.01f, base * (1.f - 0.11f * mid + 0.55f * over));
    const float sy = std::max(0.01f, base * (1.f + 0.09f * mid - 0.45f * over));
    return {sx, sy};
}

// Closed-form damped harmonic oscillator (framerate-independent, C1 velocity-preserving
// on mid-flight retargeting). `current` carries elastic overshoot for geometry/scale;
// `clamped()` stops monotonically on first arrival for opacity/sheen.
struct Spring {
    float current = 0.f, from = 0.f, to = 0.f;
    float velocity = 0.f, v0 = 0.f;
    long long start = 0;
    float span = 0.f;
    float clampedValue = 0.f;
    bool active = false;
    bool crossed = true;
    SpringSpec spec = springPop;

    void jump(float value) {
        current = from = to = clampedValue = value;
        velocity = v0 = span = 0.f;
        start = 0;
        active = false;
        crossed = true;
    }

    void target(float value, SpringSpec nextSpec, float initialVelocity = NAN) {
        if (!active && current == value && std::isnan(initialVelocity))
            return;
        if (active && to == value && std::isnan(initialVelocity))
            return;
        const long long now = micros();
        if (active)
            sampleAt(now);
        spec = nextSpec;
        from = current;
        to = value;
        v0 = std::isnan(initialVelocity) ? velocity : initialVelocity;
        velocity = v0;
        if (from == to && v0 == 0.f) {
            jump(to);
            return;
        }
        span = std::max(std::fabs(to - from), std::fabs(v0) / std::sqrt(std::max(1.f, spec.stiffness)));
        start = now;
        active = true;
        crossed = false;
        clampedValue = current;
    }

    void target(float value) { target(value, spec); }

    float clamped() const { return crossed ? to : clampedValue; }

    bool advance(bool reduce, SpringSpec nextSpec) {
        spec = nextSpec;
        return advance(reduce);
    }

    bool advance(bool reduce) {
        if (!active)
            return false;
        if (reduce || spec.stiffness <= 0.f) {
            jump(to);
            return false;
        }
        sampleAt(micros());
        const float wn = std::sqrt(std::max(1.f, spec.stiffness));
        const float tol = std::max(spec.epsilon, span * spec.epsilon);
        const float vTol = tol * wn * 2.f;
        if (std::fabs(current - to) <= tol && std::fabs(velocity) <= vTol) {
            jump(to);
            return false;
        }
        return true;
    }

  private:
    void sampleAt(long long now) {
        const float t = std::max(0.f, float(now - start) * 1e-6f);
        const float wn = std::sqrt(std::max(1.f, spec.stiffness));
        const float z = std::clamp(spec.dampingRatio, 0.1f, 10.f);
        const float x0 = from - to;
        float x = 0.f, v = 0.f;
        if (z < 0.9995f) {
            const float wd = wn * std::sqrt(1.f - z * z);
            const float env = std::exp(-z * wn * t);
            const float a = x0;
            const float b = (v0 + z * wn * x0) / wd;
            const float c = std::cos(wd * t);
            const float s = std::sin(wd * t);
            x = env * (a * c + b * s);
            v = env * ((-z * wn * a + wd * b) * c + (-z * wn * b - wd * a) * s);
        } else if (z <= 1.0005f) {
            const float env = std::exp(-wn * t);
            const float a = x0;
            const float b = v0 + wn * x0;
            x = env * (a + b * t);
            v = env * (b - wn * (a + b * t));
        } else {
            const float g = wn * std::sqrt(z * z - 1.f);
            const float r1 = -z * wn + g;
            const float r2 = -z * wn - g;
            const float c1 = (v0 - r2 * x0) / (r1 - r2);
            const float c2 = x0 - c1;
            const float e1 = std::exp(r1 * t);
            const float e2 = std::exp(r2 * t);
            x = c1 * e1 + c2 * e2;
            v = c1 * r1 * e1 + c2 * r2 * e2;
        }
        current = to + x;
        velocity = v;
        if (!crossed) {
            const float dir = to - from;
            if ((dir > 0.f && current >= to) || (dir < 0.f && current <= to) || dir == 0.f) {
                crossed = true;
                clampedValue = to;
            } else {
                const float lo = std::min(from, to), hi = std::max(from, to);
                clampedValue = std::clamp(current, lo, hi);
            }
        }
    }
};

// Matches ppy/osu-framework ScrollContainer<T> two-stage exponential scroll & overscroll physics.
struct LazerScroll {
    static constexpr float kClampExtension = 500.f;
    static constexpr double kDecayClamp = 0.012;
    static constexpr double kDecayScroll = 0.01;
    static constexpr double kDecayPrecise = 0.05;
    static constexpr double kDecayJump = 0.01;

    float current = 0.f;
    float to = 0.f;
    double decay = kDecayScroll;
    long long lastUs = 0;

    static float clampRange(float value, float maxScroll, float extension = 0.f) {
        const float upper = std::max(0.f, maxScroll);
        return std::clamp(value, -extension, upper + extension);
    }

    void jump(float value) {
        current = to = value;
        lastUs = 0;
    }

    void scrollTo(float value, bool reduce = false, double distanceDecay = kDecayJump, float maxScroll = 0.f,
                  bool allowOverscroll = true) {
        const float ext = (allowOverscroll && !reduce) ? kClampExtension : 0.f;
        to = clampRange(value, maxScroll, ext);
        if (reduce) {
            current = to;
            lastUs = 0;
            return;
        }
        if (lastUs == 0)
            lastUs = micros();
        decay = distanceDecay;
    }

    bool advance(float maxScroll, bool reduce) {
        const float upper = std::max(0.f, maxScroll);
        if (reduce) {
            const float clamped = std::clamp(to, 0.f, upper);
            const bool changed = clamped != current || clamped != to;
            current = to = clamped;
            lastUs = 0;
            return changed;
        }

        const bool outCurrent = current < 0.f || current > upper;
        const bool outTarget = to < -0.01f || to > upper + 0.01f;
        if (current == to && !outCurrent && !outTarget) {
            lastUs = 0;
            return false;
        }

        const long long now = micros();
        double dtMs = lastUs ? (now - lastUs) * 0.001 : 16.0;
        lastUs = now;
        if (dtMs <= 0.0)
            return true;
        dtMs = std::min(dtMs, 50.0);

        double localDecay = decay;
        if (outCurrent && outTarget) {
            to = clampRange(to, upper, kClampExtension);
            if ((current < to && to < 0.f) || (current > to && to > upper))
                localDecay = kDecayClamp * 2.0;

            const float clampedTo = clampRange(to, upper);
            to = float(clampedTo + (to - clampedTo) * std::exp(-kDecayClamp * dtMs));
            if (std::fabs(clampedTo - to) < 0.05f)
                to = clampedTo;
        }

        current = float(to + (current - to) * std::exp(-localDecay * dtMs));
        if (std::fabs(current - to) < 0.05f)
            current = to;

        const bool stillOut = (current < 0.f || current > upper) || (to < -0.01f || to > upper + 0.01f);
        const bool active = current != to || stillOut;
        if (!active)
            lastUs = 0;
        return active;
    }
};

} // namespace lazer
