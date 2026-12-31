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

int OsdOverlay::computeBottomMargin() const {
    // Anchor flush to the bottom edge (or right above a bottom bar / bottom-center toast)
    // so the card can travel completely out of view below the surface edge without clipping mid-air.
    const int barClear = host.config.bottom ? (host.config.height + host.config.margin) : 0;
    const int toastAvoid = (host.toasts && host.config.noticePosition == "bottom-center") ? 116 : 0;
    return std::max(0, barClear + toastAvoid);
}

void OsdOverlay::applyBottomMargin() {
    if (!role || !m_surface)
        return;
    const int next = computeBottomMargin();
    if (next == appliedBottomMargin)
        return;
    appliedBottomMargin = next;
    zwlr_layer_surface_v1_set_margin(role, 0, 0, next, 0);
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
        [](void *p, zwlr_layer_surface_v1 *) { static_cast<OsdOverlay *>(p)->phase = Phase::Done; }};
    zwlr_layer_surface_v1_add_listener(role, &listener, this);
    zwlr_layer_surface_v1_set_size(role, uint32_t(kSurfW), uint32_t(kSurfH));
    zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    zwlr_layer_surface_v1_set_exclusive_zone(role, 0);
    appliedBottomMargin = computeBottomMargin();
    zwlr_layer_surface_v1_set_margin(role, 0, 0, appliedBottomMargin, 0);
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
    content = next;
    reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
    const float clampedProgress = unit(content.progress);
    if (!hasShown || !sameKind || reduce)
        progressTween.jump(clampedProgress);
    else
        progressTween.target(clampedProgress);

    const long long now = micros();
    if (reduce) {
        riseTween.jump(1.f);
        expandTween.jump(1.f);
        phase = Phase::Active;
        phaseStartUs = now;
    } else if (!hasShown || phase == Phase::Done) {
        riseTween.jump(0.f);
        riseTween.target(1.f);
        expandTween.jump(0.f);
        phase = Phase::Rising;
        phaseStartUs = now;
    } else if (phase == Phase::Falling) {
        // Reverse mid-fall smoothly back up, then expand.
        riseTween.target(1.f);
        expandTween.jump(expandTween.current);
        phase = Phase::Rising;
        phaseStartUs = now;
    } else if (phase == Phase::Collapsing) {
        // Reverse mid-collapse smoothly back to full width.
        riseTween.target(1.f);
        expandTween.target(1.f);
        phase = Phase::Expanding;
        phaseStartUs = now;
    }

    hasShown = true;
    hideAtUs = now + kHoldUs;
    applyBottomMargin();
    dirty = true;
    trace("osd_show", "kind=%s icon=%s value=%s progress=%.2f bar=%d over=%d inactive=%d", kindName(content.kind),
          content.icon.c_str(), content.value.c_str(), content.progress, content.showProgress ? 1 : 0,
          content.overLimit ? 1 : 0, content.inactive ? 1 : 0);
    requestUpdate();
}

void OsdOverlay::hide(bool immediate) {
    if (phase == Phase::Done)
        return;
    hideAtUs = 0;
    reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
    if (immediate || reduce) {
        riseTween.jump(0.f);
        expandTween.jump(0.f);
        phase = Phase::Done;
        trace("osd_hide", "immediate=1");
        return;
    }
    if (phase != Phase::Collapsing && phase != Phase::Falling) {
        phaseStartUs = micros();
        if (expandTween.current > 0.05f) {
            expandTween.target(0.f);
            phase = Phase::Collapsing;
        } else {
            expandTween.jump(0.f);
            riseTween.target(0.f);
            phase = Phase::Falling;
        }
        trace("osd_hide", "immediate=0");
        requestUpdate();
    }
}

void OsdOverlay::refresh() {
    dirty = true;
    requestUpdate();
}

void OsdOverlay::tick() {
    if (phase == Phase::Done)
        return;
    applyBottomMargin();
    if (phase == Phase::Active && hideAtUs && micros() >= hideAtUs)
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
    icon->setGlyph(content.icon.empty() ? (content.showProgress ? "volume" : "info-circle") : content.icon);
    icon->setGlyphSize(content.showProgress ? 20.f : 19.f);
    icon->setColor(iconTone);
    icon->measure(r);
    iconNode = icon;
    iconW = icon->width();
    iconH = icon->height();
    iconNode->setZIndex(2);

    contentClip = child<Node>(*card);
    contentClip->setClipChildren(true);
    contentClip->setHitTestVisible(false);
    contentClip->setZIndex(2);

    if (content.showProgress) {
        expandedW = kValueCardW;
        expandedIconCenterX = 29.f;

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
        const float rightEdge = expandedW - kRightPad;
        val->setPosition(round(rightEdge - val->width()), round(cardH * 0.5f - val->height() * 0.5f));
    } else {
        auto *val = label(*contentClip, statusText, 13.5f, textTone, FontWeight::Medium);
        val->setMaxWidth(kStatusMaxW - 64.f);
        val->setEllipsize(TextEllipsize::End);
        val->measure(r);

        expandedW = clamp(round(46.f + val->width() + 20.f), kStatusMinW, kStatusMaxW);
        expandedIconCenterX = 28.f;
        val->setPosition(46.f, round(cardH * 0.5f - val->height() * 0.5f));
    }

    if (reduce || widthTween.to <= 0.f || phase == Phase::Rising)
        widthTween.jump(expandedW);
    else
        widthTween.target(expandedW);
}

