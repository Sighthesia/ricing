#pragma once
#include "style.h"
#include "render/scene/rect_node.h"
#include <array>
#include <numbers>

namespace lazer {
// The standalone defaults are LazerTheme's fixed dark scheme. A managed
// opening snapshots the host's actual computed roles, not its config file.
struct Look {
    Color surface = hex("#1B1922"), headerFill = hex("#0B0A0F"), railInk = lazer::railInk, face = lazer::card,
          hoverFill = hex("#272332"), ink = lazer::ink, muted = lazer::muted, inactive = lazer::inactive,
          accent = lazer::accent, selectedFill = lazer::selectedFill, wash = lazer::ink, halo = lazer::ink,
          tick = lazer::ink, tickHalo = hex("#DCDCDD"), logoTint = hex("#FF66AA"), hoverWash = hex("#FFFFFF18"),
          section = hex("#282532"), track = hex("#2E2A3A"), sliderThumb = hex("#EBE5FF"), rowHover = hex("#363842"),
          controlSurface = hex("#25222E"), toggleOff = hex("#322E3F"), resetSurface = hex("#302A42"),
          resetHover = hex("#403653"), error = hex("#FFB4AB"), warning = hex("#F0C078"), success = hex("#88B300"),
          gold = hex("#FFD000"), onPrimary = hex("#1A1210");
    Color curtains[4]{hex("#F492B8"), hex("#E56E97"), hex("#AC3F63"), hex("#75293F")};
    bool light = false, reduce = lazer::reducedMotion();

