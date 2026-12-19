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
constexpr auto barDark = hex("#18171C"), barLight = hex("#F2F0F5");
inline bool reducedMotion() { return g_strcmp0(g_getenv("AFLOAT_REDUCED_MOTION"), "1") == 0; }
constexpr float enter = 800, backdropEnter = 600, leave = 500, fast = 100, slowMs = 240, scrollMs = 300;
constexpr auto ink = hex("#FFFFFF"), muted = hex("#B8B4BC"), accent = hex("#765BFF"), railInk = hex("#131217");
constexpr auto card = hex("#221F2B"), selectedFill = hex("#765BFF40"), inactive = hex("#8A8795");
constexpr auto transparent = rgba(0, 0, 0, 0);
inline float unit(float x) { return std::clamp(x, 0.f, 1.f); }
inline float ease(float t) { return 1 - powf(1 - unit(t), 5); }
inline float easeInOutQuad(float t) {
    t = unit(t);
    return t < .5f ? 2.f * t * t : 1.f - powf(-2.f * t + 2.f, 2) / 2.f;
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
    bool advance(float duration, bool reduce) {
        if (current == to)
            return false;
        float t = reduce ? 1 : unit(elapsed(start) / duration);
        current = std::lerp(from, to, ease(t));
        return t < 1;
    }
    bool advanceInOut(float duration, bool reduce) {
        if (current == to)
            return false;
        float t = reduce ? 1 : unit(elapsed(start) / duration);
        current = std::lerp(from, to, easeInOutQuad(t));
        return t < 1;
    }
};

} // namespace lazer