void OsdOverlay::applyGeometry() {
    if (!card)
        return;

    const float riseP = unit(riseTween.current);
    const float expandP = unit(expandTween.current);
    const float targetFullW = widthTween.current > 0.f ? widthTween.current : expandedW;
    const float curW = round(lerp(kCollapsedW, targetFullW, expandP));

    const float restY = round(kSurfH - kBottomGap - cardH);
    const float hiddenY = kSurfH + 16.f; // clears card + outer shadow completely below bottom edge
    const float curY = reduce ? restY : round(lerp(hiddenY, restY, riseP));
    const float curX = round((kSurfW - curW) * 0.5f);

    place(*card, curX, curY, curW, cardH);
    card->setOpacity(reduce ? (riseP > 0.01f ? 1.f : 0.f) : 1.f);

    if (shadow)
        place(*shadow, 0.f, 2.f, curW, cardH);
    if (bg)
        place(*bg, 0.f, 0.f, curW, cardH);

    if (accentBar) {
        const float barH = content.showProgress ? 22.f : 20.f;
        place(*accentBar, 6.f, round((cardH - barH) * 0.5f), 3.f, barH);
        accentBar->setOpacity(1.f);
        accentBar->setVisible(curW > kCollapsedW + 6.f);
    }

    if (iconNode) {
        const float collapsedCenterX = curW * 0.5f;
        const float iconCenterX = lerp(collapsedCenterX, expandedIconCenterX, expandP);
        iconNode->setPosition(round(iconCenterX - iconW * 0.5f), round((cardH - iconH) * 0.5f));
    }

    if (contentClip) {
        // Pure geometric clip matching the lock-screen password control (no opacity fade).
        const float clipW = max(0.f, curW - 14.f);
        place(*contentClip, 0.f, 0.f, clipW, cardH);
        contentClip->setOpacity(1.f);
        contentClip->setVisible(curW > kCollapsedW + 4.f && clipW > 48.f);
    }
}

void OsdOverlay::prepare() {
    UiPhaseScope scope(UiPhase::Layout);
    if (dirty)
        rebuild(renderTarget().renderer());

    moving = false;
    const long long now = micros();
    const float phaseAgeMs = float(now - phaseStartUs) * 0.001f;

    switch (phase) {
    case Phase::Rising:
        moving |= riseTween.advance(kRiseMs, reduce, Ease::OutQuint);
        if (reduce || phaseAgeMs >= kExpandDelayMs || !moving) {
            expandTween.target(1.f);
            phase = Phase::Expanding;
            phaseStartUs = now;
            moving = true;
        }
        break;

    case Phase::Expanding:
        moving |= riseTween.advance(kRiseMs, reduce, Ease::OutQuint);
        moving |= expandTween.advance(kExpandMs, reduce, Ease::OutQuint);
        moving |= widthTween.advance(kWidthSwitchMs, reduce, Ease::OutQuint);
        if (!moving) {
            phase = Phase::Active;
            phaseStartUs = now;
            hideAtUs = max(hideAtUs, now + kHoldUs - static_cast<long long>((kExpandDelayMs + kExpandMs) * 1000.f));
        }
        break;

    case Phase::Active:
        moving |= widthTween.advance(kWidthSwitchMs, reduce, Ease::OutQuint);
        break;

    case Phase::Collapsing:
        moving |= expandTween.advance(kCollapseMs, reduce, Ease::OutQuint);
        if (reduce || phaseAgeMs >= kFallDelayMs || !moving) {
            riseTween.target(0.f);
            phase = Phase::Falling;
            phaseStartUs = now;
            moving = true;
        }
        break;

    case Phase::Falling:
        moving |= expandTween.advance(kCollapseMs, reduce, Ease::OutQuint);
        moving |= riseTween.advance(kFallMs, reduce, Ease::InQuad);
        if (!moving && riseTween.current <= 0.001f) {
            phase = Phase::Done;
        }
        break;

    case Phase::Done:
        break;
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