    Look(std::string_view encoded = {}) {
        if (encoded.empty())
            return;
        Color *slots[] = {&surface,  &headerFill, &railInk,      &face,        &hoverFill,   &ink,        &muted,
                          &inactive, &accent,     &selectedFill, &wash,        &halo,        &tick,       &tickHalo,
                          &logoTint, &hoverWash,  &curtains[0],  &curtains[1], &curtains[2], &curtains[3]};
        if (encoded.size() != 2 + std::size(slots) * 8 || encoded.find_first_not_of("0123456789abcdef") != encoded.npos)
            return;
        light = encoded[0] == '1';
        reduce |= encoded[1] == '1';
        encoded.remove_prefix(2);
        for (auto target : slots) {
            *target = rgba(colorByte(hexByte(encoded[0], encoded[1])), colorByte(hexByte(encoded[2], encoded[3])),
                           colorByte(hexByte(encoded[4], encoded[5])), colorByte(hexByte(encoded[6], encoded[7])));
            encoded.remove_prefix(8);
        }
        // Derive consistent settings-ladder and semantic roles from the 20-slot host Look.
        section = light ? blendColor(railInk, face, 0.45f) : blendColor(surface, hoverFill, 0.75f);
        track = light ? railInk : qtLighter(hoverFill, 1.15f);
        sliderThumb = light ? qtDarker(accent, 1.15f) : qtLighter(accent, 1.35f);
        rowHover = light ? hoverWash : qtLighter(hoverFill, 1.25f);
        controlSurface = light ? blendColor(face, hex("#FFFFFF"), 0.06f) : blendColor(surface, face, 0.5f);
        toggleOff = light ? railInk : track;
        resetSurface = light ? blendColor(accent, hex("#FFFFFF"), 0.72f) : blendColor(surface, accent, 0.22f);
        resetHover = light ? blendColor(accent, hex("#FFFFFF"), 0.64f) : blendColor(surface, accent, 0.34f);
        error = light ? hex("#CC3355") : hex("#FFB4AB");
        warning = light ? hex("#966D12") : hex("#F0C078");
        success = light ? hex("#5A8500") : hex("#88B300");
        gold = light ? qtDarker(hex("#FFD000"), 1.85f) : hex("#FFD000");
        onPrimary = readableTextColorForBackground(accent);
    }
};

// Shared flash/glow tokens matching Quickshell GlowBleed.qml + LazerTheme.qml:
// reach tiers (5/8/12px) and luminous light/dark halo mix pulled toward surface.
constexpr float kIndicatorGlowSpread = 5.f, kClickGlowSpread = 8.f, kWideGlowSpread = 12.f;
inline float flashGlowEdge(bool light) { return light ? 1.f : 0.7f; }
inline float indicatorWashPeak(bool light) { return light ? 0.55f : 0.30f; }
inline Color glowColor(Color base, Color surface, bool light, bool enabled = true) {
    if (!enabled)
        return transparent;
    const Color lit = blendColor(base, hex("#FFFFFF"), light ? 0.95f : 0.65f);
    if (surface.a <= 0.001f)
        return lit;
    return blendColor(surface, lit, light ? 0.92f : 0.85f);
}
// Shared bar media beat/tick, notification rail, button, and divider-swatch helpers.
inline Color barTickWash(const Look &look) { return look.light ? hex("#FFFFFF") : look.tick; }
inline Color barBeatTrackWash(const Look &look) {
    return look.light ? blendColor(look.accent, hex("#FFFFFF"), 0.72f) : look.halo;
}
inline float barTickGain(bool light) { return light ? 1.75f : 1.f; }
inline Color notifRailColor(const Look &look) {
    return look.light ? look.railInk
                      : rgba(std::clamp(look.face.r / 1.4f, 0.f, 1.f), std::clamp(look.face.g / 1.4f, 0.f, 1.f),
                             std::clamp(look.face.b / 1.4f, 0.f, 1.f), 1.f);
}
// Derived interaction roles shared across Launcher, Settings, Flyout, Menus, and RightSidebar.
// Always computed from Look so 20-slot managed decoding and theme flips never leave stale tints.
constexpr float kDisabledOpacity = 0.55f;
constexpr float kDisabledButtonOpacity = 0.50f;
constexpr float kBusyButtonOpacity = 0.78f;
inline Color panelSurface(const Look &look) {
    return look.light ? blendColor(look.railInk, look.section, .50f) : look.surface;
}
inline Color actionSurface(const Look &look) {
    return look.light ? blendColor(hex("#FFFFFF"), look.accent, .105f) : blendColor(look.face, look.accent, .16f);
}
// Recessed/tinted action button surface for buttons nested inside a look.face card,
// preserving clear contrast on light look.face cards while staying identical to actionSurface in dark mode.
inline Color inlineActionSurface(const Look &look) {
    return look.light ? blendColor(look.track, look.accent, .08f) : actionSurface(look);
}
inline Color actionHoverVeil(const Look &look) {
    return look.light ? withAlpha(blendColor(look.accent, look.ink, .32f), .24f)
                      : withAlpha(blendColor(look.ink, look.accent, .25f), .18f);
}
inline Color primaryHoverVeil(const Look &look) {
    return withAlpha(readableTextColorForBackground(look.onPrimary), .22f);
}
inline Color compositeVeil(Color base, Color veil) {
    return blendColor(base, withAlpha(veil, 1.f), veil.a);
}
inline Color dangerSurface(const Look &look) {
    return blendColor(look.controlSurface, look.error, .10f);
}
inline Color inputWellSurface(const Look &look) {
    return look.light ? blendColor(look.controlSurface, look.accent, .095f)
                      : blendColor(look.controlSurface, hex("#000000"), .32f);
}
inline Color actionRestColor(const Look &look) {
    return look.light ? withAlpha(look.ink, 0x0A / 255.f) : rgba(1.f, 1.f, 1.f, 0x0F / 255.f);
}
inline Color actionHoverColor(const Look &look) {
    return look.light ? withAlpha(look.ink, 0x14 / 255.f) : rgba(1.f, 1.f, 1.f, 0x18 / 255.f);
}
inline Color dividerSwatchColor(std::string_view src, const Look &look, Color secondary) {
    if (src == "textPrimary")
        return look.ink;
    if (src == "textMuted")
        return secondary;
    if (src == "osuPink")
        return look.logoTint;
    if (src == "osuGreen")
        return look.light ? hex("#008F5B") : hex("#00FFA2");
    return transparent;
}

// Complete unadapted dark/light Look defaults shared by palette, Flyout,
// right sidebar, bar, and notification cards so no fallback leaves mismatched fields.
inline Look fallbackLook(bool light, bool glowEnabled = true) {
    Look l;
    l.light = light;
    l.reduce = lazer::reducedMotion();
    if (light) {
        l.surface = hex("#F2F0F5");
        l.headerFill = hex("#E4E0EC");
        l.railInk = hex("#DDD8E6");
        l.face = hex("#F7F5FA");
        l.hoverFill = hex("#DDD8E6");
        l.ink = hex("#1D1B20");
        l.muted = hex("#625D70");
        l.inactive = withAlpha(l.muted, 0.72f);
        l.accent = lazer::accent;
        l.selectedFill = withAlpha(lazer::accent, 0x40 / 255.f);
        l.wash = lazer::accent;
        l.section = hex("#ECE8F2");
        l.halo = glowColor(lazer::accent, l.section, true, glowEnabled);
        l.tick = hex("#FFFFFF");
        l.tickHalo = glowColor(lazer::accent, l.railInk, true, glowEnabled);
        l.hoverWash = withAlpha(l.ink, 0x14 / 255.f);
        l.track = l.railInk;
        l.sliderThumb = qtDarker(lazer::accent, 1.15f);
        l.rowHover = l.hoverWash;
        l.controlSurface = hex("#F4F2F8");
        l.toggleOff = l.railInk;
        l.resetSurface = blendColor(lazer::accent, hex("#FFFFFF"), 0.72f);
        l.resetHover = blendColor(lazer::accent, hex("#FFFFFF"), 0.64f);
        l.error = hex("#CC3355");
        l.warning = hex("#966D12");
        l.success = hex("#5A8500");
        l.gold = qtDarker(hex("#FFD000"), 1.85f);
        l.onPrimary = readableTextColorForBackground(l.accent);
    } else {
        l.halo = glowEnabled ? glowColor(l.ink, l.surface, false, true) : transparent;
        l.tickHalo = glowEnabled ? glowColor(l.accent, l.railInk, false, true) : transparent;
        l.onPrimary = readableTextColorForBackground(l.accent);
    }
    return l;
}

constexpr float slow = 240, medium = 160, clickFlashDuration = 800;
inline float sine(float x) { return std::sin(lazer::unit(x) * std::numbers::pi_v<float> / 2); }

// ClickFlash + GlowBleed: one envelope drives both surfaces. Noctalia's
// rounded SDF shadow provides the exterior cutout without a blur pass or a
// texture upload. It falls from half coverage at the edge to zero outside.
struct Pulse {
    RectNode *bleed = nullptr;
    Box *wash = nullptr;
    long long start = 0;
    void mount(Node &parent, const Look &look, Radii radius, bool mark = false) {
        bleed = lazer::child<RectNode>(parent);
        wash = lazer::box(parent, mark ? look.tick : look.wash, 0);
        recolor(look, radius, mark);
        bleed->setVisible(false);
        wash->setVisible(false);
    }
    void recolor(const Look &look, Radii radius, bool mark = false, float spreadOverride = -1.f) {
        if (!bleed || !wash)
            return;
        Color glow = mark ? look.tickHalo : look.halo;
        const float spread = spreadOverride > 0.f ? spreadOverride : (mark ? kIndicatorGlowSpread : kClickGlowSpread);
        bleed->setStyle({.fill = withAlpha(glow, glow.a * flashGlowEdge(look.light)),
                         .radius = radius,
                         .softness = spread,
                         .outerShadow = true,
                         .linearGlow = true});
        wash->setRadii(radius);
        wash->setFill(mark ? look.tick : look.wash);
    }
    void recolorCustom(Color washColor, Color glowColor, Radii radius, float spread, bool light) {
        if (!bleed || !wash)
            return;
        bleed->setStyle({.fill = withAlpha(glowColor, glowColor.a * flashGlowEdge(light)),
                         .radius = radius,
                         .softness = spread,
                         .outerShadow = true,
                         .linearGlow = true});
        wash->setRadii(radius);
        wash->setFill(washColor);
    }
    void restart(bool reduced) { start = reduced ? 0 : micros(); }
    void cancel() {
        start = 0;
        if (bleed) {
            bleed->setVisible(false);
            wash->setVisible(false);
        }
    }
    bool drawCustom(float x, float y, float width, float height, float durationMs, Ease easeKind, float washPeak,
                    float haloPeak = 1.f) {
        if (!start || !bleed || !wash) {
            start = 0;
            return false;
        }
        const float t = lazer::unit(lazer::elapsed(start) / std::max(1.f, durationMs));
        const float level = 1.f - lazer::applyEase(easeKind, t);
        if (level <= 0.001f) {
            start = 0;
            bleed->setVisible(false);
            wash->setVisible(false);
            return false;
        }
        for (Node *node : std::array<Node *, 2>{bleed, wash}) {
            node->setVisible(true);
            lazer::place(*node, x, y, width, height);
        }
        bleed->setOpacity(std::min(1.f, haloPeak * level));
        wash->setOpacity(washPeak * level);
        return true;
    }
    bool draw(float x, float y, float width, float height, bool mark = false, bool light = false) {
        if (!start || !bleed || !wash) {
            start = 0;
            return false;
        }
        float t = lazer::unit(lazer::elapsed(start) / (mark ? 2 * slow : clickFlashDuration));
        float level = mark ? 1 - sine(t) : 1 - lazer::ease(t);
        if (level <= 0) {
            start = 0;
            bleed->setVisible(false);
            wash->setVisible(false);
            return false;
        }
        for (Node *node : std::array<Node *, 2>{bleed, wash}) {
            node->setVisible(true);
            lazer::place(*node, x, y, width, height);
        }
        bleed->setOpacity(std::min(1.f, 2 * .55f * level));
        wash->setOpacity((mark ? indicatorWashPeak(light) : .3f) * level);
        return true;
    }
};

// LazerSettingsSlider: the visual track bumps around its centre. The pointer
// region stays fixed; only the travelled part of the track carries the flash.
struct SliderTick {
    Node *track = nullptr;
    Box *fill = nullptr;
    int value = 0;
    long long start = 0;
    void follow(const SliderTick &old, bool reduced) {
        if (old.track && !reduced)
            start = value == old.value ? old.start : micros();
    }
    bool draw(Pulse &pulse, const Look &look, bool stop) {
        if (!start)
            return false;
        const float age = elapsed(start);
        if (stop || age >= clickFlashDuration) {
            start = 0;
            track->setScale(1);
            pulse.cancel();
            return false;
        }
        constexpr float bumpReturn = 220, bumpScale = 1.015f;
        track->setScale(std::lerp(bumpScale, 1.f, ease(age / bumpReturn)));
        if (fill->width() <= 0)
            return age < bumpReturn;
        if (!pulse.wash) {
            auto tint = look;
            tint.wash = look.tick;
            tint.halo = look.tickHalo;
            pulse.mount(*track, tint, 2);
            pulse.bleed->setZIndex(2);
            pulse.wash->setZIndex(2);
        }
        pulse.start = start;
        return pulse.draw(fill->x(), fill->y(), fill->width(), fill->height());
    }
};

// Unified minimal pill scrollbar across Flyout, RightSidebar, and Preferences.
constexpr float scrollbarWidth = 3.f, scrollbarInset = 2.f, scrollbarPad = 6.f, scrollbarMinThumb = 28.f;
inline Color scrollbarThumbColor(const Look &look, float activeT) {
    return withAlpha(look.muted, lerp(0.26f, 0.50f, unit(activeT)));
}
inline Color scrollbarThumbColor(const Look &look, bool active = false) {
    return scrollbarThumbColor(look, active ? 1.f : 0.f);
}
inline void layoutScrollbarThumb(Box &thumb, float containerW, float viewH, float contentLen, float scrollPos,
                                 float maxScroll, const Look &look, float activeT) {
    const float trackH = std::max(1.f, viewH - 2.f * scrollbarPad);
    const float thumbH = std::min(trackH, std::max(scrollbarMinThumb, trackH * viewH / std::max(1.f, contentLen)));
    const float frac = maxScroll > 0.f ? unit(scrollPos / maxScroll) : 0.f;
    thumb.setRadii(scrollbarWidth * 0.5f);
    thumb.setFill(scrollbarThumbColor(look, activeT));
    place(thumb, containerW - scrollbarInset - scrollbarWidth, scrollbarPad + (trackH - thumbH) * frac,
          scrollbarWidth, thumbH);
}
inline void layoutScrollbarThumb(Box &thumb, float containerW, float viewH, float contentLen, float scrollPos,
                                 float maxScroll, const Look &look, bool active = false) {
    layoutScrollbarThumb(thumb, containerW, viewH, contentLen, scrollPos, maxScroll, look, active ? 1.f : 0.f);
}
inline Box *mountScrollbar(Node &clip, float containerW, float viewH, float contentLen, float scrollPos,
                           float maxScroll, const Look &look, bool active = false) {
    if (maxScroll <= 0.f)
        return nullptr;
    auto *thumb = box(clip, scrollbarThumbColor(look, active), scrollbarWidth * 0.5f);
    thumb->setHitTestVisible(false);
    thumb->setZIndex(4);
    layoutScrollbarThumb(*thumb, containerW, viewH, contentLen, scrollPos, maxScroll, look, active);
    return thumb;
}

// Unified floating pill shell shared by OsdOverlay and ScreenshotOverlay's hint bar:
// Flat sharp solid look.face card with a flush left 3px accent bar (matching ToastStack
// cards.cpp), transient click-tier lazer::Pulse glow (gated by look.halo / suppressEffects),
// and Niri window-open Squash & Stretch harmonic spring (zero dark drop shadows, zero
// static chrome borders, zero container/content opacity fade).
struct FloatingPill {
    static constexpr float kScale0 = 0.36f;
    static constexpr float kExitMs = 200.f;
    static constexpr float kWidthSwitchMs = medium;

