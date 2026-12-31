#include "osd.h"
#include "controls.h"
#include "core/ui_phase.h"
#include "ui/controls/glyph.h"
#include <algorithm>
#include <cmath>

using namespace std;
using namespace lazer;

namespace {
const char *kindName(OsdKind kind) {
    switch (kind) {
    case OsdKind::Volume: return "volume";
    case OsdKind::Microphone: return "microphone";
    case OsdKind::Brightness: return "brightness";
    case OsdKind::PowerProfile: return "power_profile";
    case OsdKind::Dnd: return "dnd";
    case OsdKind::Bluetooth: return "bluetooth";
    case OsdKind::Wifi: return "wifi";
    case OsdKind::Media: return "media";
    case OsdKind::LockKeys: return "lock_keys";
    case OsdKind::KeyboardLayout: return "keyboard_layout";
    case OsdKind::KeyboardBacklight: return "keyboard_backlight";
    case OsdKind::Custom: return "custom";
    }
    return "unknown";
}
} // namespace

OsdContent OsdContent::custom(string icon, string value, optional<float> progress, bool inactive) {
    OsdContent c;
    c.kind = OsdKind::Custom;
    c.icon = icon.empty() ? "info-circle" : std::move(icon);
    c.value = std::move(value);
    c.showProgress = progress.has_value();
    c.progress = progress ? std::clamp(*progress, 0.f, 1.f) : 0.f;
    c.overLimit = progress.has_value() && *progress > 1.f;
    c.inactive = inactive;
    return c;
}

OsdOverlay::OsdOverlay(Controls &c, WaylandConnection &w, RenderContext &context, wl_output *target)
    : Surface(w), host(c), output(target) {
    setRenderContext(&context);
    setSceneRoot(&root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) { prepare(); });
    setConfigureCallback([this](uint32_t w, uint32_t h) {
        trace("osd_configure", "width=%u height=%u scale=%.3f", w, h, effectiveBufferScale());
        refresh();
    });
    setScaleChangedCallback([this](float) { refresh(); });
}

OsdOverlay::~OsdOverlay() {
    setSceneRoot(nullptr);
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (role)
        zwlr_layer_surface_v1_destroy(role);
}

bool OsdOverlay::isTop() const { return host.config.osdPosition != "bottom"; }

int OsdOverlay::computeEdgeMargin(bool top) const {
    if (top) {
        const int barClear = !host.config.bottom ? (host.config.height + host.config.margin) : 0;
        const int toastAvoid = (host.toasts && host.config.noticePosition == "top-center") ? 116 : 0;
        return std::max(0, barClear + toastAvoid);
    }
    const int barClear = host.config.bottom ? (host.config.height + host.config.margin) : 0;
    const int toastAvoid = (host.toasts && host.config.noticePosition == "bottom-center") ? 116 : 0;
    return std::max(0, barClear + toastAvoid);
}

