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
                notificationSpringBack = 800, entryFlashDuration = 2000, glowSweep = 700;
constexpr float windowListFall = 200, windowListReveal = 140, marqueeHold = 1400;
constexpr auto ink = hex("#FFFFFF"), muted = hex("#B8B4BC"), accent = hex("#765BFF"), railInk = hex("#131217");
constexpr auto card = hex("#221F2B"), selectedFill = hex("#765BFF40"), inactive = hex("#8A8795");
constexpr auto transparent = rgba(0, 0, 0, 0);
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

} // namespace lazer