    Node *host = nullptr;
    Box *bg = nullptr;
    Node *clip = nullptr;
    Box *accentBar = nullptr;
    Node *content = nullptr;
    Pulse glow;

    Spring openSpring{.spec = springWindowOpen};
    Tween closeTween;
    Tween widthTween;
    float targetW = 0.f;
    float targetH = 0.f;
    bool open = false;
    bool closing = false;
    bool hasShown = false;

    void mount(Node &parent, const Look &look, Color accentTone) {
        host = child<Node>(parent);
        host->setHitTestVisible(false);
        host->setVisible(false);

        bg = box(*host, look.face, cardRadius);
        bg->setHitTestVisible(false);
        bg->setZIndex(-1);

        clip = child<Node>(*host);
        clip->setClipChildren(true);
        clip->setHitTestVisible(false);
        clip->setZIndex(1);

        accentBar = box(*clip, accentTone, 1.f);
        accentBar->setHitTestVisible(false);
        accentBar->setZIndex(2);

        content = child<Node>(*clip);
        content->setHitTestVisible(false);
        content->setZIndex(1);

        glow.mount(*host, look, cardRadius);
        if (glow.bleed) {
            glow.bleed->setZIndex(3);
            glow.bleed->setHitTestVisible(false);
        }
        if (glow.wash) {
            glow.wash->setZIndex(4);
            glow.wash->setHitTestVisible(false);
        }
        restyle(look, accentTone);
    }