void OsdOverlay::applyAnchorAndMargin() {
    if (!role || !m_surface)
        return;
    const bool top = isTop();
    const int next = computeEdgeMargin(top);
    if (next == appliedEdgeMargin && top == appliedTopAnchor)
        return;
    appliedTopAnchor = top;
    appliedEdgeMargin = next;
    zwlr_layer_surface_v1_set_anchor(role, top ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
                                               : ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    zwlr_layer_surface_v1_set_margin(role, top ? next : 0, 0, top ? 0 : next, 0);
    wl_surface_commit(m_surface);
}

bool OsdOverlay::initialize() {
    if (!createWlSurface())
        return false;
    role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                 ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-osd");
    if (!role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(s, serial);
            static_cast<OsdOverlay *>(p)->onConfigure(w, h);
        },
        [](void *p, zwlr_layer_surface_v1 *) { static_cast<OsdOverlay *>(p)->finished = true; }};
    zwlr_layer_surface_v1_add_listener(role, &listener, this);
    zwlr_layer_surface_v1_set_size(role, uint32_t(kSurfW), uint32_t(kSurfH));
    appliedTopAnchor = isTop();
    appliedEdgeMargin = computeEdgeMargin(appliedTopAnchor);
    zwlr_layer_surface_v1_set_anchor(role, appliedTopAnchor ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
                                                            : ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    zwlr_layer_surface_v1_set_exclusive_zone(role, 0);
    zwlr_layer_surface_v1_set_margin(role, appliedTopAnchor ? appliedEdgeMargin : 0, 0,
                                     appliedTopAnchor ? 0 : appliedEdgeMargin, 0);
    zwlr_layer_surface_v1_set_keyboard_interactivity(role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    setInputRegion({});
    setRunning(true);
    wl_surface_commit(m_surface);
    return true;
}

void OsdOverlay::show(const OsdContent &next) {
    if (!role)
        return;
    const bool sameKind = hasShown && content.kind == next.kind && content.showProgress == next.showProgress;
    const string nextIcon = next.icon.empty() ? (next.showProgress ? "volume" : "info-circle") : next.icon;
    const bool iconChanged = hasShown && !finished && !currentIconName.empty() && currentIconName != nextIcon;
    reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();

    if (iconChanged && !reduce) {
        const Look curLook =
            host.hostLook.value_or(fallbackLook(host.light, host.config.flashGlow && !host.suppressEffects));
        prevIconName = currentIconName;
        prevIconColor = content.inactive ? curLook.inactive : (content.overLimit ? curLook.warning : curLook.ink);
        prevIconSize = content.showProgress ? 20.f : 19.f;
        prevIconActive = true;
        iconFadeTween.jump(0.f);
        iconFadeTween.target(1.f);
    } else if (!iconChanged && !prevIconActive) {
        iconFadeTween.jump(1.f);
    } else if (reduce) {
        prevIconActive = false;
        iconFadeTween.jump(1.f);
    }

    content = next;
    currentIconName = nextIcon;

    const float clampedProgress = unit(content.progress);
    if (!hasShown || !sameKind || reduce)
        progressTween.jump(clampedProgress);
    else
        progressTween.target(clampedProgress);

    if (reduce) {
        openSpring.jump(1.f);
        closeTween.jump(1.f);
    } else if (!hasShown || finished) {
        openSpring.jump(0.f);
        openSpring.target(1.f, springWindowOpen);
        closeTween.jump(1.f);
    } else if (closing) {
        // Reverse smoothly from current exit position back up with window-open spring.
        openSpring.jump(closeTween.current);
        openSpring.target(1.f, springWindowOpen);
        closeTween.jump(1.f);
    }

    hasShown = true;
    closing = false;
    finished = false;
    hideAtUs = micros() + kHoldUs;
    applyAnchorAndMargin();
    dirty = true;
    trace("osd_show", "kind=%s icon=%s value=%s progress=%.2f bar=%d over=%d inactive=%d", kindName(content.kind),
          content.icon.c_str(), content.value.c_str(), content.progress, content.showProgress ? 1 : 0,
          content.overLimit ? 1 : 0, content.inactive ? 1 : 0);
    requestUpdate();
}

void OsdOverlay::hide(bool immediate) {
    if (finished)
        return;
    hideAtUs = 0;
    reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
    if (immediate || reduce) {
        closing = true;
        finished = true;
        openSpring.jump(0.f);
        closeTween.jump(0.f);
        trace("osd_hide", "immediate=1");
        return;
    }
    if (!closing) {
        closing = true;
        const float startP = unit(openSpring.clamped());
        openSpring.jump(startP);
        closeTween.jump(startP);
        closeTween.target(0.f);
        trace("osd_hide", "immediate=0");
        requestUpdate();
    }
}

void OsdOverlay::refresh() {
    dirty = true;
    requestUpdate();
}

void OsdOverlay::tick() {
    if (finished)
        return;
    applyAnchorAndMargin();
    if (!closing && hideAtUs && micros() >= hideAtUs)
        hide(false);
}

void OsdOverlay::rebuild(Renderer &r) {
    dirty = false;
    if (card)
        root.removeChild(card);
    card = nullptr;
    shadow = nullptr;
    bg = nullptr;
    accentBar = nullptr;
    iconNode = nullptr;
    prevIconNode = nullptr;
    contentClip = nullptr;
    track = nullptr;
    fill = nullptr;

    root.setSize(kSurfW, kSurfH);
    look = host.hostLook.value_or(fallbackLook(host.light, host.config.flashGlow && !host.suppressEffects));
    reduce = look.reduce || reducedMotion();

    const Color accentTone = content.inactive ? look.inactive : (content.overLimit ? look.warning : look.accent);
    const Color iconTone = content.inactive ? look.inactive : (content.overLimit ? look.warning : look.ink);
    const Color textTone = content.inactive ? look.muted : (content.overLimit ? look.warning : look.ink);
    const Color borderTone = withAlpha(look.ink, look.light ? 0.11f : 0.12f);
    const Color shadowTone = rgba(0.f, 0.f, 0.f, look.light ? 0.16f : 0.42f);

    cardH = content.showProgress ? kValueCardH : kStatusCardH;

    string statusText;
    if (!content.showProgress) {
        if (!content.label.empty() && !content.value.empty())
            statusText = content.label + " · " + content.value;
        else
            statusText = !content.value.empty() ? content.value : content.label;
    }

    card = child<Node>(root);
    card->setHitTestVisible(false);

    shadow = child<RectNode>(*card);
    shadow->setStyle({.fill = shadowTone, .radius = cardRadius, .softness = 12.f, .outerShadow = true});
    shadow->setZIndex(-2);

    bg = box(*card, withAlpha(look.surface, 0.94f), cardRadius);
    bg->setBorder(borderTone, 1.f);
    bg->setZIndex(-1);

    accentBar = box(*card, accentTone, 1.5f);
    accentBar->setZIndex(1);

    auto *icon = child<Glyph>(*card);
    icon->setGlyph(currentIconName.empty() ? (content.showProgress ? "volume" : "info-circle") : currentIconName);
    icon->setGlyphSize(content.showProgress ? 20.f : 19.f);
    icon->setColor(iconTone);
    icon->measure(r);
    iconNode = icon;
    iconW = icon->width();
    iconH = icon->height();
    iconNode->setZIndex(2);

    if (prevIconActive && !prevIconName.empty()) {
        auto *prevIcon = child<Glyph>(*card);
        prevIcon->setGlyph(prevIconName);
        prevIcon->setGlyphSize(prevIconSize);
        prevIcon->setColor(prevIconColor);
        prevIcon->measure(r);
        prevIconNode = prevIcon;
        prevIconW = prevIcon->width();
        prevIconH = prevIcon->height();
        prevIconNode->setZIndex(2);
    }

    contentClip = child<Node>(*card);
    contentClip->setClipChildren(true);
    contentClip->setHitTestVisible(false);
    contentClip->setZIndex(2);

    if (content.showProgress) {
        targetW = kValueCardW;
        iconCenterX = 29.f;

        const float barY = round((cardH - kBarH) * 0.5f);
        track = box(*contentClip, look.track, kBarH * 0.5f);
        place(*track, kBarX, barY, kBarW, kBarH);

        fill = box(*contentClip, accentTone, kBarH * 0.5f);
        const float fillW = kBarW * unit(progressTween.current);
        place(*fill, kBarX, barY, fillW, kBarH);
        fill->setVisible(fillW > 0.5f);

        auto *val = label(*contentClip, content.value, 13.f, textTone, FontWeight::SemiBold);
        val->setMaxWidth(kValueColW);
        val->setEllipsize(TextEllipsize::End);
        val->measure(r);
        const float rightEdge = targetW - kRightPad;
        val->setPosition(round(rightEdge - val->width()), round(cardH * 0.5f - val->height() * 0.5f));
    } else {
        auto *val = label(*contentClip, statusText, 13.5f, textTone, FontWeight::Medium);
        val->setMaxWidth(kStatusMaxW - 64.f);
        val->setEllipsize(TextEllipsize::End);
        val->measure(r);

        targetW = clamp(round(46.f + val->width() + 20.f), kStatusMinW, kStatusMaxW);
        iconCenterX = 28.f;
        val->setPosition(46.f, round(cardH * 0.5f - val->height() * 0.5f));
    }

    if (reduce || widthTween.to <= 0.f || openSpring.clamped() < 0.05f)
        widthTween.jump(targetW);
    else
        widthTween.target(targetW);
}

void OsdOverlay::applyGeometry() {
    if (!card)
        return;

    const float curW = round(widthTween.current > 0.f ? widthTween.current : targetW);
    const bool top = isTop();
    const float restY = top ? round(kEdgeGap) : round(kSurfH - kEdgeGap - cardH);
    const float hiddenY = top ? (-cardH - 16.f) : (kSurfH + 16.f);
    const float travelPx = hiddenY - restY;

    float sx = 1.f, sy = 1.f;
    float curY = restY;
    if (!reduce) {
        if (closing) {
            const float p = unit(closeTween.current);
            const float s = max(0.01f, lerp(kScale0, 1.f, p));
            sx = s;
            sy = s;
            curY = round(restY + travelPx * (1.f - p));
        } else {
            const float geo = openSpring.current;
            const float cp = openSpring.clamped();
            auto [wsx, wsy] = windowOpenScale(geo, cp, kScale0);
            sx = wsx;
            sy = wsy;
            curY = round(restY + travelPx * (1.f - geo));
        }
    }

    const float curX = round((kSurfW - curW) * 0.5f);
    place(*card, curX, curY, curW, cardH);
    card->setTransformOrigin(curW * 0.5f, cardH * (top ? 0.20f : 0.80f));
    card->setScale(sx, sy);
    card->setOpacity(1.f);

    if (shadow)
        place(*shadow, 0.f, 2.f, curW, cardH);
    if (bg)
        place(*bg, 0.f, 0.f, curW, cardH);

    if (accentBar) {
        const float barH = content.showProgress ? 22.f : 20.f;
        place(*accentBar, 6.f, round((cardH - barH) * 0.5f), 3.f, barH);
        accentBar->setOpacity(1.f);
        accentBar->setVisible(true);
    }

    const float iconAlpha = prevIconActive ? unit(iconFadeTween.current) : 1.f;
    if (iconNode) {
        iconNode->setPosition(round(iconCenterX - iconW * 0.5f), round((cardH - iconH) * 0.5f));
        iconNode->setOpacity(iconAlpha);
    }
    if (prevIconNode) {
        prevIconNode->setPosition(round(iconCenterX - prevIconW * 0.5f), round((cardH - prevIconH) * 0.5f));
        prevIconNode->setOpacity(1.f - iconAlpha);
        prevIconNode->setVisible(prevIconActive && (1.f - iconAlpha) > 0.01f);
    }

    if (contentClip) {
        place(*contentClip, 0.f, 0.f, curW, cardH);
        contentClip->setOpacity(1.f);
        contentClip->setVisible(true);
    }
}

void OsdOverlay::prepare() {
    UiPhaseScope scope(UiPhase::Layout);
    if (dirty)
        rebuild(renderTarget().renderer());

    moving = false;
    if (closing) {
        moving |= closeTween.advance(kExitMs, reduce, Ease::InQuad);
        if (!moving && closeTween.current <= 0.001f)
            finished = true;
    } else {
        moving |= openSpring.advance(reduce);
        moving |= widthTween.advance(kWidthSwitchMs, reduce, Ease::OutQuint);
    }

    if (prevIconActive) {
        const bool iconMoving = iconFadeTween.advance(kIconCrossfadeMs, reduce, Ease::OutQuint);
        moving |= iconMoving;
        if (!iconMoving && iconFadeTween.current >= 0.999f)
            prevIconActive = false;
    }

    if (content.showProgress) {
        moving |= progressTween.advance(kProgressMs, reduce, Ease::OutCubic);
        if (fill) {
            const float fillW = kBarW * unit(progressTween.current);
            fill->setSize(fillW, kBarH);
            fill->setVisible(fillW > 0.5f);
        }
    }

    applyGeometry();
    setInputRegion({});
    requestRedraw();
}

void OsdOverlay::onFrameCallbackDone() {
    if (moving)
        requestUpdate();
}