    void resetNodes() {
        host = nullptr;
        bg = nullptr;
        clip = nullptr;
        accentBar = nullptr;
        content = nullptr;
        glow = {};
        open = false;
        closing = false;
        hasShown = false;
    }

    void restyle(const Look &look, Color accentTone) {
        if (!host)
            return;
        if (bg) {
            bg->setFill(look.face);
            bg->clearBorder();
            bg->setRadius(cardRadius);
        }
        if (accentBar)
            accentBar->setFill(accentTone);
        const bool glowOn = look.halo.a > 0.001f;
        const Color haloCol = glowColor(accentTone, look.face, look.light, glowOn);
        glow.recolorCustom(accentTone, haloCol, cardRadius, kClickGlowSpread, look.light);
    }

    void show(float w, float h, bool reduce, bool triggerPulse = true) {
        const bool wasVisible = hasShown && open && !closing;
        const float nextW = std::max(68.f, w);
        const float nextH = std::max(24.f, h);
        const bool sizeChanged = std::fabs(nextW - targetW) > 1.f || std::fabs(nextH - targetH) > 1.f;
        targetW = nextW;
        targetH = nextH;
        const bool wasClosing = open && closing;
        open = true;
        closing = false;

        if (reduce) {
            openSpring.jump(1.f);
            closeTween.jump(1.f);
            widthTween.jump(targetW);
            glow.cancel();
        } else if (!wasVisible) {
            openSpring.jump(wasClosing ? closeTween.current : 0.f);
            openSpring.target(1.f, springWindowOpen);
            closeTween.jump(1.f);
            widthTween.jump(targetW);
            if (triggerPulse)
                glow.restart(false);
        } else if (sizeChanged) {
            widthTween.target(targetW);
            if (triggerPulse)
                glow.restart(false);
        }
        hasShown = true;
    }

    void pulse(bool reduce) {
        if (!reduce)
            glow.restart(false);
    }

    void hide(bool reduce) {
        if (!open)
            return;
        if (reduce) {
            open = false;
            closing = false;
            openSpring.jump(0.f);
            closeTween.jump(0.f);
            glow.cancel();
            if (host)
                host->setVisible(false);
            return;
        }
        if (!closing) {
            closing = true;
            const float startP = unit(openSpring.clamped());
            openSpring.jump(startP);
            closeTween.jump(startP);
            closeTween.target(0.f);
        }
    }

    bool isAnimating() const {
        if (!open)
            return false;
        if (closing)
            return closeTween.current > 0.001f;
        return openSpring.active || widthTween.current != widthTween.to || glow.start != 0;
    }

    bool advanceAndLayout(float centerX, float restY, bool reduce, float viewportEdge = -1.f, bool fromTop = true) {
        if (!host || !open)
            return false;
        bool moving = false;
        if (closing) {
            moving |= closeTween.advance(kExitMs, reduce, Ease::InQuad);
            if (!moving && closeTween.current <= 0.001f) {
                open = false;
                closing = false;
                glow.cancel();
                host->setVisible(false);
                return false;
            }
        } else {
            moving |= openSpring.advance(reduce);
            moving |= widthTween.advance(kWidthSwitchMs, reduce, Ease::OutQuint);
        }

        const float curW = std::round(widthTween.current > 0.f ? widthTween.current : targetW);
        const float curH = std::max(24.f, targetH);
        const float hiddenY =
            fromTop ? ((viewportEdge >= 0.f ? viewportEdge : 0.f) - curH - 16.f)
                    : ((viewportEdge > 0.f ? viewportEdge : (restY + curH + 48.f)) + 16.f);
        const float travelPx = hiddenY - restY;

        float sx = 1.f, sy = 1.f;
        float curY = restY;
        if (!reduce) {
            if (closing) {
                const float p = unit(closeTween.current);
                const float s = std::max(0.01f, std::lerp(kScale0, 1.f, p));
                sx = s;
                sy = s;
                curY = std::round(restY + travelPx * (1.f - p));
            } else {
                const float geo = openSpring.current;
                const float cp = openSpring.clamped();
                auto [wsx, wsy] = windowOpenScale(geo, cp, kScale0);
                sx = wsx;
                sy = wsy;
                curY = std::round(restY + travelPx * (1.f - geo));
            }
        }

        const float curX = std::round(centerX - curW * 0.5f);
        host->setVisible(true);
        place(*host, curX, curY, curW, curH);
        host->setTransformOrigin(curW * 0.5f, curH * (fromTop ? 0.20f : 0.80f));
        host->setScale(sx, sy);
        host->setOpacity(1.f);

        if (bg)
            place(*bg, 0.f, 0.f, curW, curH);
        if (clip) {
            place(*clip, 0.f, 0.f, curW, curH);
            clip->setOpacity(1.f);
        }
        if (accentBar) {
            const float barInset = curH >= 44.f ? 9.f : 7.f;
            const float barH = std::max(10.f, curH - 2.f * barInset);
            place(*accentBar, 0.f, std::round((curH - barH) * 0.5f), 3.f, barH);
            accentBar->setOpacity(1.f);
            accentBar->setVisible(true);
        }
        if (content) {
            place(*content, std::round((curW - targetW) * 0.5f), 0.f, targetW, curH);
            content->setOpacity(1.f);
            content->setVisible(true);
        }

        if (!closing && !reduce)
            moving |= glow.drawCustom(0.f, 0.f, curW, curH, clickFlashDuration, Ease::OutQuint, 0.30f, 0.55f);
        else
            glow.cancel();

        return moving;
    }
};
} // namespace lazer
